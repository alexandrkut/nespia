//
// Aspia Project
// Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#include "host/host_config_applier.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>

#include "base/build_config.h"
#include "base/logging.h"
#include "base/net/address.h"
#include "base/crypto/password_hash.h"
#include "base/crypto/srp_math.h"
#include "base/peer/user.h"
#include "base/time_types.h"
#include "host/database.h"
#include "host/system_settings.h"

namespace {
constexpr const char* kInitiatorKey = "initiator";
} // namespace

const char* const HostConfigApplier::kOk = "ok";
const char* const HostConfigApplier::kInvalidRequest = "invalid_request";
const char* const HostConfigApplier::kInvalidData = "invalid_data";
const char* const HostConfigApplier::kNotFound = "not_found";
const char* const HostConfigApplier::kAlreadyExists = "already_exists";
const char* const HostConfigApplier::kUserHasSessions = "user_has_sessions";
const char* const HostConfigApplier::kLastEnabledUser = "last_enabled_user";
const char* const HostConfigApplier::kNotSupported = "not_supported";

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::apply(const std::string& command_name,
                                                  const QJsonObject& params,
                                                  const std::string& initiator,
                                                  const std::function<bool(const QString&)>& has_active_sessions)
{
    Result result;

    if (command_name == "set_update_config")
        result = applySetUpdateConfig(params, initiator);
    else if (command_name == "add_user")
        result = applyAddUser(params, initiator);
    else if (command_name == "modify_user")
        result = applyModifyUser(params, initiator, has_active_sessions);
    else if (command_name == "remove_user")
        result = applyRemoveUser(params, initiator, has_active_sessions);
    else if (command_name == "get_host_users")
        result = applyGetHostUsers(params, initiator);
    else if (command_name == "set_access_config")
        result = applySetAccessConfig(params, initiator);
    else if (command_name == "set_onetime_config")
        result = applySetOnetimeConfig(params, initiator);
    else if (command_name == "replace_users")
        result = applyReplaceUsers(params, initiator);
    else if (command_name == "set_misc")
        result = applySetMisc(params, initiator);
    else if (command_name == "apply_full_config")
        result = applyFullConfig(params, initiator);
    else
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    // Fill the result payload for the router response if the specific method did not set it.
    if (result.result.isEmpty())
    {
        if (!result.diff.isEmpty())
            result.result = QString::fromUtf8(QJsonDocument(result.diff).toJson(QJsonDocument::Compact));
        else if (!result.applied.isEmpty())
            result.result = QString::fromUtf8(QJsonDocument(result.applied).toJson(QJsonDocument::Compact));
        else if (!result.snapshot.isEmpty())
            result.result = result.snapshot;
    }

    audit(initiator, command_name, result);
    return result;
}

//--------------------------------------------------------------------------------------------------
// Validation helpers
bool HostConfigApplier::validateUrl(const QString& url)
{
    if (url.isEmpty())
        return true; // empty = default server
    const QUrl parsed(url, QUrl::StrictMode);
    return parsed.isValid() && !parsed.host().isEmpty() &&
           (parsed.scheme() == "https" || parsed.scheme() == "http");
}

bool HostConfigApplier::validateKeyHex(const QString& hex)
{
    if (hex.isEmpty())
        return true; // empty = default key
    const QByteArray bytes = QByteArray::fromHex(hex.toLower().toLatin1());
    return bytes.size() == 32 && bytes.toHex() == hex.toLower().toLatin1();
}

bool HostConfigApplier::validateSessionMask(quint32 mask)
{
    // Known bits: DESKTOP(1)|FILE_TRANSFER(4)|SYSTEM_INFO(8)|CHAT(16)|TERMINAL(32) = 63
    constexpr quint32 kKnownMask = 0x3F;
    return (mask & ~kKnownMask) == 0;
}

bool HostConfigApplier::validateCharacterMask(qint64 mask)
{
    // Known bits: UPPER_CASE(1)|LOWER_CASE(2)|DIGITS(4)|SPECIAL(8) = 15. A bit outside the
    // set would be stored and read back as a character class nobody defined; a negative
    // value is out too - the mask is a set of bits, not a number.
    constexpr quint32 kKnownMask = 0xF;
    return mask >= 0 && (static_cast<quint32>(mask) & ~kKnownMask) == 0;
}

bool HostConfigApplier::validateGroup(const QString& group)
{
    // Group is an SRP group name; must be one SrpMath knows.
    return !group.isEmpty() && SrpMath::pairByGroup(group).has_value();
}

//--------------------------------------------------------------------------------------------------
QJsonObject HostConfigApplier::snapshotConfig()
{
    QJsonObject root;
    SystemSettings settings;
    root["system"] = QJsonObject{
        {"update_channel", settings.updateChannel()},
        {"preferred_video_capturer", static_cast<qint64>(settings.preferredVideoCapturer())},
        {"application_shutdown_disabled", settings.isApplicationShutdownDisabled()},
        {"auto_update_enabled", settings.isAutoUpdateEnabled()},
        {"update_check_frequency", settings.updateCheckFrequency()},
        {"update_server", settings.updateServer()},
    };

    Database& db = Database::instance();
    QJsonObject db_obj;
    db_obj["tcp_port"] = db.tcpPort();
    db_obj["router_enabled"] = db.isRouterEnabled();
    db_obj["router_address"] = db.routerAddress().toString();
    db_obj["router_public_key"] = QString::fromLatin1(db.routerPublicKey().toHex());
    db_obj["connect_confirmation"] = db.connectConfirmation();
    db_obj["no_user_action"] = static_cast<int>(db.noUserAction());
    db_obj["auto_confirmation_interval"] = static_cast<qint64>(db.autoConfirmationInterval().count());
    db_obj["one_time_password"] = db.oneTimePassword();
    db_obj["one_time_password_expire"] = static_cast<qint64>(db.oneTimePasswordExpire().count());
    db_obj["one_time_password_length"] = db.oneTimePasswordLength();
    db_obj["one_time_password_characters"] = static_cast<qint64>(db.oneTimePasswordCharacters());
    // The protection of the settings tab, as stored: both empty when there is none. The
    // snapshot carries them the way it carries the users' salt/verifier pairs - the router
    // is the administrator's own channel, and rollback needs the pair as it was.
    db_obj["password_hash"] = QString::fromLatin1(db.passwordHash().toHex());
    db_obj["password_hash_salt"] = QString::fromLatin1(db.passwordHashSalt().toHex());

    QJsonArray users_array;
    for (const User& u : db.userList())
    {
        QJsonObject uo;
        uo["name"] = u.name;
        uo["group"] = u.group;
        uo["salt"] = QString::fromLatin1(u.salt.toHex());
        uo["verifier"] = QString::fromLatin1(u.verifier.toHex());
        uo["sessions"] = static_cast<qint64>(u.sessions);
        uo["flags"] = static_cast<qint64>(u.flags);
        users_array.append(uo);
    }
    db_obj["users"] = users_array;
    root["database"] = db_obj;
    return root;
}

//--------------------------------------------------------------------------------------------------
void HostConfigApplier::audit(const std::string& initiator, const std::string& command, const Result& result)
{
    // Reads (get_*) are routine, especially under bulk runs: keep them at TRACE
    // so they don't flood the log. Mutations stay loud.
    if (command.rfind("get_", 0) == 0)
    {
        LOG(TRACE) << "Host config command '" << command << "' from '" << initiator
                   << "': " << result.error_code.toStdString();
    }
    else
    {
        LOG(INFO) << "Host config command '" << command << "' from '" << initiator
                  << "': " << result.error_code.toStdString()
                  << (result.restart_required ? " (restart required)" : "");
    }
}

//--------------------------------------------------------------------------------------------------
// applySetUpdateConfig
HostConfigApplier::Result HostConfigApplier::applySetUpdateConfig(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    SystemSettings settings;

    const QString server = params.value("update_server").toString(settings.updateServer()).trimmed();
    const QString channel = params.value("update_channel").toString(settings.updateChannel()).trimmed();
    const bool auto_update = params.value("auto_update_enabled").toBool(settings.isAutoUpdateEnabled());
    const int freq = params.value("update_check_frequency").toInt(settings.updateCheckFrequency());

    // The host offers only day/week/month; anything else is rejected.
    if (freq != 1 && freq != 7 && freq != 30)
    {
        result.error_code = kInvalidData;
        return result;
    }

    if (!validateUrl(server))
    {
        result.error_code = kInvalidData;
        return result;
    }

    // diff
    if (settings.updateServer() != server)
        result.diff["update_server"] = QJsonObject{{"old", settings.updateServer()}, {"new", server}};
    if (settings.updateChannel() != channel)
        result.diff["update_channel"] = QJsonObject{{"old", settings.updateChannel()}, {"new", channel}};
    if (settings.isAutoUpdateEnabled() != auto_update)
        result.diff["auto_update_enabled"] = QJsonObject{{"old", settings.isAutoUpdateEnabled()}, {"new", auto_update}};
    if (settings.updateCheckFrequency() != freq)
        result.diff["update_check_frequency"] = QJsonObject{{"old", settings.updateCheckFrequency()}, {"new", freq}};

    // snapshot
    result.snapshot = QString::fromUtf8(QJsonDocument(QJsonObject{{"system", QJsonObject{
        {"update_server", settings.updateServer()},
        {"update_channel", settings.updateChannel()},
        {"auto_update_enabled", settings.isAutoUpdateEnabled()},
        {"update_check_frequency", settings.updateCheckFrequency()},
    }}}).toJson(QJsonDocument::Compact));

    // apply
    settings.setUpdateServer(server);
    settings.setUpdateChannel(channel);
    settings.setAutoUpdateEnabled(auto_update);
    settings.setUpdateCheckFrequency(freq);
    settings.sync();
    LOG(INFO) << "Update config applied: server=" << server << " channel=" << channel
              << " auto=" << auto_update << " freq=" << freq << " file=" << settings.filePath();

    // Read back to prove the write stuck (independent of telemetry caching). A mismatch means
    // the settings could not be persisted.
    {
        SystemSettings check;
        if (check.updateServer() != server ||
            check.updateChannel() != channel ||
            check.isAutoUpdateEnabled() != auto_update ||
            check.updateCheckFrequency() != freq)
        {
            LOG(ERROR) << "Update config read-back mismatch";
            result.error_code = "sync_failed";
            return result;
        }
    }

    result.applied = QJsonObject{
        {"update_server", server},
        {"update_channel", channel},
        {"auto_update_enabled", auto_update},
        {"update_check_frequency", freq},
    };
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applyAddUser(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    const QString name = params.value("name").toString().trimmed();
    const QString group = params.value("group").toString().trimmed();
    const QString salt_hex = params.value("salt").toString().trimmed().toLower();
    const QString verifier_hex = params.value("verifier").toString().trimmed().toLower();
    const quint32 sessions = static_cast<quint32>(params.value("sessions").toInteger());
    const quint32 flags = static_cast<quint32>(params.value("flags").toInteger());

    if (name.isEmpty() || !validateGroup(group))
    {
        result.error_code = kInvalidData;
        return result;
    }
    if (name.startsWith('#'))
    {
        result.error_code = kInvalidData;
        return result;
    }
    if (!validateSessionMask(sessions))
    {
        result.error_code = kInvalidData;
        return result;
    }
    // Zero flags is a disabled user and is accepted as one - the caller that adds an account
    // deliberately disabled means it. Any other bit is not a flags value this build knows.
    if (flags & ~static_cast<quint32>(User::ENABLED))
    {
        result.error_code = kInvalidData;
        return result;
    }
    const QByteArray salt = QByteArray::fromHex(salt_hex.toLatin1());
    const QByteArray verifier = QByteArray::fromHex(verifier_hex.toLatin1());
    if (salt.size() != 64 || verifier.isEmpty() || verifier.size() > 1024) // salt is 64 bytes; verifier size depends on group
    {
        result.error_code = kInvalidData;
        return result;
    }
    if (salt.toHex() != salt_hex.toLatin1() || verifier.toHex() != verifier_hex.toLatin1())
    {
        result.error_code = kInvalidData;
        return result;
    }

    // Verify the verifier is valid for the chosen group.
    std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(group);
    if (!ng.has_value() || !SrpMath::verify_v(BigNum::fromByteArray(verifier), BigNum::fromStdString(ng->first)))
    {
        result.error_code = kInvalidData;
        return result;
    }

    // Duplicate name check
    for (const User& u : db.userList())
    {
        if (u.name.compare(name, Qt::CaseInsensitive) == 0)
        {
            result.error_code = kAlreadyExists;
            return result;
        }
    }

    User user;
    user.name = name;
    user.group = group;
    user.salt = salt;
    user.verifier = verifier;
    user.sessions = sessions;
    user.flags = flags;

    if (!db.addUser(user))
    {
        result.error_code = kInvalidData;
        return result;
    }

    result.applied = QJsonObject{
        {"name", name},
        {"group", group},
        {"sessions", static_cast<qint64>(sessions)},
        {"flags", static_cast<qint64>(flags)},
    };
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applyModifyUser(const QJsonObject& params, const std::string& /*initiator*/,
                                                           const std::function<bool(const QString&)>& has_active_sessions)
{
    // ... (keep existing code, add active-session guard)
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    const qint64 entry_id = params.value("entry_id").toInteger(-1);
    const QString name = params.value("name").toString().trimmed();
    const QString group = params.value("group").toString().trimmed();

    // Find the user
    QVector<User> users = db.userList();
    int idx = -1;
    for (int i = 0; i < users.size(); ++i)
    {
        if (entry_id > 0 && users[i].entry_id == entry_id)
        {
            idx = i;
            break;
        }
        if (entry_id <= 0 && !name.isEmpty() && users[i].name.compare(name, Qt::CaseInsensitive) == 0)
        {
            idx = i;
            break;
        }
    }
    if (idx < 0)
    {
        result.error_code = kNotFound;
        return result;
    }

    User& target = users[idx];

    // Guard: names starting with # are one-time users, managed by RouterManager
    if (target.name.startsWith('#'))
    {
        result.error_code = kInvalidData;
        return result;
    }

    // Guard: active sessions on this username (all sessions of the account).
    const bool force = params.value("force").toBool(false);
    if (has_active_sessions && has_active_sessions(target.name) && !force)
    {
        result.error_code = kUserHasSessions;
        return result;
    }


    // Guard: disabling the last enabled user
    if (params.contains("flags"))
    {
        const quint32 new_flags = static_cast<quint32>(params.value("flags").toInteger());

        // Zero flags is a disabled user and is accepted as one - the caller that disables an
        // account deliberately means it. Any other bit is not a flags value this build knows,
        // refused here so it never reaches the database (the same rule add_user has).
        if (new_flags & ~static_cast<quint32>(User::ENABLED))
        {
            result.error_code = kInvalidData;
            return result;
        }

        if (!(new_flags & User::ENABLED) && (target.flags & User::ENABLED))
        {
            int enabled_count = 0;
            for (const User& u : users)
            {
                if (u.entry_id != target.entry_id && (u.flags & User::ENABLED))
                    ++enabled_count;
            }
            if (enabled_count == 0)
            {
                result.error_code = kLastEnabledUser;
                return result;
            }
        }
    }

    // Apply changes
    if (params.contains("name"))
    {
        const QString new_name = params.value("name").toString().trimmed();
        if (new_name.isEmpty() || new_name.startsWith('#'))
        {
            result.error_code = kInvalidData;
            return result;
        }
        // Duplicate name check
        for (const User& u : users)
        {
            if (u.entry_id != target.entry_id && u.name.compare(new_name, Qt::CaseInsensitive) == 0)
            {
                result.error_code = kAlreadyExists;
                return result;
            }
        }
        target.name = new_name;
    }

    bool group_changed = false;
    bool salt_changed = false;
    bool verifier_changed = false;

    if (params.contains("group"))
    {
        const QString g = params.value("group").toString().trimmed();
        if (!validateGroup(g))
        {
            result.error_code = kInvalidData;
            return result;
        }
        group_changed = g != target.group;
        target.group = g;
    }

    if (params.contains("salt"))
    {
        const QString salt_hex = params.value("salt").toString().trimmed().toLower();
        const QByteArray salt = QByteArray::fromHex(salt_hex.toLatin1());
        if (salt.size() != 64 || salt.toHex() != salt_hex.toLatin1())
        {
            result.error_code = kInvalidData;
            return result;
        }
        target.salt = salt;
        salt_changed = true;
    }

    if (params.contains("verifier"))
    {
        const QString ver_hex = params.value("verifier").toString().trimmed().toLower();
        const QByteArray verifier = QByteArray::fromHex(ver_hex.toLatin1());
        if (verifier.isEmpty() || verifier.size() > 1024 || verifier.toHex() != ver_hex.toLatin1())
        {
            result.error_code = kInvalidData;
            return result;
        }
        target.verifier = verifier;
        verifier_changed = true;
    }

    // The verifier belongs to the parameters of its group: moving the user without a freshly
    // computed pair would leave an account that can never sign in, so a group change goes only
    // together with a new salt and verifier - the shape every caller that changes it sends.
    if (group_changed && !(salt_changed && verifier_changed))
    {
        result.error_code = kInvalidData;
        return result;
    }

    // The verifier must be one the group it will be used with accepts - the same check add_user
    // makes. Only a pair or a group that moved is judged: a rename or a session change never
    // re-judges what the host already holds.
    if (group_changed || salt_changed || verifier_changed)
    {
        const std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(target.group);
        if (!ng.has_value() ||
            !SrpMath::verify_v(BigNum::fromByteArray(target.verifier),
                               BigNum::fromStdString(ng->first)))
        {
            result.error_code = kInvalidData;
            return result;
        }
    }

    if (params.contains("sessions"))
    {
        const quint32 mask = static_cast<quint32>(params.value("sessions").toInteger());
        if (!validateSessionMask(mask))
        {
            result.error_code = kInvalidData;
            return result;
        }
        target.sessions = mask;
    }

    if (params.contains("flags"))
    {
        // The bits are validated where the flags are first read, before the guards above.
        target.flags = static_cast<quint32>(params.value("flags").toInteger());
    }

    if (!db.modifyUser(target))
    {
        result.error_code = kInvalidData;
        return result;
    }

    result.applied = QJsonObject{
        {"entry_id", target.entry_id},
        {"name", target.name},
        {"group", target.group},
        {"sessions", static_cast<qint64>(target.sessions)},
        {"flags", static_cast<qint64>(target.flags)},
    };
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applyRemoveUser(const QJsonObject& params, const std::string& /*initiator*/,
                                                           const std::function<bool(const QString&)>& has_active_sessions)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    const qint64 entry_id = params.value("entry_id").toInteger(-1);
    const QString name = params.value("name").toString().trimmed();

    QVector<User> users = db.userList();
    int idx = -1;
    for (int i = 0; i < users.size(); ++i)
    {
        if (entry_id > 0 && users[i].entry_id == entry_id)
        {
            idx = i;
            break;
        }
        if (entry_id <= 0 && !name.isEmpty() && users[i].name.compare(name, Qt::CaseInsensitive) == 0)
        {
            idx = i;
            break;
        }
    }
    if (idx < 0)
    {
        result.error_code = kNotFound;
        return result;
    }

    User& target = users[idx];

    if (target.name.startsWith('#'))
    {
        result.error_code = kInvalidData;
        return result;
    }

    // Guard: active sessions on this username (all sessions of the account).
    const bool force = params.value("force").toBool(false);
    if (has_active_sessions && has_active_sessions(target.name) && !force)
    {
        result.error_code = kUserHasSessions;
        return result;
    }


    // Guard: last enabled user
    int enabled_count = 0;
    for (const User& u : users)
    {
        if (u.entry_id != target.entry_id && (u.flags & User::ENABLED))
            ++enabled_count;
    }
    if ((target.flags & User::ENABLED) && enabled_count == 0)
    {
        result.error_code = kLastEnabledUser;
        return result;
    }

    if (!db.removeUser(target.entry_id))
    {
        result.error_code = kInvalidData;
        return result;
    }

    result.applied = QJsonObject{{"entry_id", target.entry_id}, {"name", target.name}};
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applyGetHostUsers(const QJsonObject& /*params*/, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    QJsonArray arr;
    for (const User& u : db.userList())
    {
        QJsonObject o;
        o["entry_id"] = u.entry_id;
        o["name"] = u.name;
        o["group"] = u.group;
        o["salt"] = QString::fromLatin1(u.salt.toHex());
        o["verifier"] = QString::fromLatin1(u.verifier.toHex());
        o["sessions"] = static_cast<qint64>(u.sessions);
        o["flags"] = static_cast<qint64>(u.flags);
        arr.append(o);
    }
    result.result = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applySetAccessConfig(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    // Judged before anything is written: the setters take the values as they come, so an
    // unknown value would be cast into the enum instead of being refused. The rules are the
    // ones the profile editor applies on its side (hostConfigSettingsValid).
    if (params.contains("no_user_action"))
    {
        const qint64 action = params.value("no_user_action").toInteger();
        if (action != static_cast<qint64>(Database::NoUserAction::ACCEPT) &&
            action != static_cast<qint64>(Database::NoUserAction::REJECT))
        {
            result.error_code = kInvalidData;
            return result;
        }
    }

    if (params.contains("auto_confirmation_interval") &&
        params.value("auto_confirmation_interval").toInteger() < 0)
    {
        result.error_code = kInvalidData;
        return result;
    }

    if (params.contains("connect_confirmation"))
        db.setConnectConfirmation(params.value("connect_confirmation").toBool());
    if (params.contains("no_user_action"))
        db.setNoUserAction(static_cast<Database::NoUserAction>(params.value("no_user_action").toInt()));
    if (params.contains("auto_confirmation_interval"))
        db.setAutoConfirmationInterval(MilliSeconds(params.value("auto_confirmation_interval").toInteger()));

    result.applied = params;
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applySetOnetimeConfig(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    // Judged before anything is written: the setters take the values as they come, so a value
    // outside its range would be clamped into place instead of being refused. The rules are
    // the ones the profile editor applies on its side (hostConfigSettingsValid).
    if (params.contains("one_time_password_expire") &&
        params.value("one_time_password_expire").toInteger() <= 0)
    {
        result.error_code = kInvalidData;
        return result;
    }

    if (params.contains("one_time_password_length") &&
        params.value("one_time_password_length").toInteger() < 0)
    {
        result.error_code = kInvalidData;
        return result;
    }

    if (params.contains("one_time_password_characters") &&
        !validateCharacterMask(params.value("one_time_password_characters").toInteger()))
    {
        result.error_code = kInvalidData;
        return result;
    }

    if (params.contains("one_time_password"))
        db.setOneTimePassword(params.value("one_time_password").toBool());
    // The ceiling of 12 hours stays a clamp, not a refusal: the editor accepts anything up to
    // it and the host has always cut longer values down.
    if (params.contains("one_time_password_expire"))
        db.setOneTimePasswordExpire(qMin(MilliSeconds(params.value("one_time_password_expire").toInteger()), MilliSeconds(Hours(12))));
    if (params.contains("one_time_password_length"))
        db.setOneTimePasswordLength(qMax(params.value("one_time_password_length").toInt(), 8));
    if (params.contains("one_time_password_characters"))
        db.setOneTimePasswordCharacters(static_cast<quint32>(params.value("one_time_password_characters").toInteger()));

    result.applied = params;
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applyReplaceUsers(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    const QJsonArray arr = params.value("users").toArray();
    QVector<User> new_users;
    for (const QJsonValue& v : arr)
    {
        const QJsonObject o = v.toObject();
        User u;
        u.name = o.value("name").toString().trimmed();
        u.group = o.value("group").toString().trimmed();
        u.salt = QByteArray::fromHex(o.value("salt").toString().toLatin1());
        u.verifier = QByteArray::fromHex(o.value("verifier").toString().toLatin1());
        u.sessions = static_cast<quint32>(o.value("sessions").toInteger());
        // As written: a record with zero flags is a disabled user and is stored disabled. The
        // profile that carries it means it disabled - coercing it to enabled here would apply
        // something different from what the profile says. (A record with no flags field at all
        // also lands here as zero; the callers that build these records always write the
        // field, and a caller that does not mean the account disabled gets exactly that.)
        u.flags = static_cast<quint32>(o.value("flags").toInteger());

        // Any bit beyond the one this build knows is not a flags value, refused the same way
        // add_user and modify_user refuse it - a zero (a deliberately disabled account) is
        // still accepted, as the comment above says.
        if (!u.isValid() || u.name.isEmpty() || u.name.startsWith('#') ||
            !validateGroup(u.group) || !validateSessionMask(u.sessions) ||
            (u.flags & ~static_cast<quint32>(User::ENABLED)))
        {
            result.error_code = kInvalidData;
            return result;
        }
        new_users.append(u);
    }

    // No guard on the final set: it may be empty (every user taken off the host - a legal
    // outcome of unapplying the last profile) or all disabled. The guard that used to stand
    // here protected nothing - an empty list was always deletable through apply_full_config -
    // but broke exactly those legal cases.

    // Dry-run: compute diff, don't write
    const bool dry_run = params.value("dry_run").toBool(false);
    if (dry_run)
    {
        QJsonObject diff;
        // Simplified diff: counts
        diff["old_count"] = db.userList().size();
        diff["new_count"] = new_users.size();
        result.diff = diff;
        result.error_code = kOk;
        return result;
    }

    if (!db.replaceUsers(new_users))
    {
        result.error_code = kInvalidData;
        return result;
    }

    result.applied = QJsonObject{{"count", static_cast<qint64>(new_users.size())}};
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applySetMisc(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    SystemSettings settings;
    if (params.contains("preferred_video_capturer"))
        settings.setPreferredVideoCapturer(static_cast<quint32>(params.value("preferred_video_capturer").toInteger()));
    if (params.contains("application_shutdown_disabled"))
        settings.setApplicationShutdownDisabled(params.value("application_shutdown_disabled").toBool());

    result.applied = params;
    result.error_code = kOk;
    return result;
}

//--------------------------------------------------------------------------------------------------
HostConfigApplier::Result HostConfigApplier::applyFullConfig(const QJsonObject& params, const std::string& /*initiator*/)
{
    Result result;
    Database& db = Database::instance();
    if (!db.isValid())
    {
        result.error_code = kInvalidRequest;
        return result;
    }

    const QJsonArray keep_local = params.value("keep_local").toArray();
    QSet<QString> keep;
    for (const QJsonValue& v : keep_local)
        keep.insert(v.toString());

    const bool dry_run = params.value("dry_run").toBool(false);

    // The config arrives in the "config_json" envelope (a JSON string or object), per the
    // apply_full_config{config_json, keep_local[], dry_run} contract. Top-level "system" /
    // "database" are accepted as a fallback.
    QJsonObject cfg;
    const QJsonValue config_json = params.value("config_json");
    if (config_json.isString())
    {
        QJsonParseError parse_error;
        QJsonDocument config_doc = QJsonDocument::fromJson(config_json.toString().toUtf8(), &parse_error);
        if (parse_error.error != QJsonParseError::NoError || !config_doc.isObject())
        {
            result.error_code = kInvalidData;
            return result;
        }
        cfg = config_doc.object();
    }
    else if (config_json.isObject())
    {
        cfg = config_json.toObject();
    }
    else
    {
        if (params.contains("system") && params["system"].isObject())
            cfg["system"] = params["system"].toObject();
        if (params.contains("database") && params["database"].isObject())
            cfg["database"] = params["database"].toObject();
    }

    if (cfg.isEmpty())
    {
        result.error_code = kInvalidData;
        return result;
    }

    // Snapshot before any write
    result.snapshot = QString::fromUtf8(QJsonDocument(snapshotConfig()).toJson(QJsonDocument::Compact));

    // The unlock password pair, parsed and validated here so the apply below writes it whole
    // or not at all: both keys absent leaves the protection alone, both empty clear it, both
    // non-empty must be the hex of a hash and a salt in the sizes the host itself produces.
    bool has_password_pair = false;
    bool clear_password = false;
    QByteArray new_password_hash;
    QByteArray new_password_salt;

    // Validate first (before any write)
    // Users
    if (!keep.contains("users") && cfg.contains("database") && cfg["database"].isObject())
    {
        const QJsonObject db_obj = cfg["database"].toObject();
        // Absent "users" leaves the list alone; a present array, even an empty one, replaces it.
        // The empty array is the explicit "remove every user" request, so it is not an error; a
        // present non-array value is a malformed request.
        const QJsonValue users_value = db_obj.value("users");
        if (!users_value.isUndefined())
        {
            if (!users_value.isArray())
            {
                result.error_code = kInvalidData;
                return result;
            }

            const QJsonArray arr = users_value.toArray();
            int enabled = 0;
            for (const QJsonValue& v : arr)
            {
                const QJsonObject o = v.toObject();
                const QString name = o.value("name").toString().trimmed();
                if (name.isEmpty() || name.startsWith('#'))
                {
                    result.error_code = kInvalidData;
                    return result;
                }
                const QString group = o.value("group").toString().trimmed();
                if (!validateGroup(group))
                {
                    result.error_code = kInvalidData;
                    return result;
                }
                const quint32 sessions = static_cast<quint32>(o.value("sessions").toInteger());
                if (!validateSessionMask(sessions))
                {
                    result.error_code = kInvalidData;
                    return result;
                }
                const quint32 flags = static_cast<quint32>(o.value("flags").toInteger());
                if (flags & ~User::ENABLED)
                {
                    result.error_code = kInvalidData;
                    return result;
                }
                if (flags & User::ENABLED)
                    ++enabled;
            }
            if (!arr.isEmpty() && enabled == 0)
            {
                result.error_code = kLastEnabledUser;
                return result;
            }
        }
    }

    if (!keep.contains("database") && cfg.contains("database") && cfg["database"].isObject())
    {
        const QJsonObject db_obj = cfg["database"].toObject();

        const bool has_hash = db_obj.contains("password_hash");
        const bool has_salt = db_obj.contains("password_hash_salt");

        if (has_hash != has_salt)
        {
            result.error_code = kInvalidData;
            return result;
        }

        if (has_hash)
        {
            const QString hash_hex =
                db_obj.value("password_hash").toString().trimmed().toLower();
            const QString salt_hex =
                db_obj.value("password_hash_salt").toString().trimmed().toLower();

            if (hash_hex.isEmpty() && salt_hex.isEmpty())
            {
                clear_password = true;
            }
            else if (hash_hex.isEmpty() != salt_hex.isEmpty())
            {
                result.error_code = kInvalidData;
                return result;
            }
            else
            {
                const QByteArray hash_bytes = QByteArray::fromHex(hash_hex.toLatin1());
                const QByteArray salt_bytes = QByteArray::fromHex(salt_hex.toLatin1());

                // The hex must be the encoding QBA::toHex produces (Database stores it that
                // way), and the sizes are the ones setPassword writes: a 256-byte salt
                // (kPasswordHashSaltSize in database.cc) and a SCRYPT hash.
                if (hash_bytes.toHex() != hash_hex.toLatin1() ||
                    salt_bytes.toHex() != salt_hex.toLatin1() ||
                    hash_bytes.size() != static_cast<int>(PasswordHash::kBytesSize) ||
                    salt_bytes.size() != 256)
                {
                    result.error_code = kInvalidData;
                    return result;
                }

                has_password_pair = true;
                new_password_hash = hash_bytes;
                new_password_salt = salt_bytes;
            }
        }
    }

    // The scalar settings of the database, judged before anything is written: the setters
    // below take the values as they come - a port into quint16, a duration into milliseconds,
    // an int into the enum - so a value outside its range would be truncated or wrapped
    // instead of being refused, and a refusal after the first write would leave the settings
    // half applied. The rules are the ones the profile editor applies on its side
    // (RouterProfileParams::hostConfigSettingsValid), plus the range of the port and of the
    // enum, which only the host knows.
    if (!keep.contains("database") && cfg.contains("database") && cfg["database"].isObject())
    {
        const QJsonObject db_obj = cfg["database"].toObject();

        if (db_obj.contains("tcp_port"))
        {
            const qint64 port = db_obj["tcp_port"].toInteger();
            if (port < 1 || port > 65535)
            {
                result.error_code = kInvalidData;
                return result;
            }
        }

        if (db_obj.contains("no_user_action"))
        {
            const qint64 action = db_obj["no_user_action"].toInteger();
            if (action != static_cast<qint64>(Database::NoUserAction::ACCEPT) &&
                action != static_cast<qint64>(Database::NoUserAction::REJECT))
            {
                result.error_code = kInvalidData;
                return result;
            }
        }

        if (db_obj.contains("auto_confirmation_interval") &&
            db_obj["auto_confirmation_interval"].toInteger() < 0)
        {
            result.error_code = kInvalidData;
            return result;
        }

        // Above zero the way the editor requires it: a password that expires at once is not a
        // password. The ceiling of 12 hours stays a clamp, not a refusal - the editor accepts
        // anything up to it and the host has always cut longer values down.
        if (db_obj.contains("one_time_password_expire") &&
            db_obj["one_time_password_expire"].toInteger() <= 0)
        {
            result.error_code = kInvalidData;
            return result;
        }

        if (db_obj.contains("one_time_password_length") &&
            db_obj["one_time_password_length"].toInteger() < 0)
        {
            result.error_code = kInvalidData;
            return result;
        }

        if (db_obj.contains("one_time_password_characters") &&
            !validateCharacterMask(db_obj["one_time_password_characters"].toInteger()))
        {
            result.error_code = kInvalidData;
            return result;
        }
    }

    if (dry_run)
    {
        // Compute diff
        QJsonObject diff;
        // System settings diff
        if (!keep.contains("system") && cfg.contains("system") && cfg["system"].isObject())
        {
            const QJsonObject sys = cfg["system"].toObject();
            SystemSettings settings;
            QJsonObject sys_diff;
            if (sys.contains("update_server") && sys["update_server"].toString() != settings.updateServer())
                sys_diff["update_server"] = QJsonObject{{"old", settings.updateServer()}, {"new", sys["update_server"].toString()}};
            if (sys.contains("auto_update_enabled") && sys["auto_update_enabled"].toBool() != settings.isAutoUpdateEnabled())
                sys_diff["auto_update_enabled"] = QJsonObject{{"old", settings.isAutoUpdateEnabled()}, {"new", sys["auto_update_enabled"].toBool()}};
            if (sys.contains("update_channel") && sys["update_channel"].toString() != settings.updateChannel())
                sys_diff["update_channel"] = QJsonObject{{"old", settings.updateChannel()}, {"new", sys["update_channel"].toString()}};
            if (sys.contains("update_check_frequency") && sys["update_check_frequency"].toInt() != settings.updateCheckFrequency())
                sys_diff["update_check_frequency"] = QJsonObject{{"old", settings.updateCheckFrequency()}, {"new", sys["update_check_frequency"].toInt()}};
            if (sys.contains("preferred_video_capturer") && sys["preferred_video_capturer"].toInteger() != settings.preferredVideoCapturer())
                sys_diff["preferred_video_capturer"] = QJsonObject{{"old", static_cast<qint64>(settings.preferredVideoCapturer())}, {"new", sys["preferred_video_capturer"].toInteger()}};
            if (sys.contains("application_shutdown_disabled") && sys["application_shutdown_disabled"].toBool() != settings.isApplicationShutdownDisabled())
                sys_diff["application_shutdown_disabled"] = QJsonObject{{"old", settings.isApplicationShutdownDisabled()}, {"new", sys["application_shutdown_disabled"].toBool()}};
            if (!sys_diff.isEmpty())
                diff["system"] = sys_diff;
        }
        // Users diff (counts only for simplicity)
        if (!keep.contains("users") && cfg.contains("database") && cfg["database"].isObject())
        {
            const QJsonObject db_obj = cfg["database"].toObject();
            if (db_obj.contains("users"))
            {
                const int old_count = db.userList().size();
                const int new_count = db_obj["users"].toArray().size();
                diff["users"] = QJsonObject{{"old_count", old_count}, {"new_count", new_count}};
            }
        }
        result.diff = diff;
        result.error_code = kOk;
        return result;
    }

    // Apply: system settings
    if (!keep.contains("system") && cfg.contains("system") && cfg["system"].isObject())
    {
        const QJsonObject sys = cfg["system"].toObject();
        SystemSettings settings;
        if (sys.contains("update_channel"))
            settings.setUpdateChannel(sys["update_channel"].toString());
        if (sys.contains("preferred_video_capturer"))
            settings.setPreferredVideoCapturer(static_cast<quint32>(sys["preferred_video_capturer"].toInteger()));
        if (sys.contains("application_shutdown_disabled"))
            settings.setApplicationShutdownDisabled(sys["application_shutdown_disabled"].toBool());
        if (sys.contains("auto_update_enabled"))
            settings.setAutoUpdateEnabled(sys["auto_update_enabled"].toBool());
        if (sys.contains("update_check_frequency"))
        {
            const int freq = sys["update_check_frequency"].toInt();
            if (freq != 1 && freq != 7 && freq != 30)
            {
                result.error_code = kInvalidData;
                return result;
            }
            settings.setUpdateCheckFrequency(freq);
        }
        if (sys.contains("update_server"))
        {
            const QString server = sys["update_server"].toString().trimmed();
            if (validateUrl(server))
                settings.setUpdateServer(server);
        }
        settings.sync();
    }

    // Apply: database settings (except users)
    if (!keep.contains("database") && cfg.contains("database") && cfg["database"].isObject())
    {
        const QJsonObject db_obj = cfg["database"].toObject();
        Database& db = Database::instance();
        if (db_obj.contains("tcp_port"))
            db.setTcpPort(static_cast<quint16>(db_obj["tcp_port"].toInt()));
        if (db_obj.contains("router_enabled"))
            db.setRouterEnabled(db_obj["router_enabled"].toBool());
        if (db_obj.contains("router_address"))
            db.setRouterAddress(Address::fromString(db_obj["router_address"].toString(), kDefaultRouterHostTcpPort));
        if (db_obj.contains("router_public_key"))
            db.setRouterPublicKey(QByteArray::fromHex(db_obj["router_public_key"].toString().toLatin1()));
        if (db_obj.contains("connect_confirmation"))
            db.setConnectConfirmation(db_obj["connect_confirmation"].toBool());
        if (db_obj.contains("no_user_action"))
            db.setNoUserAction(static_cast<Database::NoUserAction>(db_obj["no_user_action"].toInt()));
        if (db_obj.contains("auto_confirmation_interval"))
            db.setAutoConfirmationInterval(MilliSeconds(db_obj["auto_confirmation_interval"].toInteger()));
        if (db_obj.contains("one_time_password"))
            db.setOneTimePassword(db_obj["one_time_password"].toBool());
        if (db_obj.contains("one_time_password_expire"))
            db.setOneTimePasswordExpire(qMin(MilliSeconds(db_obj["one_time_password_expire"].toInteger()), MilliSeconds(Hours(12))));
        if (db_obj.contains("one_time_password_length"))
            db.setOneTimePasswordLength(qMax(db_obj["one_time_password_length"].toInt(), 8));
        if (db_obj.contains("one_time_password_characters"))
            db.setOneTimePasswordCharacters(static_cast<quint32>(db_obj["one_time_password_characters"].toInteger()));
        // The validated pair: stored as given, no recomputation - the caller computed the
        // hash with the same PasswordHash the host dialog uses.
        if (clear_password)
        {
            db.clearPassword();
        }
        else if (has_password_pair)
        {
            if (!db.setPasswordHash(new_password_hash) ||
                !db.setPasswordHashSalt(new_password_salt))
            {
                result.error_code = kInvalidData;
                return result;
            }
        }
    }

    // Apply: users
    if (!keep.contains("users") && cfg.contains("database") && cfg["database"].isObject())
    {
        const QJsonObject db_obj = cfg["database"].toObject();
        // Same rule as the validation above: absent leaves the users, a present array (empty
        // included) replaces them exactly, and a non-array value is malformed.
        const QJsonValue users_value = db_obj.value("users");
        if (!users_value.isUndefined())
        {
            if (!users_value.isArray())
            {
                result.error_code = kInvalidData;
                return result;
            }

            const QJsonArray arr = users_value.toArray();
            QVector<User> new_users;
            for (const QJsonValue& v : arr)
            {
                const QJsonObject o = v.toObject();
                User u;
                u.name = o.value("name").toString().trimmed();
                u.group = o.value("group").toString().trimmed();
                u.salt = QByteArray::fromHex(o.value("salt").toString().toLatin1());
                u.verifier = QByteArray::fromHex(o.value("verifier").toString().toLatin1());
                u.sessions = static_cast<quint32>(o.value("sessions").toInteger());
                u.flags = static_cast<quint32>(o.value("flags").toInteger());

                if (!u.isValid() || u.name.isEmpty() || u.name.startsWith('#') ||
                    !validateGroup(u.group) || !validateSessionMask(u.sessions))
                {
                    result.error_code = kInvalidData;
                    return result;
                }
                new_users.append(u);
            }

            // Guard: at least one enabled user
            int enabled = 0;
            for (const User& u : new_users)
                if (u.flags & User::ENABLED) ++enabled;
            if (!new_users.isEmpty() && enabled == 0)
            {
                result.error_code = kLastEnabledUser;
                return result;
            }

            if (!Database::instance().replaceUsers(new_users))
            {
                result.error_code = kInvalidData;
                return result;
            }
        }
    }

    result.applied = QJsonObject{{"status", "applied"}};
    result.error_code = kOk;
    return result;
}

