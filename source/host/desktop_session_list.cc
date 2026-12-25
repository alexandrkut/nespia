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

#include "host/desktop_session_list.h"

namespace desktop_session_list {

//--------------------------------------------------------------------------------------------------
proto::control::SessionList toProto(const QList<SysInfo::Session>& sessions,
                                    SessionId console_session_id,
                                    SessionId current_session_id)
{
    proto::control::SessionList session_list;
    session_list.set_current_session_id(current_session_id);
    session_list.set_console_session_id(console_session_id);

    for (const SysInfo::Session& session_info : sessions)
    {
        proto::control::Session* session = session_list.add_session();
        session->set_session_id(session_info.id);
        session->set_user_name(session_info.user_name.toStdString());
        session->set_domain_name(session_info.domain_name.toStdString());
        session->set_is_locked(session_info.locked);
        session->set_is_active(session_info.connect_state == SysInfo::Session::ConnectState::ACTIVE);
    }

    return session_list;
}

} // namespace desktop_session_list
