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

#include "common/desktop/session_selection.h"

namespace session_selection {

//--------------------------------------------------------------------------------------------------
bool isInteractive(const proto::control::Session& session)
{
    // A listener or the console logon screen has no user. A locked or disconnected session of a
    // signed-in user still has one and is a session the operator can choose.
    return !QString::fromStdString(session.user_name()).trimmed().isEmpty();
}

//--------------------------------------------------------------------------------------------------
QList<proto::control::Session> interactiveSessions(const proto::control::SessionList& list)
{
    QList<proto::control::Session> result;

    for (int i = 0; i < list.session_size(); ++i)
    {
        const proto::control::Session& session = list.session(i);
        if (isInteractive(session))
            result.append(session);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
bool needsChoice(const proto::control::SessionList& list)
{
    return interactiveSessions(list).size() > 1;
}

//--------------------------------------------------------------------------------------------------
const proto::control::Session* findInteractive(const proto::control::SessionList& list,
                                               quint32 session_id)
{
    for (int i = 0; i < list.session_size(); ++i)
    {
        const proto::control::Session& session = list.session(i);
        if (session.session_id() == session_id && isInteractive(session))
            return &session;
    }

    return nullptr;
}

//--------------------------------------------------------------------------------------------------
bool isValidSelection(const proto::control::SessionList& list, quint32 session_id)
{
    return session_id != 0 && findInteractive(list, session_id) != nullptr;
}

//--------------------------------------------------------------------------------------------------
bool isKnownSession(const proto::control::SessionList& list, quint32 session_id)
{
    if (session_id == 0)
        return false;

    for (int i = 0; i < list.session_size(); ++i)
    {
        if (list.session(i).session_id() == session_id)
            return true;
    }

    return false;
}

//--------------------------------------------------------------------------------------------------
quint32 defaultSessionId(const proto::control::SessionList& list)
{
    if (isValidSelection(list, list.current_session_id()))
        return list.current_session_id();

    if (isValidSelection(list, list.console_session_id()))
        return list.console_session_id();

    const QList<proto::control::Session> sessions = interactiveSessions(list);
    for (const proto::control::Session& session : sessions)
    {
        if (session.is_active())
            return session.session_id();
    }

    return sessions.isEmpty() ? 0 : sessions.constFirst().session_id();
}

//--------------------------------------------------------------------------------------------------
QString userName(const proto::control::Session& session)
{
    const QString user_name = QString::fromStdString(session.user_name());
    const QString domain_name = QString::fromStdString(session.domain_name());

    if (domain_name.isEmpty())
        return user_name;

    return domain_name + '\\' + user_name;
}

//--------------------------------------------------------------------------------------------------
StartDecision decideStart(bool is_windows, bool portable, const proto::control::SessionList& list,
                          quint32 selected_session_id, bool agent_attached,
                          quint32 agent_session_id)
{
    if (selected_session_id == 0)
        return StartDecision::START_DEFAULT;

    if (!is_windows || portable)
        return StartDecision::RESULT_NOT_SUPPORTED;

    if (!isValidSelection(list, selected_session_id))
        return StartDecision::RESULT_NOT_FOUND;

    if (agent_attached && agent_session_id == selected_session_id)
        return StartDecision::START_SELECTED;

    return StartDecision::SWITCH_SELECTED;
}

} // namespace session_selection
