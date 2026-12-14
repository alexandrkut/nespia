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

#ifndef ROUTER_PROFILE_COMMANDS_H
#define ROUTER_PROFILE_COMMANDS_H

#include <string>

class ProfileStorage;

// The six admin commands that manage the profiles: reading their JSON params, validating what the
// caller sent and the version bookkeeping around the storage. The session layer puts the author
// of the command into the params before they arrive here (ClientAdmin::paramsWithInitiator), and
// the author is what the storage records - a client cannot sign a change as somebody else.
//
// The shape of this is the one HostConfigApplier has: one entry point taking the command name and
// the params, an error code from the shared list of the router and a JSON answer.
class ProfileCommands
{
public:
    struct Result
    {
        std::string error_code; // proto::router::kError*
        std::string result;     // JSON for the reply, empty when there is nothing to say
    };

    static Result apply(ProfileStorage& storage, const std::string& command_name,
                        const std::string& params);

private:
    ProfileCommands() = delete;
};

#endif // ROUTER_PROFILE_COMMANDS_H
