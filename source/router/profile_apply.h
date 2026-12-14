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

#ifndef ROUTER_PROFILE_APPLY_H
#define ROUTER_PROFILE_APPLY_H

#include <functional>
#include <map>
#include <optional>
#include <string>

#include <QList>

#include "base/peer/host_id.h"
#include "router/storage/profile_storage.h"

// What the host is sent for one profile, and the run that sends the queued profiles of one host
// one after the other.
//
// The transport is handed in as a function, so the run - the order of the sends, what each answer
// does to the queue - is testable without a host on the other end. The router wires it to
// HostWorker::setHostConfig.
class ProfileApply
{
public:
    struct Command
    {
        std::string command_name; // "apply_full_config" | "replace_users"
        std::string params;       // JSON for the host
    };

    // Sends |command| to |host_id| and calls |answer| with what the host said: its error code and
    // the JSON of the answer.
    using SendFn = std::function<void(
        const std::string& host_id, const Command& command,
        const std::function<void(const std::string& error_code, const std::string& detail)>&
            answer)>;

    ProfileApply(ProfileStorage& storage, SendFn send);
    ~ProfileApply() = default;

    // The command that applies a profile, or nothing when its kind is not one this build knows
    // how to apply. The author of the profile goes into the params as "initiator", so the log of
    // the host names the administrator the change is attributed to and not the router.
    static std::optional<Command> commandFor(const ProfileStorage::Profile& profile);

    // Sends the queued profiles of |host_id| one after another, in the order of the queue. Does
    // nothing when a run for the host is already going: the transport of the router takes one
    // command per host at a time.
    void run(const std::string& host_id);

    // Whether a run for |host_id| is in flight.
    bool isRunning(const std::string& host_id) const;

private:
    struct Run
    {
        QList<ProfileStorage::ApplyState> queue;
        int index = 0;
    };

    // What the host answered for one row of the queue: records it and carries the run on.
    void onAnswer(const std::string& host_id, const ProfileStorage::ApplyState& state,
                  const std::string& error_code, const std::string& detail);

    void sendNext(const std::string& host_id);
    void finish(const std::string& host_id);

    ProfileStorage& storage_;
    SendFn send_;
    std::map<std::string, Run> runs_;

    Q_DISABLE_COPY_MOVE(ProfileApply)
};

#endif // ROUTER_PROFILE_APPLY_H
