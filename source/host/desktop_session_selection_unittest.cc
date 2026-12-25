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

#include <QString>

#include <gtest/gtest.h>

#include "host/desktop_session_list.h"
#include "proto/desktop_control.h"

namespace {

//--------------------------------------------------------------------------------------------------
SysInfo::Session makeSession(quint32 id, const QString& user_name = QString(),
                             const QString& domain_name = QString(),
                             SysInfo::Session::ConnectState state =
                                 SysInfo::Session::ConnectState::ACTIVE,
                             bool locked = false)
{
    SysInfo::Session session;
    session.id = id;
    session.user_name = user_name;
    session.domain_name = domain_name;
    session.connect_state = state;
    session.locked = locked;
    return session;
}

//--------------------------------------------------------------------------------------------------
proto::control::SessionList twoInteractiveSessions()
{
    QList<SysInfo::Session> sessions;
    sessions.append(makeSession(1, "alice", "DOM"));
    sessions.append(makeSession(2, "bob", QString()));
    sessions.append(makeSession(3, QString(), QString(),
                                SysInfo::Session::ConnectState::LISTEN));

    return desktop_session_list::toProto(sessions, /* console_session_id= */ 1,
                                         /* current_session_id= */ 1);
}

} // namespace

//--------------------------------------------------------------------------------------------------
// The host list carries the session fields the client dialog shows: the user with its domain, the
// id, the active and locked marks, the console and current ids. Listener sessions and the console
// logon screen without a user are not interactive sessions.
TEST(DesktopSessionSelectionTest, SessionListIsBuiltFromHostSessions)
{
    const proto::control::SessionList list = twoInteractiveSessions();

    ASSERT_EQ(list.session_size(), 3);
    EXPECT_EQ(list.console_session_id(), 1u);
    EXPECT_EQ(list.current_session_id(), 1u);

    EXPECT_EQ(list.session(0).session_id(), 1u);
    EXPECT_EQ(list.session(0).user_name(), "alice");
    EXPECT_EQ(list.session(0).domain_name(), "DOM");
    EXPECT_TRUE(list.session(0).is_active());
    EXPECT_FALSE(list.session(0).is_locked());

    EXPECT_EQ(list.session(1).session_id(), 2u);
    EXPECT_EQ(list.session(1).user_name(), "bob");
    EXPECT_EQ(list.session(1).domain_name(), "");
    EXPECT_TRUE(list.session(1).is_active());

    EXPECT_EQ(list.session(2).session_id(), 3u);
    EXPECT_EQ(list.session(2).user_name(), "");
    EXPECT_FALSE(list.session(2).is_active());

    EXPECT_EQ(session_selection::interactiveSessions(list).size(), 2);
    EXPECT_TRUE(session_selection::needsChoice(list));
    EXPECT_TRUE(session_selection::isValidSelection(list, 1));
    EXPECT_TRUE(session_selection::isValidSelection(list, 2));
    EXPECT_FALSE(session_selection::isValidSelection(list, 3));
    EXPECT_FALSE(session_selection::isValidSelection(list, 99));
    EXPECT_FALSE(session_selection::isValidSelection(list, 0));

    // The session switch of a running session still accepts a known session without a user (the
    // console logon screen), but not an unknown id.
    EXPECT_TRUE(session_selection::isKnownSession(list, 3));
    EXPECT_FALSE(session_selection::isKnownSession(list, 99));
    EXPECT_FALSE(session_selection::isKnownSession(list, 0));
}

//--------------------------------------------------------------------------------------------------
// The default choice follows the current, console, first active and first interactive order;
// a single interactive session needs no dialog and the user name is shown as domain\user.
TEST(DesktopSessionSelectionTest, DefaultSessionFollowsCurrentConsoleActiveOrder)
{
    const proto::control::SessionList list = twoInteractiveSessions();

    EXPECT_EQ(session_selection::defaultSessionId(list), 1u);

    proto::control::SessionList current_other = list;
    current_other.set_current_session_id(2);
    EXPECT_EQ(session_selection::defaultSessionId(current_other), 2u);

    proto::control::SessionList current_not_interactive = list;
    current_not_interactive.set_current_session_id(3);
    EXPECT_EQ(session_selection::defaultSessionId(current_not_interactive), 1u);

    proto::control::SessionList console_not_interactive = list;
    console_not_interactive.set_current_session_id(0);
    console_not_interactive.set_console_session_id(3);
    EXPECT_EQ(session_selection::defaultSessionId(console_not_interactive), 1u);

    proto::control::SessionList first_active = console_not_interactive;
    first_active.mutable_session(0)->set_is_active(false);
    first_active.mutable_session(0)->set_is_locked(true);
    EXPECT_EQ(session_selection::defaultSessionId(first_active), 2u);

    proto::control::SessionList no_current_no_console = console_not_interactive;
    no_current_no_console.clear_session();
    proto::control::Session* locked = no_current_no_console.add_session();
    locked->set_session_id(5);
    locked->set_user_name("carol");
    locked->set_is_locked(true);
    locked->set_is_active(false);
    proto::control::Session* active = no_current_no_console.add_session();
    active->set_session_id(6);
    active->set_user_name("dave");
    active->set_is_active(true);
    EXPECT_EQ(session_selection::defaultSessionId(no_current_no_console), 6u);

    proto::control::SessionList one = list;
    one.mutable_session(0)->clear_user_name();
    one.mutable_session(1)->clear_user_name();
    proto::control::Session* only = one.add_session();
    only->set_session_id(7);
    only->set_user_name("erin");
    only->set_is_active(false);
    EXPECT_FALSE(session_selection::needsChoice(one));
    EXPECT_EQ(session_selection::defaultSessionId(one), 7u);

    one.clear_session();
    one.add_session()->set_session_id(3);
    EXPECT_FALSE(session_selection::needsChoice(one));
    EXPECT_EQ(session_selection::defaultSessionId(one), 0u);

    EXPECT_EQ(session_selection::userName(list.session(0)), QStringLiteral("DOM\\alice"));
    EXPECT_EQ(session_selection::userName(list.session(1)), QStringLiteral("bob"));
}

//--------------------------------------------------------------------------------------------------
// What the host does with the selected id: no selection (old client, one session) keeps the old
// path; a valid id already attached starts, a valid id on another session switches first, an
// unknown or vanished id is an error, and non-Windows/portable hosts do not support the choice.
TEST(DesktopSessionSelectionTest, StartDecisionMatchesTheHostState)
{
    const proto::control::SessionList list = twoInteractiveSessions();

    EXPECT_EQ(session_selection::decideStart(true, false, list, 0, false, 0),
              session_selection::StartDecision::START_DEFAULT);
    EXPECT_EQ(session_selection::decideStart(true, false, list, 0, true, 2),
              session_selection::StartDecision::START_DEFAULT);

    EXPECT_EQ(session_selection::decideStart(true, false, list, 1, true, 1),
              session_selection::StartDecision::START_SELECTED);
    EXPECT_EQ(session_selection::decideStart(true, false, list, 1, true, 2),
              session_selection::StartDecision::SWITCH_SELECTED);
    EXPECT_EQ(session_selection::decideStart(true, false, list, 1, false, 0),
              session_selection::StartDecision::SWITCH_SELECTED);

    EXPECT_EQ(session_selection::decideStart(true, false, list, 99, true, 99),
              session_selection::StartDecision::RESULT_NOT_FOUND);
    EXPECT_EQ(session_selection::decideStart(true, false, list, 3, true, 1),
              session_selection::StartDecision::RESULT_NOT_FOUND);

    EXPECT_EQ(session_selection::decideStart(false, false, list, 0, false, 0),
              session_selection::StartDecision::START_DEFAULT);
    EXPECT_EQ(session_selection::decideStart(true, true, list, 0, true, 1),
              session_selection::StartDecision::START_DEFAULT);
    EXPECT_EQ(session_selection::decideStart(false, false, list, 1, true, 1),
              session_selection::StartDecision::RESULT_NOT_SUPPORTED);
    EXPECT_EQ(session_selection::decideStart(true, true, list, 1, true, 1),
              session_selection::StartDecision::RESULT_NOT_SUPPORTED);

    proto::control::SessionList one = list;
    one.mutable_session(1)->clear_user_name();
    EXPECT_EQ(session_selection::decideStart(true, false, one, 0, true, 1),
              session_selection::StartDecision::START_DEFAULT);
}
