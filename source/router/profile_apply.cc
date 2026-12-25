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

#include "router/profile_apply.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>

#include <utility>

#include "base/logging.h"
#include "proto/router_constants.h"

namespace {

//--------------------------------------------------------------------------------------------------
std::string toJson(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

//--------------------------------------------------------------------------------------------------
// The answers that leave the row pending: another command of some kind is on its way to the host,
// or the host is not there any more. The run stops and the next event - the host reconnecting,
// another change - tries again. There is no timer and no retry loop of its own.
bool leavesPending(const std::string& error_code)
{
    return error_code == proto::router::kErrorConflict ||
           error_code == proto::router::kErrorHostOffline || error_code == "timeout";
}

//--------------------------------------------------------------------------------------------------
// The users of the union of |profiles|, in the order the profiles are given and, inside one
// profile, in the order stored. A name met twice keeps the first occurrence - profiles made
// before the uniqueness rule can carry one - and is logged: the order is the priority, and the
// warning is what tells the administrator the data predates the rule. False when a payload is
// not a list of users: sending half a union would drop the rest of the users of the host.
bool unionUsers(const QList<ProfileStorage::Profile>& profiles, QJsonArray* users)
{
    QSet<QString> seen;

    for (const ProfileStorage::Profile& profile : std::as_const(profiles))
    {
        const QJsonDocument payload =
            QJsonDocument::fromJson(QByteArray::fromStdString(profile.payload));

        if (!payload.isArray())
        {
            LOG(ERROR) << "The payload of profile" << profile.id << "is not a list of users";
            return false;
        }

        for (const QJsonValue& value : payload.array())
        {
            const QString name = value.toObject().value("name").toString();
            const QString key = name.toLower();

            if (seen.contains(key))
            {
                LOG(WARNING) << "Duplicate user name" << name << "in the credentials union of host"
                             << "profiles, keeping the first occurrence (profile" << profile.id
                             << ")";
                continue;
            }

            seen.insert(key);
            users->append(value);
        }
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
// The user names recorded in the detail of an unapply row - the users of the profile at the
// moment it stopped applying, written there by the reconcile (or by the delete of the profile)
// because the profile itself may be gone by the time the host comes back.
QStringList namesFromUnapplyDetail(const std::string& detail)
{
    QStringList names;

    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(detail));
    if (!doc.isArray())
        return names;

    for (const QJsonValue& value : doc.array())
        names.append(value.toString());

    return names;
}

//--------------------------------------------------------------------------------------------------
// The host settings the form of a profile writes and the value each of them has on a host that
// never got it from a profile: the defaults of SystemSettings and Database. When an applied
// option disappears from the profile, this is the value the host is sent for it instead of
// leaving the previously applied value in place.
const QHash<QString, QJsonObject>& hostConfigDefaults()
{
    static const QHash<QString, QJsonObject> defaults = []()
    {
        QHash<QString, QJsonObject> table;

        QJsonObject system;
        system.insert("update_channel", QStringLiteral("stable"));
        system.insert("update_server", QStringLiteral(""));
        system.insert("update_check_frequency", 7);
        system.insert("auto_update_enabled", true);
        system.insert("application_shutdown_disabled", false);
        table.insert("system", system);

        QJsonObject database;
        database.insert("connect_confirmation", false);
        database.insert("no_user_action", 0);
        database.insert("auto_confirmation_interval", 0);
        database.insert("one_time_password", true);
        database.insert("one_time_password_expire", 300000);
        database.insert("one_time_password_length", 8);
        database.insert("one_time_password_characters", 7);
        database.insert("password_hash", QStringLiteral(""));
        database.insert("password_hash_salt", QStringLiteral(""));
        table.insert("database", database);

        return table;
    }();

    return defaults;
}

//--------------------------------------------------------------------------------------------------
// The config to send for |payload| when |applied| are the payloads the host carries from earlier
// applications - of this profile or of the host_config profile that won before it. Every key of
// the default table that stood in an applied payload and is gone from |payload| is added with
// its default; keys of |payload| are never overwritten. With no applied payloads the result is
// the payload itself: a first application resets nothing.
QJsonObject effectiveHostConfig(const QJsonObject& payload, const QList<QJsonObject>& applied)
{
    QJsonObject result = payload;
    const QHash<QString, QJsonObject>& defaults = hostConfigDefaults();

    for (const QJsonObject& previous : applied)
    {
        for (auto section_it = previous.begin(); section_it != previous.end(); ++section_it)
        {
            const auto defaults_it = defaults.constFind(section_it.key());
            if (defaults_it == defaults.constEnd() || !section_it.value().isObject())
                continue;

            const QJsonValue current_value = result.value(section_it.key());
            if (!current_value.isUndefined() && !current_value.isObject())
                continue;

            const QJsonObject previous_section = section_it.value().toObject();
            QJsonObject result_section = current_value.toObject();
            bool changed = false;

            for (auto key_it = previous_section.begin(); key_it != previous_section.end(); ++key_it)
            {
                const QString key = key_it.key();
                if (result_section.contains(key) || !defaults_it.value().contains(key))
                    continue;

                result_section.insert(key, defaults_it.value().value(key));
                changed = true;
            }

            if (changed)
                result.insert(section_it.key(), result_section);
        }
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
// The config that resets to the default every key of the table that the applied payload |applied|
// carries. Keys outside the table are not touched, and a section with nothing to reset is left
// out. An empty result means there is nothing to reset.
QJsonObject resetConfigFor(const QJsonObject& applied)
{
    QJsonObject reset;
    const QHash<QString, QJsonObject>& defaults = hostConfigDefaults();

    for (auto section_it = applied.begin(); section_it != applied.end(); ++section_it)
    {
        const auto defaults_it = defaults.constFind(section_it.key());
        if (defaults_it == defaults.constEnd() || !section_it.value().isObject())
            continue;

        const QJsonObject applied_section = section_it.value().toObject();
        QJsonObject reset_section;

        for (auto key_it = applied_section.begin(); key_it != applied_section.end(); ++key_it)
        {
            if (defaults_it.value().contains(key_it.key()))
                reset_section.insert(key_it.key(), defaults_it.value().value(key_it.key()));
        }

        if (!reset_section.isEmpty())
            reset.insert(section_it.key(), reset_section);
    }

    return reset;
}

//--------------------------------------------------------------------------------------------------
// Parses an applied payload snapshot as a JSON object. Empty, invalid and non-object snapshots
// are skipped with a warning: they carry nothing a reset could be built from.
std::optional<QJsonObject> parseAppliedPayload(const std::string& payload,
                                               const std::string& profile_id)
{
    if (payload.empty())
        return std::nullopt;

    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(payload));
    if (!document.isObject())
    {
        LOG(WARNING) << "The applied payload of profile" << profile_id
                     << "is not a JSON object, it is skipped";
        return std::nullopt;
    }

    return document.object();
}

//--------------------------------------------------------------------------------------------------
// The users of the host that stay after |remove_names| are taken off it: the current list as
// the host reported it, minus the names, each record cut to the six fields replace_users
// takes. False when the answer is not a list - the remainder cannot be known then, and sending
// an empty list instead would take every user off the host.
bool remainderUsers(const std::string& result_json, const QStringList& remove_names,
                    QJsonArray* users)
{
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(result_json));
    if (!doc.isArray())
        return false;

    QSet<QString> remove;
    for (const QString& name : remove_names)
        remove.insert(name.toLower());

    for (const QJsonValue& value : doc.array())
    {
        const QJsonObject user = value.toObject();
        if (remove.contains(user.value("name").toString().toLower()))
            continue;

        QJsonObject entry;
        entry.insert("name", user.value("name"));
        entry.insert("group", user.value("group"));
        entry.insert("salt", user.value("salt"));
        entry.insert("verifier", user.value("verifier"));
        entry.insert("sessions", user.value("sessions"));
        entry.insert("flags", user.value("flags"));
        users->append(entry);
    }

    return true;
}

} // namespace

//--------------------------------------------------------------------------------------------------
ProfileApply::ProfileApply(ProfileStorage& storage, SendFn send,
                           CredentialsSourcesFn credentials_sources)
    : storage_(storage),
      send_(std::move(send)),
      credentials_sources_(std::move(credentials_sources))
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
// static
std::optional<ProfileApply::Command> ProfileApply::commandFor(
    const ProfileStorage::Profile& profile, const std::optional<std::string>& config_json)
{
    Command command;

    // The author of the profile goes along as the initiator of the command, so the log of the
    // host names the administrator the change is attributed to instead of the router.
    QJsonObject params;
    if (!profile.updated_by.empty())
        params.insert("initiator", QString::fromStdString(profile.updated_by));

    if (profile.kind == ProfileStorage::kKindHostConfig)
    {
        // The config travels as it is stored: apply_full_config takes it in the "config_json"
        // envelope, as a string or as an object. Nothing is kept back, so everything the profile
        // carries is written and the rest of the host is left as it is. A caller that brings an
        // effective config (the profile plus the resets of the options it no longer carries)
        // hands it in through |config_json|.
        params.insert("config_json",
                      QString::fromStdString(config_json ? *config_json : profile.payload));
        params.insert("keep_local", QJsonArray());
        params.insert("dry_run", false);

        command.command_name = proto::router::kCommandHostApplyFullConfig;
        command.params = toJson(params);
        return command;
    }

    if (profile.kind == ProfileStorage::kKindCredentials)
    {
        // The profile is the whole list of users the host should have, so the host replaces its
        // list with it - the table of the host is the only list there is. Through the union
        // builder, so a single profile and the union of several assemble their users the same
        // way (and refuse a payload that is not a list the same way).
        return commandForUnion(QList<ProfileStorage::Profile>{ profile });
    }

    LOG(ERROR) << "Unknown profile kind:" << profile.kind;
    return std::nullopt;
}

//--------------------------------------------------------------------------------------------------
// static
std::optional<ProfileApply::Command> ProfileApply::commandForUnion(
    const QList<ProfileStorage::Profile>& credentials_profiles)
{
    if (credentials_profiles.isEmpty())
        return std::nullopt;

    QJsonArray users;
    if (!unionUsers(credentials_profiles, &users))
        return std::nullopt;

    Command command;

    // The author of the first source - the explicit assignment when there is one, else the
    // nearest folder's profile - is the initiator the host logs: one replace_users carries one
    // initiator, and the first source is the one the resolution would have picked alone.
    QJsonObject params;
    const ProfileStorage::Profile& first = credentials_profiles.constFirst();
    if (!first.updated_by.empty())
        params.insert("initiator", QString::fromStdString(first.updated_by));

    params.insert("users", users);
    params.insert("dry_run", false);

    command.command_name = proto::router::kCommandHostReplaceUsers;
    command.params = toJson(params);
    return command;
}

//--------------------------------------------------------------------------------------------------
void ProfileApply::run(const std::string& host_id)
{
    if (host_id.empty() || runs_.count(host_id) != 0)
        return;

    QList<ProfileStorage::ApplyState> queue;
    if (storage_.pendingForHost(host_id, &queue) != proto::router::kErrorOk || queue.isEmpty())
        return;

    Run run;
    run.queue = std::move(queue);
    run.index = 0;
    runs_[host_id] = std::move(run);

    sendNext(host_id);
}

//--------------------------------------------------------------------------------------------------
bool ProfileApply::isRunning(const std::string& host_id) const
{
    return runs_.count(host_id) != 0;
}

//--------------------------------------------------------------------------------------------------
void ProfileApply::sendNext(const std::string& host_id)
{
    for (;;)
    {
        const auto it = runs_.find(host_id);
        if (it == runs_.end())
            return;

        if (it->second.index >= it->second.queue.size())
        {
            // The snapshot this run started from is spent. Rows queued while it was going - a
            // profile assigned or changed under the run - are still owed, and nothing else
            // would send them until the next event: pick them up now instead of ending here.
            // A row this run has answered is applied or in error and no longer pending, so the
            // fresh queue is exactly what is left to do.
            QList<ProfileStorage::ApplyState> fresh;
            if (storage_.pendingForHost(host_id, &fresh) == proto::router::kErrorOk &&
                !fresh.isEmpty())
            {
                it->second.queue = std::move(fresh);
                it->second.index = 0;
                it->second.credentials_sent = false;
                continue;
            }

            runs_.erase(it);
            return;
        }

        const ProfileStorage::ApplyState state = it->second.queue.at(it->second.index);
        ++it->second.index;

        if (state.state == ProfileStorage::kStateUnapply)
        {
            // What an unapplication takes off depends on the kind. A host_config profile leaves
            // settings on the host, so its row resets the options of the applied snapshot to
            // their defaults; a credentials profile is the users-removal path below. The profile
            // may already be deleted - the snapshot then tells the kinds apart: a JSON object is
            // a host config, a list of users or an empty snapshot is credentials.
            ProfileStorage::Profile unapplied_profile;
            bool resets_settings = false;

            if (storage_.find(state.profile_id, &unapplied_profile) == proto::router::kErrorOk)
            {
                resets_settings = unapplied_profile.kind == ProfileStorage::kKindHostConfig;
            }
            else
            {
                const QJsonDocument applied_doc =
                    QJsonDocument::fromJson(QByteArray::fromStdString(state.applied_payload));
                resets_settings = !state.applied_payload.empty() && applied_doc.isObject();
            }

            if (resets_settings)
            {
                QJsonObject reset;
                if (!state.applied_payload.empty())
                {
                    const QJsonDocument applied_doc =
                        QJsonDocument::fromJson(QByteArray::fromStdString(state.applied_payload));
                    if (applied_doc.isObject())
                        reset = resetConfigFor(applied_doc.object());
                }

                if (reset.isEmpty())
                {
                    // Nothing of the applied snapshot is resettable - there is nothing to send.
                    const std::string_view completed =
                        storage_.completeUnapply(host_id, state.profile_id, state.version);
                    if (completed != proto::router::kErrorOk)
                    {
                        LOG(WARNING) << "Unable to record the unapplication of profile"
                                     << state.profile_id << "on host" << host_id << ":"
                                     << completed;
                    }
                    sendNext(host_id);
                    return;
                }

                // Re-read the row before the reset goes out: it may have been re-purposed since
                // the unapplication was queued (the profile assigned again, a newer version
                // replaced the row). Sending the reset then would overwrite what the host owes;
                // the run skips the row and lets the newer work speak for it.
                {
                    QList<ProfileStorage::ApplyState> rows;
                    const std::string_view read = storage_.statesForHost(host_id, &rows);
                    bool still_owed = false;

                    if (read == proto::router::kErrorOk)
                    {
                        for (const ProfileStorage::ApplyState& row : std::as_const(rows))
                        {
                            if (row.profile_id == state.profile_id &&
                                row.state == ProfileStorage::kStateUnapply &&
                                row.version == state.version)
                            {
                                still_owed = true;
                                break;
                            }
                        }
                    }
                    else
                    {
                        LOG(WARNING) << "Unable to re-read the row of profile"
                                     << state.profile_id << "on host" << host_id << ":"
                                     << read;
                    }

                    if (!still_owed)
                    {
                        LOG(INFO) << "The unapplication of profile" << state.profile_id
                                  << "on host" << host_id << "was re-purposed: the reset"
                                  << "is not sent";
                        sendNext(host_id);
                        return;
                    }
                }

                QString initiator;
                if (storage_.find(state.profile_id, &unapplied_profile) ==
                    proto::router::kErrorOk)
                {
                    initiator = QString::fromStdString(unapplied_profile.updated_by);
                }

                LOG(INFO) << "Unapplying the settings of profile" << state.profile_id
                          << "on host" << host_id;

                QJsonObject params;
                if (!initiator.isEmpty())
                    params.insert("initiator", initiator);
                params.insert("config_json", QString::fromStdString(toJson(reset)));
                params.insert("keep_local", QJsonArray());
                params.insert("dry_run", false);

                Command command;
                command.command_name = proto::router::kCommandHostApplyFullConfig;
                command.params = toJson(params);

                send_(host_id, command,
                      [this, host_id, state](const std::string& error_code,
                                             const std::string& detail)
                {
                    if (error_code == proto::router::kErrorOk)
                    {
                        const std::string_view completed =
                            storage_.completeUnapply(host_id, state.profile_id, state.version);
                        if (completed == proto::router::kErrorOk)
                        {
                            LOG(INFO) << "Profile" << state.profile_id << "settings reset"
                                      << "on host" << host_id;
                        }
                        else
                        {
                            LOG(WARNING) << "Unable to record the unapplication of profile"
                                         << state.profile_id << "on host" << host_id << ":"
                                         << completed;
                        }
                    }
                    else if (leavesPending(error_code))
                    {
                        LOG(INFO) << "Profile" << state.profile_id << "unapplication on host"
                                  << host_id << "stays pending (" << error_code << ")";
                        finish(host_id);
                        return;
                    }
                    else
                    {
                        std::string answer = error_code;
                        if (!detail.empty())
                            answer += ": " + detail.substr(0, 256);

                        storage_.markError(host_id, state.profile_id, state.version, answer,
                                           ProfileStorage::kStateUnapply);
                        LOG(WARNING) << "Profile" << state.profile_id << "settings reset on host"
                                     << host_id << " failed: " << answer;
                    }

                    sendNext(host_id);
                });

                return;
            }

            // The profile stopped applying to this host: its users are owed removal. What
            // stays is known only by the host itself, so the run first reads its current users
            // and then replaces them with the remainder - current minus the names recorded in
            // the row (the profile may already be deleted by then).
            const QStringList remove_names = namesFromUnapplyDetail(state.detail);

            QString initiator;
            {
                ProfileStorage::Profile removed_profile;
                if (storage_.find(state.profile_id, &removed_profile) == proto::router::kErrorOk)
                    initiator = QString::fromStdString(removed_profile.updated_by);
            }

            LOG(INFO) << "Unapplying profile" << state.profile_id << "on host" << host_id;

            Command fetch;
            fetch.command_name = proto::router::kCommandHostGetUsers;
            fetch.params = "{}";

            send_(host_id, fetch,
                  [this, host_id, state, remove_names, initiator](
                      const std::string& error_code, const std::string& detail)
            {
                if (leavesPending(error_code))
                {
                    LOG(INFO) << "Profile" << state.profile_id << "unapplication on host"
                              << host_id << "stays pending (" << error_code << ")";
                    finish(host_id);
                    return;
                }

                QJsonArray remainder;
                if (error_code != proto::router::kErrorOk ||
                    !remainderUsers(detail, remove_names, &remainder))
                {
                    std::string answer = error_code.empty()
                                             ? std::string("invalid_data")
                                             : error_code;
                    if (error_code == proto::router::kErrorOk)
                        answer = "the host did not report its user list";
                    else if (!detail.empty())
                        answer += ": " + detail.substr(0, 256);

                    // The row owes the removal it was sent from; only an answer to that
                    // unapplication may turn it into an error.
                    storage_.markError(host_id, state.profile_id, state.version, answer,
                                       ProfileStorage::kStateUnapply);
                    LOG(WARNING) << "Profile" << state.profile_id << "unapplication on host"
                                 << host_id << "failed: " << answer;
                    sendNext(host_id);
                    return;
                }

                // The row is re-read before the removal goes out: the remainder was computed
                // from a decision taken when the unapplication was queued, and the row may
                // have been re-purposed since - the profile assigned again, or a newer version
                // of it replaced the row. Sending the removal then would take users off a
                // host that owes them an apply; the run skips the row and lets the newer work
                // speak for it.
                {
                    QList<ProfileStorage::ApplyState> rows;
                    const std::string_view read = storage_.statesForHost(host_id, &rows);
                    bool still_owed = false;

                    if (read == proto::router::kErrorOk)
                    {
                        for (const ProfileStorage::ApplyState& row : std::as_const(rows))
                        {
                            if (row.profile_id == state.profile_id &&
                                row.state == ProfileStorage::kStateUnapply &&
                                row.version == state.version)
                            {
                                still_owed = true;
                                break;
                            }
                        }
                    }
                    else
                    {
                        LOG(WARNING) << "Unable to re-read the row of profile"
                                     << state.profile_id << "on host" << host_id << ":"
                                     << read;
                    }

                    if (!still_owed)
                    {
                        LOG(INFO) << "The unapplication of profile" << state.profile_id
                                  << "on host" << host_id << "was re-purposed while its user"
                                  << "list was read: the removal is not sent";
                        sendNext(host_id);
                        return;
                    }
                }

                QJsonObject params;
                if (!initiator.isEmpty())
                    params.insert("initiator", initiator);
                params.insert("users", remainder);
                params.insert("dry_run", false);

                Command replace;
                replace.command_name = proto::router::kCommandHostReplaceUsers;
                replace.params = toJson(params);

                send_(host_id, replace,
                      [this, host_id, state](const std::string& replace_error,
                                             const std::string& replace_detail)
                {
                    if (replace_error == proto::router::kErrorOk)
                    {
                        // The users are off the host and the profile is gone from it: the row
                        // has done its work and goes, instead of being marked applied - but
                        // only while it is still the unapplication this answer was sent from.
                        // A row somebody has re-purposed since (the profile assigned again
                        // while this removal was on its way) belongs to that newer work and
                        // stays, or the re-assignment would be lost with it.
                        const std::string_view completed =
                            storage_.completeUnapply(host_id, state.profile_id, state.version);
                        if (completed == proto::router::kErrorOk)
                        {
                            LOG(INFO) << "Profile" << state.profile_id << "unapplied on host"
                                      << host_id;
                        }
                        else
                        {
                            // The row stayed or the write failed - either way the removal is
                            // done on the host and the row belongs to whatever owns it now;
                            // a failure here is worth a line, not a retry.
                            LOG(WARNING) << "Unable to record the unapplication of profile"
                                         << state.profile_id << "on host" << host_id << ":"
                                         << completed;
                        }
                    }
                    else if (leavesPending(replace_error))
                    {
                        LOG(INFO) << "Profile" << state.profile_id << "unapplication on host"
                                  << host_id << "stays pending (" << replace_error << ")";
                        finish(host_id);
                        return;
                    }
                    else
                    {
                        std::string answer = replace_error;
                        if (!replace_detail.empty())
                            answer += ": " + replace_detail.substr(0, 256);

                        storage_.markError(host_id, state.profile_id, state.version, answer,
                                           ProfileStorage::kStateUnapply);
                        LOG(WARNING) << "Profile" << state.profile_id << "unapplication on host"
                                     << host_id << "failed: " << answer;
                    }

                    sendNext(host_id);
                });
            });

            return;
        }

        ProfileStorage::Profile profile;
        if (storage_.find(state.profile_id, &profile) != proto::router::kErrorOk)
        {
            // The profile was deleted between the queue and the send.
            LOG(INFO) << "Profile" << state.profile_id << "of host" << host_id
                      << "is gone, dropping its row";
            storage_.dequeue(host_id, state.profile_id);
            continue;
        }

        if (profile.kind == ProfileStorage::kKindCredentials)
        {
            // The users of the host are the union of every credentials profile that applies to
            // it, sent with one replace_users - never the users of one queued profile alone,
            // because that would drop the users of the profiles whose rows are already applied.
            // The rest of the credentials rows of this run are the same union.
            if (it->second.credentials_sent)
                continue;

            QList<ProfileStorage::Profile> sources;

            if (credentials_sources_)
            {
                sources = credentials_sources_(host_id);
            }
            else
            {
                // No provider (a test that knows one profile): the queued credentials profiles
                // of this run, in the order of the queue.
                QSet<std::string> seen;
                for (const ProfileStorage::ApplyState& queued : it->second.queue)
                {
                    if (queued.state != ProfileStorage::kStatePending || seen.contains(queued.profile_id))
                        continue;

                    ProfileStorage::Profile queued_profile;
                    if (storage_.find(queued.profile_id, &queued_profile) == proto::router::kErrorOk &&
                        queued_profile.kind == ProfileStorage::kKindCredentials)
                    {
                        seen.insert(queued.profile_id);
                        sources.append(queued_profile);
                    }
                }
            }

            if (sources.isEmpty())
                sources.append(profile);

            const std::optional<Command> command = commandForUnion(sources);
            if (!command.has_value())
            {
                LOG(ERROR) << "Profile" << state.profile_id << "cannot be applied, dropping its row";
                storage_.dequeue(host_id, state.profile_id);
                continue;
            }

            QList<ProfileStorage::ApplyState> participants;

            // Each row is marked from the state it is in right now, which is the state its
            // part of the command goes out from: a row already applied confirms idempotently,
            // a row somebody has re-purposed since the run started (an unapplication queued
            // under the union) is left to the work it owes now.
            QList<ProfileStorage::ApplyState> rows;
            if (storage_.statesForHost(host_id, &rows) != proto::router::kErrorOk)
            {
                LOG(ERROR) << "Unable to read the queue of host" << host_id
                           << ", the union is not sent";
                sendNext(host_id);
                return;
            }

            QHash<std::string, ProfileStorage::ApplyState> row_of;
            for (const ProfileStorage::ApplyState& row : std::as_const(rows))
                row_of.insert(row.profile_id, row);

            for (const ProfileStorage::Profile& source : sources)
            {
                const auto row = row_of.constFind(source.id);
                if (row == row_of.constEnd() ||
                    row->state == ProfileStorage::kStateUnapply)
                {
                    continue;
                }

                ProfileStorage::ApplyState participant;
                participant.host_id = host_id;
                participant.profile_id = source.id;
                participant.version = row->version;
                participant.state = row->state;

                // The payload the union was built from: for a frozen source the snapshot of the
                // version the host carries (the edited profile of the storage would be a newer
                // one the host never got), for a wanted source the profile as it stands. The
                // answer writes it back as the snapshot of the row, so a frozen row re-confirms
                // with the very payload it was applied at and stays at that version.
                participant.applied_payload = source.payload;

                participants.append(participant);
            }

            if (participants.isEmpty())
            {
                // Nothing of the union is owed a mark - every row is gone or re-purposed.
                // The run still goes on with whatever else the queue holds.
                LOG(INFO) << "No queue row of host" << host_id << "is waiting on the credentials"
                          << "union, nothing is marked";
                it->second.credentials_sent = true;
                sendNext(host_id);
                return;
            }

            it->second.credentials_sent = true;

            LOG(INFO) << "Sending credentials union of" << sources.size() << "profile(s) to host"
                      << host_id << "as" << command->command_name;

            send_(host_id, *command, [this, host_id, participants](
                                         const std::string& error_code,
                                         const std::string& detail)
            {
                onAnswer(host_id, participants, error_code, detail);
            });

            return;
        }

        std::optional<Command> command;

        if (profile.kind == ProfileStorage::kKindHostConfig)
        {
            // The row may have been dropped or re-purposed since the queue snapshot was taken:
            // a successful application of another host_config of the host cleans every other
            // config row of the host, pending ones included. A config the queue no longer owes
            // is not sent.
            QList<ProfileStorage::ApplyState> rows;
            const std::string_view read = storage_.statesForHost(host_id, &rows);
            if (read != proto::router::kErrorOk)
            {
                LOG(WARNING) << "Unable to read the rows of host" << host_id
                             << ", profile" << state.profile_id << "is not sent";
                continue;
            }

            bool still_owed = false;
            for (const ProfileStorage::ApplyState& row : std::as_const(rows))
            {
                if (row.profile_id == state.profile_id && row.state == state.state &&
                    row.version == state.version)
                {
                    still_owed = true;
                    break;
                }
            }

            if (!still_owed)
            {
                LOG(INFO) << "The row of profile" << state.profile_id << "on host" << host_id
                          << "was changed or dropped since the queue was read: it is not sent";
                continue;
            }

            // The settings the host got from an earlier applied config and that this one no
            // longer carries go back to their defaults: the payload sent is the profile plus
            // the resets. The previously applied payloads are the snapshot of this very row
            // (the previous version of the profile, kept across the re-queue) and the snapshots
            // of the other host_config rows of the host - whatever their state (applied,
            // pending, error or an unapplication reset to send) - until the successful answer
            // below cleans them up. A row of a deleted profile is taken when its snapshot is a
            // JSON object (a host_config one); an array snapshot is the users list of a
            // credentials row and is skipped silently.
            QList<QJsonObject> applied;

            const std::optional<QJsonObject> own =
                parseAppliedPayload(state.applied_payload, state.profile_id);
            if (own.has_value())
                applied.append(*own);

            for (const ProfileStorage::ApplyState& row : std::as_const(rows))
            {
                if (row.profile_id == state.profile_id)
                    continue;
                if (!row.host_has_profile || row.applied_payload.empty())
                    continue;

                ProfileStorage::Profile other;
                if (storage_.find(row.profile_id, &other) == proto::router::kErrorOk)
                {
                    if (other.kind != ProfileStorage::kKindHostConfig)
                        continue;
                }
                else
                {
                    const QJsonDocument snapshot_doc = QJsonDocument::fromJson(
                        QByteArray::fromStdString(row.applied_payload));
                    if (!snapshot_doc.isObject())
                        continue;
                }

                const std::optional<QJsonObject> snapshot =
                    parseAppliedPayload(row.applied_payload, row.profile_id);
                if (snapshot.has_value())
                    applied.append(*snapshot);
            }

            if (!applied.isEmpty())
            {
                const QJsonDocument document =
                    QJsonDocument::fromJson(QByteArray::fromStdString(profile.payload));
                if (document.isObject())
                {
                    const QJsonObject effective =
                        effectiveHostConfig(document.object(), applied);
                    command = commandFor(profile, toJson(effective));
                }
                else
                {
                    LOG(WARNING) << "The payload of profile" << profile.id
                                 << "is not a JSON object, the settings removed from it are"
                                 << "not reset";
                }
            }
        }

        if (!command.has_value())
            command = commandFor(profile);

        if (!command.has_value())
        {
            LOG(ERROR) << "Profile" << state.profile_id << "cannot be applied, dropping its row";
            storage_.dequeue(host_id, state.profile_id);
            continue;
        }

        LOG(INFO) << "Sending profile" << state.profile_id << "v" << state.version << "to host"
                  << host_id << "as" << command->command_name;

        // The payload that goes out is what the answer writes back as the snapshot of the row:
        // the profile as the storage carries it now, the version the row was queued at. It is
        // the original payload of the profile - not the effective config with the resets: a
        // reset key is not carried by the profile, and a snapshot with it would make the next
        // application treat it as still carried.
        ProfileStorage::ApplyState participant = state;
        participant.applied_payload = profile.payload;

        // The run is picked up from the answer: nothing of it is held across the send, so a
        // transport that answers straight away cannot leave a reference behind.
        send_(host_id, *command,
              [this, host_id, participant](const std::string& error_code,
                                           const std::string& detail)
        {
            onAnswer(host_id, QList<ProfileStorage::ApplyState>{ participant }, error_code,
                     detail);
        });

        return;
    }
}

//--------------------------------------------------------------------------------------------------
void ProfileApply::onAnswer(const std::string& host_id,
                            const QList<ProfileStorage::ApplyState>& states,
                            const std::string& error_code, const std::string& detail)
{
    if (error_code == proto::router::kErrorOk)
    {
        // Every row the command applied - one for a host_config, every source of a credentials
        // union - is marked with the version it was sent at and the payload that went out, each
        // checked against its own row and the state it was sent from.
        for (const ProfileStorage::ApplyState& state : states)
        {
            const std::string_view marked = storage_.markApplied(
                host_id, state.profile_id, state.version, detail, state.state,
                state.applied_payload);

            if (marked == proto::router::kErrorOk)
            {
                LOG(INFO) << "Profile" << state.profile_id << "v" << state.version
                          << "applied on host" << host_id;

                // The one-config invariant: a host_config that went through takes the applied
                // rows of the other host_config profiles of this host with it - they are configs
                // the host does not carry any more, and left standing they would skip the
                // re-apply of the config that wins again ("applied, same version") and leave the
                // host on the config that lost. The rows of the other kind are none of it: a
                // credentials union carries every applied source at once, so they stay. A row
                // whose profile is gone cannot be answered at all - its delete dropped the row -
                // so the kind is read from the storage and the cleanup skipped when it is not
                // there to read.
                ProfileStorage::Profile applied_profile;
                if (storage_.find(state.profile_id, &applied_profile) ==
                        proto::router::kErrorOk &&
                    applied_profile.kind == ProfileStorage::kKindHostConfig)
                {
                    qint64 dropped = 0;
                    const std::string_view cleaned = storage_.dropOtherApplied(
                        host_id, state.profile_id, applied_profile.kind, &dropped);

                    if (cleaned != proto::router::kErrorOk)
                    {
                        LOG(WARNING) << "Unable to drop the other applied config rows of host"
                                     << host_id << "after applying profile" << state.profile_id
                                     << ":" << cleaned;
                    }
                    else if (dropped > 0)
                    {
                        LOG(INFO) << "Dropped" << dropped << "stale applied config row(s) of"
                                  << "host" << host_id;
                    }

                    // A host_config takes the whole config queue of the host with it: every
                    // other host_config row - pending, error, an unapplication reset that has
                    // not gone out yet - belongs to a config the host no longer carries or is
                    // losing with this very apply. Left standing, a pending one would apply a
                    // stale config over this one and an unapplication would reset settings this
                    // one just set. The row of a deleted profile is recognised by its snapshot:
                    // a JSON object is a host_config one (an array is the users snapshot of a
                    // credentials row, which stays). The rows of the other kinds are none of
                    // this: a credentials union carries every applied source at once.
                    QList<ProfileStorage::ApplyState> remaining;
                    const std::string_view read = storage_.statesForHost(host_id, &remaining);
                    if (read != proto::router::kErrorOk)
                    {
                        LOG(WARNING) << "Unable to read the rows of host" << host_id
                                     << "after applying profile" << state.profile_id << ":"
                                     << read;
                    }
                    else
                    {
                        qint64 removed_rows = 0;

                        for (const ProfileStorage::ApplyState& row : std::as_const(remaining))
                        {
                            if (row.profile_id == state.profile_id)
                                continue;

                            ProfileStorage::Profile other;
                            if (storage_.find(row.profile_id, &other) == proto::router::kErrorOk)
                            {
                                if (other.kind != ProfileStorage::kKindHostConfig)
                                    continue;
                            }
                            else
                            {
                                if (row.applied_payload.empty())
                                    continue;

                                const QJsonDocument snapshot_doc = QJsonDocument::fromJson(
                                    QByteArray::fromStdString(row.applied_payload));
                                if (!snapshot_doc.isObject())
                                    continue;
                            }

                            const std::string_view removed =
                                storage_.dequeue(host_id, row.profile_id);
                            if (removed != proto::router::kErrorOk)
                            {
                                LOG(WARNING) << "Unable to drop the row of profile"
                                             << row.profile_id << "of host" << host_id
                                             << "after applying profile" << state.profile_id
                                             << ":" << removed;
                            }
                            else
                            {
                                ++removed_rows;
                            }
                        }

                        if (removed_rows > 0)
                        {
                            LOG(INFO) << "Dropped" << removed_rows
                                      << "stale config row(s) of host" << host_id;
                        }
                    }
                }
            }
            else
            {
                // A newer version was queued while this one was on its way. The answer says
                // nothing about the version the queue is waiting for now.
                LOG(WARNING) << "The answer of host" << host_id << "for profile"
                             << state.profile_id << "v" << state.version << "was dropped ("
                             << marked << ")";
            }
        }
    }
    else if (leavesPending(error_code))
    {
        if (states.isEmpty())
        {
            // Nothing was owed a mark from this send - there is no row to keep pending.
            finish(host_id);
            return;
        }

        const ProfileStorage::ApplyState& state = states.constFirst();
        LOG(INFO) << "Profile" << state.profile_id << "of host" << host_id
                  << "stays pending (" << error_code << ")";
        finish(host_id);
        return;
    }
    else
    {
        if (states.isEmpty())
        {
            LOG(WARNING) << "The refused command of host" << host_id << "carried no queue row";
            sendNext(host_id);
            return;
        }

        // The answer of a refused command carries the snapshot of the configuration of the host -
        // the whole of it, the users included. What the row has to say is the reason, so the code
        // is always kept and the payload is cut short after it.
        std::string answer = error_code;
        if (!detail.empty())
        {
            answer += ": ";
            answer += detail.substr(0, 256);
            if (detail.size() > 256)
                answer += "...";
        }

        for (const ProfileStorage::ApplyState& state : states)
        {
            const std::string_view marked =
                storage_.markError(host_id, state.profile_id, state.version, answer,
                                   state.state);

            if (marked == proto::router::kErrorOk)
            {
                LOG(WARNING) << "Profile" << state.profile_id << "v" << state.version
                             << "failed on host" << host_id << ":" << answer;
            }
            else
            {
                LOG(WARNING) << "The failed answer of host" << host_id << "for profile"
                             << state.profile_id << "v" << state.version << "was dropped ("
                             << marked << ")";
            }
        }
    }

    sendNext(host_id);
}

//--------------------------------------------------------------------------------------------------
void ProfileApply::finish(const std::string& host_id)
{
    runs_.erase(host_id);
}
