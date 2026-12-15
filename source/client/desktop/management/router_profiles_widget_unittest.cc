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

#include "client/desktop/management/router_profiles_widget.h"

#include <QCoreApplication>
#include <QHeaderView>
#include <QSplitter>
#include <QTreeWidget>

#include <gtest/gtest.h>

#include "client/desktop/management/router_profile_edit_dialog.h"

//--------------------------------------------------------------------------------------------------
// The assignments tree has its two profile columns by kind, the name column takes the slack,
// and the section opens narrower than it used to - the left panel of the splitter is the
// smaller share.
TEST(RouterProfilesWidgetTest, AssignmentsTreeHasTwoProfileColumns)
{
    RouterProfilesWidget widget;

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->columnCount(), 3);
    EXPECT_EQ(tree->headerItem()->text(1), "User Profiles");
    EXPECT_EQ(tree->headerItem()->text(2), "Host Settings Profiles");

    QHeaderView* header = tree->header();
    EXPECT_EQ(header->sectionResizeMode(0), QHeaderView::Stretch);
    EXPECT_EQ(header->sectionResizeMode(1), QHeaderView::ResizeToContents);
    EXPECT_EQ(header->sectionResizeMode(2), QHeaderView::ResizeToContents);

    QSplitter* splitter = widget.findChild<QSplitter*>(QStringLiteral("splitter"));
    ASSERT_NE(splitter, nullptr);

    // At a realistic width the right side (assignments and applications) gets the larger
    // share - the section opens narrower on the profiles list than it used to.
    widget.resize(1000, 600);
    widget.show();
    QCoreApplication::processEvents();
    ASSERT_GE(splitter->sizes().size(), 2);
    EXPECT_LT(splitter->sizes().at(0), splitter->sizes().at(1));
    EXPECT_EQ(widget.minimumWidth(), 640);
}

//--------------------------------------------------------------------------------------------------
// The profile edit dialog is window-modal: the section that owns it is blocked while it is up,
// detached session windows are not.
TEST(RouterProfilesWidgetTest, ProfileEditDialogIsWindowModal)
{
    RouterProfileEditDialog dialog(true, "credentials", QString(), QJsonArray(), nullptr);
    EXPECT_EQ(dialog.windowModality(), Qt::WindowModal);
}
