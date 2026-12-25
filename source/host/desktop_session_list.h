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

#ifndef HOST_DESKTOP_SESSION_LIST_H
#define HOST_DESKTOP_SESSION_LIST_H

#include <QList>

#include "base/session_id.h"
#include "base/sys_info.h"
#include "proto/desktop_control.h"

// Builds the desktop control session list out of the Windows sessions of the host.
namespace desktop_session_list {

proto::control::SessionList toProto(const QList<SysInfo::Session>& sessions,
                                    SessionId console_session_id,
                                    SessionId current_session_id);

} // namespace desktop_session_list

#endif // HOST_DESKTOP_SESSION_LIST_H
