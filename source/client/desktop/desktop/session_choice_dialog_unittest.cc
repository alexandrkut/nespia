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

#include "client/desktop/desktop/session_choice_dialog.h"

#include <QDialogButtonBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <gtest/gtest.h>

#include "common/desktop/dialog_button_box.h"

namespace {

//--------------------------------------------------------------------------------------------------
proto::control::SessionList sessionList(quint32 current_session_id = 1)
{
    proto::control::SessionList list;
    list.set_console_session_id(1);
    list.set_current_session_id(current_session_id);

    proto::control::Session* console = list.add_session();
    console->set_session_id(1);
    console->set_user_name("alice");
    console->set_domain_name("DOM");
    console->set_is_active(true);

    proto::control::Session* rdp = list.add_session();
    rdp->set_session_id(2);
    rdp->set_user_name("bob");
    rdp->set_is_locked(true);
    rdp->set_is_active(true);

    proto::control::Session* listener = list.add_session();
    listener->set_session_id(3);

    return list;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// The dialog shows the interactive sessions with the user, the session kind and id, the state and
// the current mark; the current interactive session is preselected. Connect returns the selected
// session id.
TEST(SessionChoiceDialogTest, ShowsInteractiveSessionsAndReturnsTheSelectedOne)
{
    SessionChoiceDialog dialog(sessionList());

    QTreeWidget* tree = dialog.findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);

    QTreeWidgetItem* console = tree->topLevelItem(0);
    ASSERT_NE(console, nullptr);
    EXPECT_EQ(console->text(0), QStringLiteral("DOM\\alice"));
    EXPECT_EQ(console->text(1), QStringLiteral("1 (Console)"));
    EXPECT_EQ(console->text(2), QStringLiteral("Active"));
    EXPECT_EQ(console->text(3), QStringLiteral("Current"));

    QTreeWidgetItem* rdp = tree->topLevelItem(1);
    ASSERT_NE(rdp, nullptr);
    EXPECT_EQ(rdp->text(0), QStringLiteral("bob"));
    EXPECT_EQ(rdp->text(1), QStringLiteral("2 (RDP)"));
    EXPECT_EQ(rdp->text(2), QStringLiteral("Locked"));
    EXPECT_EQ(rdp->text(3), QString());

    EXPECT_EQ(dialog.selectedSessionId(), 1u);

    tree->setCurrentItem(rdp);
    EXPECT_EQ(dialog.selectedSessionId(), 2u);

    QPushButton* connect_button = dialog.findChild<QPushButton*>(QStringLiteral("connect_button"));
    ASSERT_NE(connect_button, nullptr);
    EXPECT_TRUE(connect_button->isEnabled());
    connect_button->click();

    EXPECT_EQ(dialog.result(), QDialog::Accepted);
}

//--------------------------------------------------------------------------------------------------
// A cancelled dialog returns Rejected and does not pick a session.
TEST(SessionChoiceDialogTest, CancelRejectsAndTheCurrentSessionIsTheDefault)
{
    SessionChoiceDialog dialog(sessionList(/* current_session_id= */ 2));

    EXPECT_EQ(dialog.selectedSessionId(), 2u);

    DialogButtonBox* button_box = dialog.findChild<DialogButtonBox*>();
    ASSERT_NE(button_box, nullptr);
    QPushButton* cancel_button = button_box->button(QDialogButtonBox::Cancel);
    ASSERT_NE(cancel_button, nullptr);
    cancel_button->click();

    EXPECT_EQ(dialog.result(), QDialog::Rejected);
}
