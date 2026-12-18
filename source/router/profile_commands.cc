//
// Aspia Project
// Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#include "router/profile_commands.h"

#include <optional>
#include <string_view>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QStringList>

#include "base/crypto/srp_math.h"
#include "base/logging.h"
#include "base/peer/host_id.h"
#include "base/peer/user.h"
#include "proto/router_constants.h"
#include "router/storage/host_store.h"
#include "router/storage/profile_storage.h"

namespace {

// The bits of the session mask the host knows: DESKTOP(1)|FILE_TRANSFER(4)|SYSTEM_INFO(8)|
// CHAT(16)|TERMINAL(32). The same rule HostConfigApplier::validateSessionMask applies.
constexpr quint32 kKnownSessionMask = 0x3F;

// The size of the SRP salt in bytes, and the bounds of the verifier. The host refuses anything
// else (host_config_applier.cc:305), so a profile carrying it would only fail on the host.
constexpr int kSaltSize = 64;
constexpr int kMaxVerifierSize = 1024;

//--------------------------------------------------------------------------------------------------
bool isValidName(const QString& name)
{
    return !name.isEmpty() && name.size() <= proto::router::kMaxEntryNameLength;
}

//--------------------------------------------------------------------------------------------------
// The payload of a "credentials" profile is the array of users add_user takes: name, group, salt
// and verifier of the SRP pair, the session mask and the flags. It is checked here the way the
// host checks it when the profile is finally applied, so a profile that could never be applied
// is refused while it is being made.
bool validateCredentials(const QJsonValue& value, std::string* payload)
{
    if (!value.isArray())
        return false;

    const QJsonArray array = value.toArray();

    // An empty list would be applied as "the users of the host are these none", which the host
    // refuses anyway (it keeps at least one enabled user). A profile that can never be applied is
    // refused while it is made instead of failing on every host it reaches.
    if (array.isEmpty())
        return false;

    for (const QJsonValue& entry : array)
    {
        if (!entry.isObject())
            return false;

        const QJsonObject user = entry.toObject();

        const QString name = user.value("name").toString().trimmed();
        const QString group = user.value("group").toString().trimmed();
        const QString salt_hex = user.value("salt").toString().trimmed().toLower();
        const QString verifier_hex = user.value("verifier").toString().trimmed().toLower();
        const quint32 sessions = static_cast<quint32>(user.value("sessions").toInteger());
        const quint32 flags = static_cast<quint32>(user.value("flags").toInteger());

        if (name.isEmpty() || name.startsWith(QLatin1Char('#')))
            return false;

        const std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(group);
        if (!ng.has_value())
            return false;

        if ((sessions & ~kKnownSessionMask) != 0)
            return false;

        // A disabled user is a user too: flags zero is stored disabled and applied disabled.
        // Bits beyond ENABLED are not a flags value this build knows.
        if (flags & ~static_cast<quint32>(User::ENABLED))
            return false;

        const QByteArray salt = QByteArray::fromHex(salt_hex.toLatin1());
        const QByteArray verifier = QByteArray::fromHex(verifier_hex.toLatin1());

        if (salt.size() != kSaltSize || verifier.isEmpty() || verifier.size() > kMaxVerifierSize)
            return false;

        // A hex string that is not the encoding of the bytes it produced carries something the
        // round trip did not keep - a typo, or characters fromHex was lenient about.
        if (salt.toHex() != salt_hex.toLatin1() || verifier.toHex() != verifier_hex.toLatin1())
            return false;

        if (!SrpMath::verify_v(BigNum::fromByteArray(verifier), BigNum::fromStdString(ng->first)))
            return false;
    }

    *payload = QJsonDocument(array).toJson(QJsonDocument::Compact).toStdString();
    return true;
}

//--------------------------------------------------------------------------------------------------
// The payload of a "host_config" profile is the config apply_full_config takes: the system
// section, the database section, or both, either on its own or inside the "config_json" envelope
// that command accepts. The envelope is unwrapped here, so what is stored is the config itself
// and phase 2 can hand it over as it is.
bool validateHostConfig(const QJsonValue& value, std::string* payload)
{
    QJsonObject config;

    if (value.isString())
    {
        const QJsonDocument doc = QJsonDocument::fromJson(value.toString().toUtf8());
        if (!doc.isObject())
            return false;

        config = doc.object();
    }
    else if (value.isObject())
    {
        config = value.toObject();

        const QJsonValue inner = config.value("config_json");
        if (inner.isString())
        {
            const QJsonDocument doc = QJsonDocument::fromJson(inner.toString().toUtf8());
            if (!doc.isObject())
                return false;

            config = doc.object();
        }
        else if (inner.isObject())
        {
            config = inner.toObject();
        }
    }
    else
    {
        return false;
    }

    // An empty config is refused by applyFullConfig as invalid data, and one that carries neither
    // section would be applied as nothing at all - a profile that cannot change a host has no
    // business being stored.
    if (!config.contains("system") && !config.contains("database"))
        return false;

    *payload = QJsonDocument(config).toJson(QJsonDocument::Compact).toStdString();
    return true;
}

//--------------------------------------------------------------------------------------------------
// Validates a payload against the kind of the profile it is stored under and normalizes it.
bool validatePayload(const std::string& kind, const QJsonValue& value, std::string* payload)
{
    if (kind == ProfileStorage::kKindHostConfig)
        return validateHostConfig(value, payload);

    if (kind == ProfileStorage::kKindCredentials)
        return validateCredentials(value, payload);

    return false;
}

//--------------------------------------------------------------------------------------------------
std::string toJson(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result failure(std::string_view error_code)
{
    ProfileCommands::Result result;
    result.error_code = std::string(error_code);
    return result;
}

//--------------------------------------------------------------------------------------------------
// The user names of a credentials payload, as they stand in it (trimmed, case kept).
QStringList userNamesOf(const std::string& payload)
{
    QStringList names;

    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(payload));
    if (!doc.isArray())
        return names;

    for (const QJsonValue& entry : doc.array())
        names.append(entry.toObject().value("name").toString().trimmed());

    return names;
}

//--------------------------------------------------------------------------------------------------
// The names of the users of a credentials profile are unique on the whole router: the union a
// host takes from several profiles must never meet the same name twice, so a name is refused
// when it repeats inside the profile itself or when another credentials profile already holds
// it. |exclude_id| is the profile a modify writes into - its own names are not a conflict, they
// are the profile being edited. On a refusal *failure carries the invalid_data answer with the
// conflicting user (and, for a name another profile holds, that profile's name) in its JSON as
// structured fields, which is what the client builds its localized sentence from; the English
// "error" text stays for older clients.
bool checkUserNameUniqueness(ProfileStorage& storage, const std::string& exclude_id,
                             const std::string& payload, ProfileCommands::Result* failure_result)
{
    const QStringList names = userNamesOf(payload);

    QSet<QString> seen;
    for (const QString& name : names)
    {
        if (seen.contains(name.toLower()))
        {
            failure_result->error_code = proto::router::kErrorInvalidData;
            failure_result->result = toJson(QJsonObject{
                { "error", QStringLiteral("The user name \"%1\" appears twice in the profile.")
                               .arg(name) },
                { "conflicting_user", name } });
            return false;
        }

        seen.insert(name.toLower());
    }

    QList<ProfileStorage::Profile> profiles;
    const std::string_view listed = storage.list(&profiles);
    if (listed != proto::router::kErrorOk)
    {
        *failure_result = failure(listed);
        return false;
    }

    for (const ProfileStorage::Profile& profile : std::as_const(profiles))
    {
        if (profile.id == exclude_id || profile.kind != ProfileStorage::kKindCredentials)
            continue;

        for (const QString& other : userNamesOf(profile.payload))
        {
            if (!seen.contains(other.toLower()))
                continue;

            const QString owner = QString::fromStdString(profile.name);
            QString taken = other;
            for (const QString& name : names)
            {
                if (name.compare(other, Qt::CaseInsensitive) == 0)
                    taken = name;
            }

            failure_result->error_code = proto::router::kErrorInvalidData;
            failure_result->result = toJson(QJsonObject{
                { "error", QStringLiteral("The user name \"%1\" is already used in the host "
                                           "profile \"%2\".")
                               .arg(taken, owner) },
                { "conflicting_user", taken },
                { "conflicting_profile", owner } });
            return false;
        }
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result addProfile(ProfileStorage& storage, const QJsonObject& params,
                                   const std::string& initiator)
{
    ProfileStorage::Profile profile;
    profile.kind = params.value("kind").toString().trimmed().toStdString();
    profile.name = params.value("name").toString().trimmed().toStdString();
    profile.updated_by = initiator;

    if (!ProfileStorage::isKnownKind(profile.kind))
    {
        LOG(ERROR) << "Unknown profile kind:" << profile.kind;
        return failure(proto::router::kErrorInvalidData);
    }

    if (!isValidName(QString::fromStdString(profile.name)))
    {
        LOG(ERROR) << "Invalid profile name:" << profile.name;
        return failure(proto::router::kErrorInvalidData);
    }

    std::string payload;
    if (!validatePayload(profile.kind, params.value("payload"), &payload))
    {
        LOG(ERROR) << "Payload of the profile" << profile.name << "does not match the kind"
                   << profile.kind;
        return failure(proto::router::kErrorInvalidData);
    }
    profile.payload = std::move(payload);

    if (profile.kind == ProfileStorage::kKindCredentials)
    {
        ProfileCommands::Result conflict;
        if (!checkUserNameUniqueness(storage, std::string(), profile.payload, &conflict))
            return conflict;
    }

    const std::string_view error = storage.add(&profile);
    if (error != proto::router::kErrorOk)
        return failure(error);

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = toJson(QJsonObject{
        { "profile_id", QString::fromStdString(profile.id) },
        { "version", profile.version } });
    return result;
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result modifyProfile(ProfileStorage& storage, const QJsonObject& params,
                                      const std::string& initiator)
{
    const std::string id = params.value("id").toString().toStdString();
    const qint64 base_version = params.value("base_version").toInteger();
    const bool has_name = params.contains("name");
    const bool has_payload = params.contains("payload");

    if (id.empty())
        return failure(proto::router::kErrorInvalidData);

    // A request without the version it was built from cannot be checked against the stored one,
    // and there would be nothing to write anyway.
    if (base_version < 1)
        return failure(proto::router::kErrorInvalidRequest);

    if (!has_name && !has_payload)
        return failure(proto::router::kErrorInvalidRequest);

    std::optional<std::string> name;
    std::optional<std::string> payload;

    if (has_name)
    {
        const QString value = params.value("name").toString().trimmed();
        if (!isValidName(value))
        {
            LOG(ERROR) << "Invalid profile name:" << value;
            return failure(proto::router::kErrorInvalidData);
        }
        name = value.toStdString();
    }

    if (has_payload)
    {
        // The kind is the one stored, not anything the request claims: the payload has to fit the
        // profile it is written into.
        ProfileStorage::Profile stored;
        const std::string_view found = storage.find(id, &stored);
        if (found != proto::router::kErrorOk)
            return failure(found);

        std::string normalized;
        if (!validatePayload(stored.kind, params.value("payload"), &normalized))
        {
            LOG(ERROR) << "Payload of profile" << id << "does not match the kind" << stored.kind;
            return failure(proto::router::kErrorInvalidData);
        }

        if (stored.kind == ProfileStorage::kKindCredentials)
        {
            ProfileCommands::Result conflict;
            if (!checkUserNameUniqueness(storage, id, normalized, &conflict))
                return conflict;
        }

        payload = std::move(normalized);
    }

    qint64 version = 0;
    const std::string_view error = storage.modify(id, base_version, name, payload, initiator, &version);
    if (error != proto::router::kErrorOk)
        return failure(error);

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = toJson(QJsonObject{ { "version", version } });
    return result;
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result deleteProfile(ProfileStorage& storage, const QJsonObject& params)
{
    const std::string id = params.value("id").toString().toStdString();
    if (id.empty())
        return failure(proto::router::kErrorInvalidData);

    const std::string_view error = storage.remove(id);
    if (error != proto::router::kErrorOk)
        return failure(error);

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = toJson(QJsonObject{ { "profile_id", QString::fromStdString(id) } });
    return result;
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result listProfiles(ProfileStorage& storage)
{
    QList<ProfileStorage::Profile> profiles;
    const std::string_view read = storage.list(&profiles);
    if (read != proto::router::kErrorOk)
        return failure(read);

    QList<ProfileStorage::Assignment> assignments;
    const std::string_view read_assignments = storage.assignments(&assignments);
    if (read_assignments != proto::router::kErrorOk)
        return failure(read_assignments);

    QJsonArray profile_array;
    for (const ProfileStorage::Profile& profile : std::as_const(profiles))
    {
        profile_array.append(QJsonObject{
            { "id", QString::fromStdString(profile.id) },
            { "kind", QString::fromStdString(profile.kind) },
            { "name", QString::fromStdString(profile.name) },
            { "payload", QString::fromStdString(profile.payload) },
            { "version", profile.version },
            { "updated_by", QString::fromStdString(profile.updated_by) },
            { "updated_at", profile.updated_at } });
    }

    QJsonArray assignment_array;
    for (const ProfileStorage::Assignment& assignment : std::as_const(assignments))
    {
        assignment_array.append(QJsonObject{
            { "profile_id", QString::fromStdString(assignment.profile_id) },
            { "scope", QString::fromStdString(assignment.scope) },
            { "scope_id", QString::fromStdString(assignment.scope_id) },
            { "is_default", assignment.is_default } });
    }

    // What every host owes and what became of it: the queue and the journal in one list, which is
    // what the client shows as the state of the rollout.
    QList<ProfileStorage::ApplyState> states;
    const std::string_view read_states = storage.applyStates(&states);
    if (read_states != proto::router::kErrorOk)
        return failure(read_states);

    QJsonArray state_array;
    for (const ProfileStorage::ApplyState& state : std::as_const(states))
    {
        state_array.append(QJsonObject{
            { "host_id", QString::fromStdString(state.host_id) },
            { "profile_id", QString::fromStdString(state.profile_id) },
            { "version", state.version },
            { "state", QString::fromStdString(state.state) },
            { "last_attempt", state.last_attempt },
            { "detail", QString::fromStdString(state.detail) },
            // Whether the host carries the profile - the knowledge the client's clear of the
            // journal reads to tell the rows that go with it from the ones that stay.
            { "host_has_profile", state.host_has_profile } });
    }

    ProfileCommands::Result result;
    result.error_code = proto::router::kErrorOk;
    result.result = toJson(QJsonObject{
        { "profiles", profile_array },
        { "assignments", assignment_array },
        { "apply", state_array } });
    return result;
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result assignProfile(ProfileStorage& storage, const QJsonObject& params)
{
    ProfileStorage::Assignment assignment;
    assignment.profile_id = params.value("profile_id").toString().toStdString();
    assignment.scope = params.value("scope").toString().trimmed().toStdString();
    assignment.scope_id = params.value("scope_id").toString().trimmed().toStdString();
    assignment.is_default = params.value("is_default").toBool();

    if (assignment.profile_id.empty() || assignment.scope_id.empty() ||
        (assignment.scope != ProfileStorage::kScopeSpace &&
         assignment.scope != ProfileStorage::kScopeWorkspace &&
         assignment.scope != ProfileStorage::kScopeHost))
    {
        LOG(ERROR) << "Invalid assignment of profile" << assignment.profile_id << "to scope"
                   << assignment.scope << assignment.scope_id;
        return failure(proto::router::kErrorInvalidData);
    }

    // A workspace assignment is a default by definition: is_default=false there would quietly
    // mean nothing, so it is refused like a flag of the wrong scope. An exclusion is not read
    // any more: a host refuses the defaults of a whole workspace through its inheritance flag,
    // and the storage writes 0 into the dead column.
    if ((assignment.is_default && assignment.scope != ProfileStorage::kScopeSpace &&
         assignment.scope != ProfileStorage::kScopeWorkspace) ||
        (assignment.scope == ProfileStorage::kScopeWorkspace && !assignment.is_default))
    {
        LOG(ERROR) << "Assignment of profile" << assignment.profile_id << "to scope"
                   << assignment.scope << "carries a flag of the other scope";
        return failure(proto::router::kErrorInvalidData);
    }

    const std::string_view error = storage.assign(assignment);
    if (error != proto::router::kErrorOk)
        return failure(error);

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = toJson(QJsonObject{
        { "profile_id", QString::fromStdString(assignment.profile_id) },
        { "scope", QString::fromStdString(assignment.scope) },
        { "scope_id", QString::fromStdString(assignment.scope_id) },
        { "is_default", assignment.is_default } });
    return result;
}

//--------------------------------------------------------------------------------------------------
ProfileCommands::Result unassignProfile(ProfileStorage& storage, const QJsonObject& params)
{
    const std::string profile_id = params.value("profile_id").toString().toStdString();
    const std::string scope = params.value("scope").toString().trimmed().toStdString();
    const std::string scope_id = params.value("scope_id").toString().trimmed().toStdString();

    if (profile_id.empty() || scope_id.empty() ||
        (scope != ProfileStorage::kScopeSpace && scope != ProfileStorage::kScopeWorkspace &&
         scope != ProfileStorage::kScopeHost))
    {
        return failure(proto::router::kErrorInvalidData);
    }

    const std::string_view error = storage.unassign(profile_id, scope, scope_id);
    if (error != proto::router::kErrorOk)
        return failure(error);

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = toJson(QJsonObject{
        { "profile_id", QString::fromStdString(profile_id) },
        { "scope", QString::fromStdString(scope) },
        { "scope_id", QString::fromStdString(scope_id) } });
    return result;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// static
ProfileCommands::Result ProfileCommands::apply(ProfileStorage& storage,
                                               const std::string& command_name,
                                               const std::string& params)
{
    // A command may come with no params at all - "profile_list" needs none. Anything else that is
    // not a JSON object is a request the router cannot read.
    QJsonObject object;

    if (!params.empty())
    {
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(params));
        if (!doc.isObject())
        {
            LOG(ERROR) << "Profile command" << command_name << "has params that are not an object";
            return failure(proto::router::kErrorInvalidRequest);
        }

        object = doc.object();
    }

    // The author of the change: stamped by the router into the params before this point.
    const std::string initiator = object.value("initiator").toString().toStdString();

    if (command_name == proto::router::kCommandProfileAdd)
        return addProfile(storage, object, initiator);

    if (command_name == proto::router::kCommandProfileModify)
        return modifyProfile(storage, object, initiator);

    if (command_name == proto::router::kCommandProfileDelete)
        return deleteProfile(storage, object);

    if (command_name == proto::router::kCommandProfileList)
        return listProfiles(storage);

    if (command_name == proto::router::kCommandProfileAssign)
        return assignProfile(storage, object);

    if (command_name == proto::router::kCommandProfileUnassign)
        return unassignProfile(storage, object);

    LOG(ERROR) << "Unknown profile request command:" << command_name;
    return failure(proto::router::kErrorInvalidRequest);
}

//--------------------------------------------------------------------------------------------------
// static
qint64 ProfileCommands::pruneDeletedHosts(Database& database, ProfileStorage& storage)
{
    QList<ProfileStorage::ApplyState> states;
    const std::string_view read = storage.applyStates(&states);
    if (read != proto::router::kErrorOk)
    {
        LOG(ERROR) << "Unable to read the apply states for the prune:" << read;
        return 0;
    }

    // The hosts the rows speak for, each once, in the order the rows come. A host the router does
    // not know - deleted, or an id that is not one of its hosts at all - takes every row with it.
    // A database that cannot answer for one of them is not a set of hosts that are gone: the
    // prune stops where it stands and drops nothing.
    QList<std::string> gone_hosts;
    QSet<std::string> seen;

    for (const ProfileStorage::ApplyState& state : std::as_const(states))
    {
        if (seen.contains(state.host_id))
            continue;
        seen.insert(state.host_id);

        const HostId host_id = stringToHostId(QString::fromStdString(state.host_id));
        if (host_id != kInvalidHostId)
        {
            const std::string_view check = HostStore(database).checkEntry(host_id);
            if (check == proto::router::kErrorInternalError)
            {
                LOG(ERROR) << "Unable to check the hosts of the apply states for the prune";
                return 0;
            }
            if (check != proto::router::kErrorNotFound)
                continue;
        }

        gone_hosts.append(state.host_id);
    }

    // The whole prune in one transaction: every row of every gone host goes, or none of them -
    // a run that fails half way through leaves the rows it already reached exactly as they
    // were, and the next run takes them again. An empty id in the list is refused the same way,
    // with the whole prune rolled back.
    qint64 removed = 0;
    const std::string_view error = storage.dequeueHosts(gone_hosts, &removed);
    if (error != proto::router::kErrorOk)
    {
        LOG(ERROR) << "Unable to prune the rows of the deleted hosts:" << error;
        return 0;
    }

    if (removed > 0)
        LOG(INFO) << "Pruned" << removed << "apply state rows of hosts gone from the router";

    return removed;
}
