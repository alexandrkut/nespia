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

#ifndef HOST_USER_MESSAGE_FILTER_H
#define HOST_USER_MESSAGE_FILTER_H

#include <QtGlobal>

#include "proto/desktop_channel.h"

//--------------------------------------------------------------------------------------------------
// Whether a message that arrived on the user channel from a client must not be forwarded to
// the GUI. That channel carries one thing only - the video recording state (proto::user
// ClientToHost has no other field) - and a client that connected with its notifications
// suppressed gets no tray banner for the recording either, exactly as it gets none for the
// connection itself. Every other channel, and every message of a client that did not suppress,
// forwards as before - a quiet client next to a loud one does not silence the loud one's
// recording banner.
inline bool shouldSuppressUserMessage(bool notify_suppressed, quint8 net_channel_id)
{
    return notify_suppressed && net_channel_id == proto::desktop::CHANNEL_ID_USER;
}

#endif // HOST_USER_MESSAGE_FILTER_H
