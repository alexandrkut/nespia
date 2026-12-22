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

#include "client/desktop/management/router_profile_params.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QSet>

#include <optional>

#include "base/crypto/big_num.h"
#include "base/crypto/random.h"
#include "base/crypto/srp_math.h"
#include "base/peer/router_user.h"
#include "base/peer/user.h"
#include "client/config.h"
#include "proto/peer.h"
#include "proto/router_constants.h"

namespace RouterProfileParams {

namespace {

// The size of the SRP salt in bytes, the one the host asks for.
constexpr int kSaltSize = 64;

// The two sections of a host_config payload and the leaf keys the form offers in each. A key
// not listed here (application_shutdown_disabled, preferred_video_capturer, tcp_port, the
// users) is never written by the form.
const char* const kSystemKeys[] = { "update_channel", "update_server", "update_check_frequency",
                                    "auto_update_enabled", "application_shutdown_disabled" };
const char* const kDatabaseKeys[] = { "one_time_password", "one_time_password_length",
                                      "one_time_password_characters", "one_time_password_expire",
                                      "connect_confirmation", "no_user_action",
                                      "auto_confirmation_interval", "password_hash",
                                      "password_hash_salt" };

//--------------------------------------------------------------------------------------------------
// The pair of |password| for |name| in the group |group|. The same rule User::create follows,
// with the group the user already has instead of the default one: the verifier belongs to the
// parameters of its group, so a password change must not move the user to another group.
User makePair(const QString& name, const QString& group, const SecureString& password)
{
    const std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(group);
    if (!ng.has_value())
        return User();

    User user;
    user.name = name;
    user.group = group;
    user.salt = Random::byteArray(kSaltSize);

    const BigNum s = BigNum::fromByteArray(user.salt);
    const BigNum N = BigNum::fromStdString(ng->first);
    const BigNum g = BigNum::fromStdString(ng->second);
    user.verifier = SrpMath::calc_v(name, password, s, N, g).toByteArray();

    return user;
}

} // namespace

//--------------------------------------------------------------------------------------------------
QJsonArray usersOfProfile(const QJsonValue& payload)
{
    if (!payload.isArray())
        return QJsonArray();

    const QJsonArray array = payload.toArray();

    for (const QJsonValue& value : array)
    {
        if (!value.isObject())
            return QJsonArray();
    }

    return array;
}

//--------------------------------------------------------------------------------------------------
QJsonArray profilesOf(const QJsonValue& list)
{
    QJsonArray result;

    if (!list.isArray())
        return result;

    for (const QJsonValue& value : list.toArray())
    {
        if (!value.isObject())
            continue;

        const QJsonObject profile = value.toObject();

        QJsonObject entry;
        entry.insert("id", profile.value("id"));
        entry.insert("kind", profile.value("kind"));
        entry.insert("name", profile.value("name"));
        entry.insert("version", profile.value("version"));
        entry.insert("updated_by", profile.value("updated_by"));
        entry.insert("updated_at", profile.value("updated_at"));

        // The router stores the payload as a string of JSON; the dialogs want the value itself,
        // so a payload that parses is handed on parsed and one that does not stays a string.
        QJsonValue payload = profile.value("payload");
        if (payload.isString())
        {
            const QJsonDocument doc = QJsonDocument::fromJson(payload.toString().toUtf8());
            if (!doc.isNull())
                payload = doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object());
        }
        entry.insert("payload", payload);

        result.append(entry);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QJsonArray profilesOfKind(const QJsonValue& list, const QString& kind)
{
    QJsonArray result;

    for (const QJsonValue& value : profilesOf(list))
    {
        const QJsonObject profile = value.toObject();
        if (profile.value("kind").toString() == kind)
            result.append(profile);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QJsonArray assignmentsOf(const QJsonObject& root)
{
    QJsonArray result;

    for (const QJsonValue& value : root.value("assignments").toArray())
    {
        if (!value.isObject())
            continue;

        const QJsonObject assignment = value.toObject();

        QJsonObject entry;
        entry.insert("profile_id", assignment.value("profile_id"));
        entry.insert("scope", assignment.value("scope"));
        entry.insert("scope_id", assignment.value("scope_id"));
        entry.insert("is_default", assignment.value("is_default").toBool());
        result.append(entry);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QJsonArray applyStatesOf(const QJsonObject& root)
{
    QJsonArray result;

    for (const QJsonValue& value : root.value("apply").toArray())
    {
        if (!value.isObject())
            continue;

        const QJsonObject state = value.toObject();

        QJsonObject entry;
        entry.insert("host_id", state.value("host_id"));
        entry.insert("profile_id", state.value("profile_id"));
        entry.insert("version", state.value("version"));
        entry.insert("state", state.value("state"));
        entry.insert("last_attempt", state.value("last_attempt"));
        entry.insert("detail", state.value("detail"));

        // Whether the host carries the profile: the clear of the journal reads it to tell the
        // rows that go with the clear from the ones the host still carries. A router that does
        // not answer the field reads as false, the way a row without the flag read before.
        entry.insert("host_has_profile", state.value("host_has_profile"));

        result.append(entry);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
AssignmentKind assignmentKind(const QJsonArray& assignments, const QString& profile_id,
                              const QString& scope, const QString& scope_id)
{
    for (const QJsonValue& value : assignments)
    {
        if (!value.isObject())
            continue;

        const QJsonObject assignment = value.toObject();
        if (assignment.value("profile_id").toString() != profile_id ||
            assignment.value("scope").toString() != scope ||
            assignment.value("scope_id").toString() != scope_id)
        {
            continue;
        }

        if (!assignment.value("is_default").toBool())
            return AssignmentKind::HOST;

        return scope == QLatin1String("workspace") ? AssignmentKind::WORKSPACE
                                                    : AssignmentKind::SPACE;
    }

    return AssignmentKind::NONE;
}

//--------------------------------------------------------------------------------------------------
AssignmentNames assignmentNamesForPlace(const QJsonArray& assignments, const QJsonArray& profiles,
                                        const QString& scope, const QString& scope_id,
                                        const QString& kind)
{
    AssignmentNames result;

    QHash<QString, QString> name_of;
    QHash<QString, QString> kind_of;
    for (const QJsonValue& value : profiles)
    {
        const QJsonObject profile = value.toObject();
        name_of.insert(profile.value("id").toString(), profile.value("name").toString());
        kind_of.insert(profile.value("id").toString(), profile.value("kind").toString());
    }

    for (const QJsonValue& value : assignments)
    {
        const QJsonObject assignment = value.toObject();
        if (assignment.value("scope").toString() != scope ||
            assignment.value("scope_id").toString() != scope_id)
        {
            continue;
        }

        const QString profile_id = assignment.value("profile_id").toString();
        if (kind_of.value(profile_id) != kind)
            continue;

        if (scope == QLatin1String("host") || assignment.value("is_default").toBool())
            result.assigned.append(name_of.value(profile_id, profile_id));
    }

    result.assigned.sort();
    return result;
}

//--------------------------------------------------------------------------------------------------
QList<EffectiveProfile> effectiveProfiles(const QJsonArray& assignments, const QJsonArray& profiles,
                                          const QString& scope, const QString& scope_id,
                                          const QStringList& space_chain,
                                          const QStringList& workspace_chain,
                                          const QString& kind,
                                          const QSet<QString>& no_defaults)
{
    QList<EffectiveProfile> result;

    if (scope_id.isEmpty() || kind.isEmpty())
        return result;

    // The profiles of the kind asked for, by their name.
    QHash<QString, QString> name_of;
    for (const QJsonValue& value : profiles)
    {
        const QJsonObject profile = value.toObject();
        if (profile.value("kind").toString() == kind)
            name_of.insert(profile.value("id").toString(), profile.value("name").toString());
    }

    QSet<QString> taken;

    const auto append_candidates = [&](QStringList candidates, const QString& source_scope,
                                       const QString& source_id)
    {
        // Candidates of one step in the ascending order of the profile id: two assignments of
        // one step resolve the same way every time, and a profile already taken by an earlier
        // step is not repeated - the rule ProfileStorage::resolveAll follows.
        candidates.sort();

        for (const QString& candidate : candidates)
        {
            if (taken.contains(candidate) || !name_of.contains(candidate))
            {
                continue;
            }

            taken.insert(candidate);

            EffectiveProfile entry;
            entry.profile_id = candidate;
            entry.profile_name = name_of.value(candidate);
            entry.own = source_scope.isEmpty();
            entry.source_scope = source_scope;
            entry.source_id = source_id;
            result.append(entry);
        }
    };

    // The assignments of the place itself come before every inherited default - and no flag of
    // inheritance stands in their way: what the host is assigned by name, it takes.
    QStringList candidates;
    for (const QJsonValue& value : assignments)
    {
        const QJsonObject assignment = value.toObject();
        if (assignment.value("scope").toString() != scope ||
            assignment.value("scope_id").toString() != scope_id)
        {
            continue;
        }

        // A non-default assignment of a folder or a workspace is never taken, so it is not a
        // name of the column either.
        if (scope != QLatin1String("host") && !assignment.value("is_default").toBool())
            continue;

        candidates.append(assignment.value("profile_id").toString());
    }
    append_candidates(candidates, QString(), QString());

    // Then the folders in the order given - the nearest first - and then the workspaces: a
    // folder default of any membership stands before a workspace default, and a host in no
    // folder at all is reached by the second pass alone. A place the caller put into
    // |no_defaults| - a folder of a workspace the host does not take defaults from - gives
    // nothing here.
    for (const QString& space : space_chain)
    {
        if (no_defaults.contains(space))
            continue;

        candidates.clear();

        for (const QJsonValue& value : assignments)
        {
            const QJsonObject assignment = value.toObject();
            if (assignment.value("scope").toString() == QLatin1String("space") &&
                assignment.value("scope_id").toString() == space &&
                assignment.value("is_default").toBool())
            {
                candidates.append(assignment.value("profile_id").toString());
            }
        }

        append_candidates(candidates, QLatin1String("space"), space);
    }

    for (const QString& workspace : workspace_chain)
    {
        if (no_defaults.contains(QString(kNoDefaultsWorkspacePrefix) + workspace))
            continue;

        candidates.clear();

        for (const QJsonValue& value : assignments)
        {
            const QJsonObject assignment = value.toObject();
            if (assignment.value("scope").toString() == QLatin1String("workspace") &&
                assignment.value("scope_id").toString() == workspace &&
                assignment.value("is_default").toBool())
            {
                candidates.append(assignment.value("profile_id").toString());
            }
        }

        append_candidates(candidates, QLatin1String("workspace"), workspace);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QStringList spaceChainForFolder(const QHash<qint64, RouterGroup>& group_by_id, qint64 group_id)
{
    QStringList chain;

    // The folder first, then its parents, and so on to the root: the nearest ancestor is the
    // first of the chain that carries a default profile. The depth bound turns a loop in the
    // tree of the groups into a chain that simply stops, the way the router bounds it.
    for (int depth = 0; group_id > 0 && depth < 64; ++depth)
    {
        chain.append(QString::number(group_id));

        const auto it = group_by_id.constFind(group_id);
        if (it == group_by_id.constEnd())
            break;

        const qint64 parent_id = it->parent_id;
        if (parent_id <= 0)
            break;

        group_id = parent_id;
    }

    return chain;
}

//--------------------------------------------------------------------------------------------------
QStringList spaceChainForFolder(const QList<RouterGroup>& groups, qint64 group_id)
{
    QHash<qint64, RouterGroup> group_by_id;
    group_by_id.reserve(groups.size());
    for (const RouterGroup& group : groups)
        group_by_id.insert(group.entry_id, group);

    return spaceChainForFolder(group_by_id, group_id);
}

//--------------------------------------------------------------------------------------------------
QStringList spaceChainForHost(const QHash<qint64, RouterGroup>& group_by_id, const RouterHost& host)
{
    QStringList chain;

    // Every membership in the order the router reported them - the order its own spaceChain
    // walks them in - each one contributing its folder and then the parents of that folder.
    // A host the router reported no membership for stands in no folder, so it gets none here:
    // its workspace chain is what reaches it.
    for (const QPair<qint64, qint64>& membership : host.memberships)
        chain += spaceChainForFolder(group_by_id, membership.second);

    return chain;
}

//--------------------------------------------------------------------------------------------------
QStringList spaceChainForHost(const QList<RouterGroup>& groups, const RouterHost& host)
{
    QHash<qint64, RouterGroup> group_by_id;
    group_by_id.reserve(groups.size());
    for (const RouterGroup& group : groups)
        group_by_id.insert(group.entry_id, group);

    return spaceChainForHost(group_by_id, host);
}

//--------------------------------------------------------------------------------------------------
QStringList workspaceChainForHost(const RouterHost& host)
{
    QStringList chain;

    // Every membership counts, the root ones (group 0) included: the workspace of a host in no
    // folder at all is the only chain that reaches it. Duplicates cost nothing - the second
    // pass over a workspace takes nothing that is already taken. A host the router reported no
    // membership for stands in no workspace of its own either: the server walks the
    // memberships and gives such a host an empty chain, and the mirror gives the same - the
    // scalar workspace the tree draws it under is a drawing matter, not a chain.
    for (const QPair<qint64, qint64>& membership : host.memberships)
    {
        if (membership.first > 0)
            chain.append(QString::number(membership.first));
    }

    return chain;
}

//--------------------------------------------------------------------------------------------------
QSet<QString> refusedDefaultPlaces(const QList<RouterGroup>& groups, const RouterHost& host,
                                   const QHash<qint64, qint64>& staged_host_flags,
                                   const QHash<qint64, qint64>& staged_group_flags)
{
    QSet<QString> result;

    // The rule the router's ProfileReconcile::noDefaultPlaces works out from the inheritance
    // flags, mirrored over the records the client holds. Per membership: the host turned the
    // inheritance off (2) - the workspace and every folder of the chain are refused; every
    // other state - auto (0), the legacy "enabled" (1), which reads as the default
    // inheritance now, and anything the record should never hold - the chain is cut at the
    // nearest disabled folder, which keeps passing its own defaults and the defaults of the
    // folders below it down to its hosts while the folders over it and the workspace are
    // refused.
    //
    // |staged_host_flags| and |staged_group_flags| are the flags the draft stages and the
    // router does not hold yet: a change staged in the section replaces the stored state of
    // the same place, so the tree shows what Apply will leave behind and not what it started
    // from. Empty - nothing staged - the stored state is the whole answer.
    const auto host_state = [&host, &staged_host_flags](qint64 workspace_id)
    {
        const auto staged = staged_host_flags.constFind(workspace_id);
        if (staged != staged_host_flags.constEnd())
            return staged.value();

        return host.workspace_inheritance.value(workspace_id, 0);
    };

    const auto group_state = [&groups, &staged_group_flags](qint64 group_id)
    {
        const auto staged = staged_group_flags.constFind(group_id);
        if (staged != staged_group_flags.constEnd())
            return staged.value();

        for (const RouterGroup& group : groups)
        {
            if (group.entry_id == group_id)
                return group.inheritance;
        }

        return static_cast<qint64>(0);
    };

    for (const QPair<qint64, qint64>& membership : host.memberships)
    {
        const qint64 workspace_id = membership.first;
        const qint64 group_id = membership.second;
        const qint64 state = host_state(workspace_id);

        const QStringList chain = spaceChainForFolder(groups, group_id);

        if (state == 2)
        {
            // The mark on the workspace id: the folders of the chain stay bare, so a folder
            // that carries the same number as the workspace is not refused with it by a
            // coincidence of two id counters - it is refused here because it is refused.
            result.insert(QString(kNoDefaultsWorkspacePrefix) +
                          QString::number(workspace_id));
            for (const QString& id : chain)
                result.insert(id);
            continue;
        }

        // The host made no choice: the folders of the chain decide, and only the part of the
        // chain above the nearest disabled folder does. The chain runs from the folder of the
        // host up to the root (spaceChainForFolder), so the first disabled folder in it is the
        // nearest one - that folder and everything below it keep their defaults flowing to the
        // hosts inside, the folders over it and the workspace are refused. Several disabled
        // folders in one chain are cut by the nearest one, which takes the rest of them with
        // everything else above it. This mirrors ProfileReconcile::noDefaultPlaces rule for
        // rule - the columns of the tree have to say what the router will do.
        int cut = -1;
        for (int i = 0; i < chain.size(); ++i)
        {
            if (group_state(chain.at(i).toLongLong()) == 2)
            {
                cut = i;
                break;
            }
        }

        if (cut < 0)
            continue; // No disabled folder in the chain: nothing is refused.

        result.insert(QString(kNoDefaultsWorkspacePrefix) + QString::number(workspace_id));
        for (int i = cut + 1; i < chain.size(); ++i)
            result.insert(chain.at(i));
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
PasswordIssue checkPasswordPair(const SecureString& password, const SecureString& password_repeat)
{
    if (password != password_repeat)
        return PasswordIssue::MISMATCH;

    if (!User::isValidPassword(password))
    {
        return password.size() < User::kMinPasswordLength ? PasswordIssue::TOO_SHORT
                                                          : PasswordIssue::TOO_LONG;
    }

    if (!User::isSafePassword(password))
        return PasswordIssue::UNSAFE;

    return PasswordIssue::NONE;
}

//--------------------------------------------------------------------------------------------------
QJsonObject assignParams(const QString& profile_id, const QString& scope,
                         const QString& scope_id, bool is_default)
{
    QJsonObject params;
    params.insert("profile_id", profile_id);
    params.insert("scope", scope);
    params.insert("scope_id", scope_id);
    params.insert("is_default", is_default);
    return params;
}

//--------------------------------------------------------------------------------------------------
QJsonObject unassignParams(const QString& profile_id, const QString& scope,
                           const QString& scope_id)
{
    QJsonObject params;
    params.insert("profile_id", profile_id);
    params.insert("scope", scope);
    params.insert("scope_id", scope_id);
    return params;
}

//--------------------------------------------------------------------------------------------------
QJsonObject modifyParams(const QString& profile_id, qint64 base_version, const QString& name,
                         const QJsonValue& payload)
{
    QJsonObject params;
    params.insert("id", profile_id);
    params.insert("base_version", base_version);
    params.insert("name", name);
    params.insert("payload", payload);
    return params;
}

//--------------------------------------------------------------------------------------------------
QString profileErrorText(const QString& error_code)
{
    if (error_code == QLatin1String(proto::router::kErrorConflict))
    {
        return QCoreApplication::translate(
            "RouterProfileParams",
            "The host profile was changed by someone else. Refresh the list and try again.");
    }

    if (error_code == QLatin1String(proto::router::kErrorAlreadyExists))
        return QCoreApplication::translate(
            "RouterProfileParams", "A host profile with this name already exists on the router.");

    if (error_code == QLatin1String(proto::router::kErrorNotFound))
        return QCoreApplication::translate(
            "RouterProfileParams", "The host profile is no longer on the router.");

    if (error_code == QLatin1String(proto::router::kErrorInvalidData))
        return QCoreApplication::translate("RouterProfileParams", "The router refused the data.");

    return QString();
}

//--------------------------------------------------------------------------------------------------
QString profileErrorText(const QString& error_code, const QString& result_json)
{
    const QJsonObject answer =
        QJsonDocument::fromJson(result_json.toUtf8()).object();
    const QString text = answer.value("error").toString();
    const QString conflicting = answer.value("conflicting_profile").toString();
    const QString conflicting_user = answer.value("conflicting_user").toString();

    // The structured fields build the sentence here, so it comes out in the interface language
    // instead of the router's English: the same source strings the add-user dialog and the
    // router use.
    if (!conflicting_user.isEmpty() && !conflicting.isEmpty())
    {
        return QCoreApplication::translate(
                   "RouterProfileParams",
                   "The user name \"%1\" is already used in the host profile \"%2\".")
            .arg(conflicting_user, conflicting);
    }

    if (!conflicting_user.isEmpty())
    {
        return QCoreApplication::translate(
                   "RouterProfileParams", "The user name \"%1\" appears twice in the profile.")
            .arg(conflicting_user);
    }

    if (!text.isEmpty())
    {
        // The router writes the whole sentence (the name, the conflicting profile); append the
        // profile only when the text somehow does not carry it.
        if (!conflicting.isEmpty() && !text.contains(conflicting))
            return QStringLiteral("%1 (%2)").arg(text, conflicting);

        return text;
    }

    return profileErrorText(error_code);
}

//--------------------------------------------------------------------------------------------------
QJsonArray usersFromHostUsers(const QJsonValue& host_users)
{
    QJsonArray result;

    if (!host_users.isArray())
        return QJsonArray();

    for (const QJsonValue& value : host_users.toArray())
    {
        if (!value.isObject())
            return QJsonArray();

        const QJsonObject user = value.toObject();

        const QString name = user.value("name").toString();
        const QString group = user.value("group").toString();
        const QString salt_hex = user.value("salt").toString().trimmed().toLower();
        const QString verifier_hex = user.value("verifier").toString().trimmed().toLower();

        const QByteArray salt = QByteArray::fromHex(salt_hex.toLatin1());
        const QByteArray verifier = QByteArray::fromHex(verifier_hex.toLatin1());

        // A user without a pair - a host that does not report salt and verifier - makes the
        // whole snapshot fail rather than quietly leave the user out of the profile.
        if (name.isEmpty() || !SrpMath::pairByGroup(group).has_value() || salt.isEmpty() ||
            verifier.isEmpty() || salt.toHex() != salt_hex.toLatin1() ||
            verifier.toHex() != verifier_hex.toLatin1())
        {
            return QJsonArray();
        }

        QJsonObject entry;
        entry.insert("name", name);
        entry.insert("group", group);
        entry.insert("salt", salt_hex);
        entry.insert("verifier", verifier_hex);
        entry.insert("sessions", user.value("sessions").toInteger(
                                     static_cast<qint64>(proto::peer::SESSION_TYPE_ALL)));
        // As the host holds it: a disabled user goes into the snapshot disabled.
        entry.insert("flags", user.value("flags").toInteger());
        result.append(entry);
    }

    // No user at all is not a snapshot either - a credentials profile holds at least one.
    return result;
}

//--------------------------------------------------------------------------------------------------
QHash<QString, QString> takenUserNames(const QJsonArray& profiles,
                                       const QString& exclude_profile_id)
{
    QHash<QString, QString> taken;

    for (const QJsonValue& value : profiles)
    {
        const QJsonObject profile = value.toObject();

        if (profile.value("kind").toString() != QLatin1String("credentials") ||
            profile.value("id").toString() == exclude_profile_id)
        {
            continue;
        }

        for (const QJsonValue& user : usersOfProfile(profile.value("payload")))
        {
            const QString key = user.toObject().value("name").toString().toLower();
            if (!taken.contains(key))
                taken.insert(key, profile.value("name").toString());
        }
    }

    return taken;
}

//--------------------------------------------------------------------------------------------------
QString conflictingProfileNameForUser(const QJsonArray& profiles, const QString& user_name,
                                      const QString& exclude_profile_id)
{
    return takenUserNames(profiles, exclude_profile_id).value(user_name.toLower());
}

//--------------------------------------------------------------------------------------------------
QString conflictingProfileNameForProfileName(const QJsonArray& profiles,
                                             const QString& profile_name,
                                             const QString& exclude_profile_id)
{
    // Every kind takes part: the name is unique on the router whatever the kind of the profile,
    // the way a user name is unique across the address book. The case does not tell two names
    // apart either - the router stores them under casefold(), and the early check reads the
    // same rule. The profile being edited does not count against itself.
    const QString key = profile_name.toLower();

    for (const QJsonValue& value : profiles)
    {
        const QJsonObject profile = value.toObject();

        if (profile.value("id").toString() == exclude_profile_id)
            continue;

        if (profile.value("name").toString().toLower() == key)
            return profile.value("name").toString();
    }

    return QString();
}

//--------------------------------------------------------------------------------------------------
QJsonObject addUserParams(const QJsonObject& user)
{
    // The record of a profile is already the shape add_user takes - the router checked it when the
    // profile was made. The six fields are copied one by one so that anything else a payload ever
    // grows stays out of the command.
    QJsonObject params;
    params.insert("name", user.value("name"));
    params.insert("group", user.value("group"));
    params.insert("salt", user.value("salt"));
    params.insert("verifier", user.value("verifier"));
    params.insert("sessions", user.value("sessions"));
    params.insert("flags", user.value("flags"));
    return params;
}

//--------------------------------------------------------------------------------------------------
QJsonObject fullConfigParams(const QJsonValue& payload)
{
    QJsonObject params;

    if (payload.isString())
    {
        params.insert("config_json", payload.toString());
    }
    else if (payload.isObject())
    {
        params.insert("config_json",
                      QString::fromUtf8(QJsonDocument(payload.toObject())
                                            .toJson(QJsonDocument::Compact)));
    }
    else
    {
        // Nothing a host could apply.
        return QJsonObject();
    }

    // Nothing is kept back: everything the profile carries is written and the rest of the host is
    // left as it is.
    params.insert("keep_local", QJsonArray());
    params.insert("dry_run", false);
    return params;
}

//--------------------------------------------------------------------------------------------------
QJsonArray usersFromRecords(const QList<CredentialConfig>& records)
{
    QJsonArray array;

    for (const CredentialConfig& record : records)
    {
        // A record without a password has no pair to compute, and a host user with an empty
        // password is refused by the host anyway: one such record makes the whole export fail
        // rather than quietly leave a user out of the profile.
        const RouterUser user = RouterUser::create(record.username(), record.password());
        if (!user.isValid())
            return QJsonArray();

        QJsonObject entry;
        entry.insert("name", user.name);
        entry.insert("group", user.group);
        entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
        entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
        entry.insert("sessions", static_cast<qint64>(proto::peer::SESSION_TYPE_ALL));
        entry.insert("flags", static_cast<qint64>(User::ENABLED));

        array.append(entry);
    }

    return array;
}

//--------------------------------------------------------------------------------------------------
QJsonArray usersWithPassword(const QJsonArray& users, const QString& user_name,
                             const SecureString& password)
{
    QJsonArray result;
    bool found = false;

    for (const QJsonValue& value : users)
    {
        if (!value.isObject())
            return QJsonArray();

        QJsonObject entry = value.toObject();

        if (entry.value("name").toString().compare(user_name, Qt::CaseInsensitive) == 0)
        {
            const User user = makePair(user_name, entry.value("group").toString(), password);
            if (!user.isValid())
                return QJsonArray();

            entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
            entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
            found = true;
        }

        result.append(entry);
    }

    // A profile that holds no such user has nothing to change, and an empty answer tells the
    // caller so instead of writing back a list that looks unchanged.
    return found ? result : QJsonArray();
}

//--------------------------------------------------------------------------------------------------
QString sessionsToString(quint32 mask)
{
    QStringList parts;
    if (mask & 1) parts << "D";
    if (mask & 4) parts << "F";
    if (mask & 8) parts << "I";
    if (mask & 16) parts << "C";
    if (mask & 32) parts << "T";
    return parts.join(",");
}

//--------------------------------------------------------------------------------------------------
QString userListLabel(const QJsonObject& user)
{
    const QString letters =
        sessionsToString(static_cast<quint32>(user.value("sessions").toInteger()));

    QString label = letters.isEmpty()
        ? user.value("name").toString()
        : QStringLiteral("%1 (%2)").arg(user.value("name").toString(), letters);

    if (!(user.value("flags").toInteger() & User::ENABLED))
        label += QCoreApplication::translate("RouterProfileParams", " (disabled)");

    return label;
}

//--------------------------------------------------------------------------------------------------
QJsonObject hostConfigMerged(const QJsonObject& base, const QJsonObject& form_result)
{
    QJsonObject merged = base;

    const auto merge_section = [&merged, &form_result](const char* section_name,
                                                       const char* const* known_keys,
                                                       size_t known_count)
    {
        QJsonObject section = merged.value(section_name).toObject();
        const QJsonObject form_section = form_result.value(section_name).toObject();

        // The form decides every key it knows: absent from its result (the field is not
        // included) the key leaves the profile, present its value wins.
        for (size_t i = 0; i < known_count; ++i)
            section.remove(QLatin1String(known_keys[i]));

        for (auto it = form_section.begin(); it != form_section.end(); ++it)
            section.insert(it.key(), it.value());

        if (!section.isEmpty() || form_result.contains(section_name))
            merged.insert(section_name, section);
    };

    merge_section("system", kSystemKeys, std::size(kSystemKeys));
    merge_section("database", kDatabaseKeys, std::size(kDatabaseKeys));

    // A section the form does not write into at all (a payload of a newer format) is kept as
    // it stands; a top-level key of the form's own result, if it ever grows one, wins.
    for (auto it = form_result.begin(); it != form_result.end(); ++it)
    {
        if (it.key() == QLatin1String("system") || it.key() == QLatin1String("database"))
            continue;

        merged.insert(it.key(), it.value());
    }

    return merged;
}

//--------------------------------------------------------------------------------------------------
QJsonObject hostConfigFromSettings(const QJsonObject& settings)
{
    QJsonObject system;
    QJsonObject database;

    for (const char* key : kSystemKeys)
    {
        if (settings.contains(key))
            system.insert(key, settings.value(key));
    }

    for (const char* key : kDatabaseKeys)
    {
        if (!settings.contains(key))
            continue;

        QJsonValue value = settings.value(key);

        // The form shows the automatic confirmation interval in seconds; the host stores the
        // setting in milliseconds.
        if (QLatin1String(key) == QLatin1String("auto_confirmation_interval"))
            value = QJsonValue(value.toInteger() * 1000);

        database.insert(key, value);
    }

    QJsonObject config;
    if (!system.isEmpty())
        config.insert("system", system);
    if (!database.isEmpty())
        config.insert("database", database);
    return config;
}

//--------------------------------------------------------------------------------------------------
bool hostConfigToSettings(const QJsonObject& payload, QJsonObject* settings)
{
    if (!settings)
        return false;

    *settings = QJsonObject();

    if (!payload.isEmpty() && !payload.contains("system") && !payload.contains("database"))
    {
        // An object with neither section is not a host configuration - nothing to fill.
        // (An empty object is the blank form of a new profile and fills to no settings.)
        return false;
    }

    const QJsonObject system = payload.value("system").toObject();
    const QJsonObject database = payload.value("database").toObject();

    for (const char* key : kSystemKeys)
    {
        if (system.contains(key))
            settings->insert(key, system.value(key));
    }

    for (const char* key : kDatabaseKeys)
    {
        if (!database.contains(key))
            continue;

        QJsonValue value = database.value(key);

        if (QLatin1String(key) == QLatin1String("auto_confirmation_interval"))
            value = QJsonValue(value.toInteger() / 1000);

        settings->insert(key, value);
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
HostConfigSettingsError checkHostConfigSettings(const QJsonObject& settings)
{
    if (settings.isEmpty())
        return HostConfigSettingsError::kEmpty;

    if (settings.contains("update_check_frequency"))
    {
        const qint64 frequency = settings.value("update_check_frequency").toInteger();
        if (frequency != 1 && frequency != 7 && frequency != 30)
            return HostConfigSettingsError::kUpdateCheckFrequency;
    }

    if (settings.contains("one_time_password_length") &&
        settings.value("one_time_password_length").toInteger() < 0)
    {
        return HostConfigSettingsError::kOneTimePasswordLength;
    }

    if (settings.contains("one_time_password_characters") &&
        settings.value("one_time_password_characters").toInteger() < 0)
    {
        return HostConfigSettingsError::kOneTimePasswordCharacters;
    }

    if (settings.contains("one_time_password_expire") &&
        settings.value("one_time_password_expire").toInteger() < 0)
    {
        return HostConfigSettingsError::kOneTimePasswordExpire;
    }

    if (settings.contains("auto_confirmation_interval") &&
        settings.value("auto_confirmation_interval").toInteger() < 0)
    {
        return HostConfigSettingsError::kAutoConfirmationInterval;
    }

    // A one-time password that expires at once is not a password: included, its lifetime has
    // to be positive.
    if (settings.contains("one_time_password_expire") &&
        settings.value("one_time_password_expire").toInteger() <= 0)
    {
        return HostConfigSettingsError::kOneTimePasswordExpire;
    }

    // The unlock password pair travels together or not at all: both absent (the host keeps
    // its protection), both empty (the protection is taken off), or both the hex of a hash
    // and a salt in the sizes the host produces (32 and 256 bytes).
    const bool has_hash = settings.contains("password_hash");
    const bool has_salt = settings.contains("password_hash_salt");
    if (has_hash != has_salt)
        return HostConfigSettingsError::kPasswordPairIncomplete;

    if (has_hash)
    {
        const QString hash_hex = settings.value("password_hash").toString().trimmed().toLower();
        const QString salt_hex =
            settings.value("password_hash_salt").toString().trimmed().toLower();

        if (hash_hex.isEmpty() != salt_hex.isEmpty())
            return HostConfigSettingsError::kPasswordPairIncomplete;

        if (!hash_hex.isEmpty())
        {
            const QByteArray hash_bytes = QByteArray::fromHex(hash_hex.toLatin1());
            const QByteArray salt_bytes = QByteArray::fromHex(salt_hex.toLatin1());

            if (hash_bytes.toHex() != hash_hex.toLatin1() ||
                salt_bytes.toHex() != salt_hex.toLatin1() || hash_bytes.size() != 32 ||
                salt_bytes.size() != 256)
            {
                return HostConfigSettingsError::kPasswordPairFormat;
            }
        }
    }

    return HostConfigSettingsError::kNone;
}

//--------------------------------------------------------------------------------------------------
bool hostConfigSettingsValid(const QJsonObject& settings)
{
    return checkHostConfigSettings(settings) == HostConfigSettingsError::kNone;
}

} // namespace RouterProfileParams
