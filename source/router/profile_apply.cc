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
    const ProfileStorage::Profile& profile)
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
        // carries is written and the rest of the host is left as it is.
        params.insert("config_json", QString::fromStdString(profile.payload));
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
                    if (seen.contains(queued.profile_id))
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
            for (const ProfileStorage::Profile& source : sources)
            {
                ProfileStorage::ApplyState participant;
                participant.host_id = host_id;
                participant.profile_id = source.id;
                participant.version = source.version;
                participant.state = ProfileStorage::kStatePending;
                participants.append(participant);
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

        const std::optional<Command> command = commandFor(profile);
        if (!command.has_value())
        {
            LOG(ERROR) << "Profile" << state.profile_id << "cannot be applied, dropping its row";
            storage_.dequeue(host_id, state.profile_id);
            continue;
        }

        LOG(INFO) << "Sending profile" << state.profile_id << "v" << state.version << "to host"
                  << host_id << "as" << command->command_name;

        // The run is picked up from the answer: nothing of it is held across the send, so a
        // transport that answers straight away cannot leave a reference behind.
        send_(host_id, *command, [this, host_id, state](const std::string& error_code,
                                                        const std::string& detail)
        {
            onAnswer(host_id, QList<ProfileStorage::ApplyState>{ state }, error_code, detail);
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
        // union - is marked with the version it was sent at, each checked against its own row.
        for (const ProfileStorage::ApplyState& state : states)
        {
            const std::string_view marked = storage_.markApplied(
                host_id, state.profile_id, state.version, detail);

            if (marked == proto::router::kErrorOk)
            {
                LOG(INFO) << "Profile" << state.profile_id << "v" << state.version
                          << "applied on host" << host_id;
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
        const ProfileStorage::ApplyState& state = states.constFirst();
        LOG(INFO) << "Profile" << state.profile_id << "of host" << host_id
                  << "stays pending (" << error_code << ")";
        finish(host_id);
        return;
    }
    else
    {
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
                storage_.markError(host_id, state.profile_id, state.version, answer);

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
