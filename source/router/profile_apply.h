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

    // The credentials profiles that apply to a host, in the order their users are assembled into
    // the union (explicit assignments first, then the folders in the order of the memberships).
    // The application run asks for them when the first queued credentials row comes up: the
    // users of the host are the union of all of them, applied with one replace_users, and every
    // row that took part is marked with its own version. Nullopt keeps the queue-only behaviour
    // (the queued credentials profiles in the order of the queue), which is what the tests that
    // know one profile use.
    using CredentialsSourcesFn =
        std::function<QList<ProfileStorage::Profile>(const std::string& host_id)>;

    ProfileApply(ProfileStorage& storage, SendFn send,
                 CredentialsSourcesFn credentials_sources = nullptr);
    ~ProfileApply() = default;

    // The command that applies a profile, or nothing when its kind is not one this build knows
    // how to apply. The author of the profile goes into the params as "initiator", so the log of
    // the host names the administrator the change is attributed to and not the router.
    // |config_json| replaces the stored payload of a host_config as the "config_json" value: the
    // effective config that also resets the settings the profile no longer carries. The other
    // kinds ignore it.
    static std::optional<Command> commandFor(const ProfileStorage::Profile& profile,
                                             const std::optional<std::string>& config_json =
                                                 std::nullopt);

    // The one replace_users command for the union of the users of |credentials_profiles|, in the
    // order given. A user name met twice - profiles made before the uniqueness rule - keeps the
    // first occurrence and is logged as a warning; a payload that is not a list of users refuses
    // the whole command, because sending half a union would drop the rest of the users.
    static std::optional<Command> commandForUnion(
        const QList<ProfileStorage::Profile>& credentials_profiles);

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
        bool credentials_sent = false;
    };

    // What the host answered for one command of the run: records it on every row the command
    // applied (one for a host_config, every source of a credentials union) and carries the run on.
    void onAnswer(const std::string& host_id, const QList<ProfileStorage::ApplyState>& states,
                  const std::string& error_code, const std::string& detail);

    void sendNext(const std::string& host_id);
    void finish(const std::string& host_id);

    ProfileStorage& storage_;
    SendFn send_;
    CredentialsSourcesFn credentials_sources_;
    std::map<std::string, Run> runs_;

    Q_DISABLE_COPY_MOVE(ProfileApply)
};

#endif // ROUTER_PROFILE_APPLY_H
