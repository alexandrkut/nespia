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

} // namespace

//--------------------------------------------------------------------------------------------------
ProfileApply::ProfileApply(ProfileStorage& storage, SendFn send)
    : storage_(storage),
      send_(std::move(send))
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
        const QJsonDocument payload =
            QJsonDocument::fromJson(QByteArray::fromStdString(profile.payload));

        if (!payload.isArray())
        {
            LOG(ERROR) << "The payload of profile" << profile.id << "is not a list of users";
            return std::nullopt;
        }

        // The profile is the whole list of users the host should have, so the host replaces its
        // list with it - the table of the host is the only list there is.
        params.insert("users", payload.array());
        params.insert("dry_run", false);

        command.command_name = proto::router::kCommandHostReplaceUsers;
        command.params = toJson(params);
        return command;
    }

    LOG(ERROR) << "Unknown profile kind:" << profile.kind;
    return std::nullopt;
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
            // Nothing of the queue is left.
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
            onAnswer(host_id, state, error_code, detail);
        });

        return;
    }
}

//--------------------------------------------------------------------------------------------------
void ProfileApply::onAnswer(const std::string& host_id, const ProfileStorage::ApplyState& state,
                            const std::string& error_code, const std::string& detail)
{
    if (error_code == proto::router::kErrorOk)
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
            // A newer version was queued while this one was on its way. The answer says nothing
            // about the version the queue is waiting for now.
            LOG(WARNING) << "The answer of host" << host_id << "for profile" << state.profile_id
                         << "v" << state.version << "was dropped (" << marked << ")";
        }
    }
    else if (leavesPending(error_code))
    {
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

    sendNext(host_id);
}

//--------------------------------------------------------------------------------------------------
void ProfileApply::finish(const std::string& host_id)
{
    runs_.erase(host_id);
}
