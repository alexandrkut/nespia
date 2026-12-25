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

#ifndef COMMON_DESKTOP_SESSION_SELECTION_H
#define COMMON_DESKTOP_SESSION_SELECTION_H

#include <QList>
#include <QString>
#include <QtTypes>

#include "proto/desktop_control.h"

// The rules shared by the host and the client for choosing a Windows interactive session before a
// desktop session starts. A session with a signed-in user is interactive; the console login
// screen and the listener sessions have no user and are not offered.
namespace session_selection {

bool isInteractive(const proto::control::Session& session);
QList<proto::control::Session> interactiveSessions(const proto::control::SessionList& list);

// True when there is more than one interactive session to choose from.
bool needsChoice(const proto::control::SessionList& list);

// The session preselected in the dialog: the current one when it is interactive, else the
// console one when it is interactive, else the first active one, else the first interactive one.
// Zero when the list has no interactive session.
quint32 defaultSessionId(const proto::control::SessionList& list);

// Finds an interactive session of the list by its id; nullptr when it is not there.
const proto::control::Session* findInteractive(const proto::control::SessionList& list,
                                               quint32 session_id);

// Whether |session_id| names an interactive session of the list.
bool isValidSelection(const proto::control::SessionList& list, quint32 session_id);

// Whether |session_id| names any session of the list. The session switch of a running desktop
// session accepts the console logon screen too, the way it always did.
bool isKnownSession(const proto::control::SessionList& list, quint32 session_id);

// "DOMAIN\user", or just "user" for a session without a domain.
QString userName(const proto::control::Session& session);

// What the host does with the session chosen for a new desktop connection.
enum class StartDecision
{
    START_DEFAULT,       // No choice was made (old client, one session, non-Windows): start as before.
    START_SELECTED,      // The chosen session is valid and the agent is already attached to it.
    SWITCH_SELECTED,     // The chosen session is valid: attach the agent to it before the start.
    RESULT_NOT_FOUND,    // The chosen session is not an interactive session of the host any more.
    RESULT_NOT_SUPPORTED // The host is not a Windows host or runs as the portable host.
};

StartDecision decideStart(bool is_windows, bool portable, const proto::control::SessionList& list,
                          quint32 selected_session_id, bool agent_attached,
                          quint32 agent_session_id);

} // namespace session_selection

#endif // COMMON_DESKTOP_SESSION_SELECTION_H
