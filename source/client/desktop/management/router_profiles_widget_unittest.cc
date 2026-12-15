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

class RouterProfilesWidgetTestPeer
{
public:
    static void setState(RouterProfilesWidget& widget, const QJsonArray& profiles,
                         const QJsonArray& assignments, const QList<RouterWorkspace>& workspaces,
                         const QList<RouterHost>& hosts, const QString& selected_profile_id)
    {
        widget.profiles_ = profiles;
        widget.assignments_ = assignments;
        widget.workspaces_ = workspaces;
        widget.hosts_ = hosts;
        widget.selected_profile_id_ = selected_profile_id;
        widget.rebuildAssignments();
    }
};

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
// The workspace node carries a default like a folder does: checkable with the selected profile
// checked when it is the workspace default, the two columns naming the workspace defaults by
// kind - and a host at the root of the workspace names them too, with the tooltip saying so.
TEST(RouterProfilesWidgetTest, WorkspaceNodeCarriesItsDefaults)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "office" } },
        QJsonObject{ { "id", "p2" }, { "kind", "host_config" }, { "name", "servers" } }
    };
    const QJsonArray assignments = {
        QJsonObject{ { "profile_id", "p1" },
                     { "scope", "workspace" },
                     { "scope_id", "7" },
                     { "is_default", true },
                     { "excluded", false } },
        QJsonObject{ { "profile_id", "p2" },
                     { "scope", "workspace" },
                     { "scope_id", "7" },
                     { "is_default", true },
                     { "excluded", false } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterHost root_host;
    root_host.host_id = 101;
    root_host.workspace_id = 7;
    root_host.display_name = "root-box";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace },
                                           { root_host }, "p1");

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 1);

    QTreeWidgetItem* workspace_item = tree->topLevelItem(0);
    EXPECT_EQ(workspace_item->text(0), "field");
    EXPECT_TRUE(workspace_item->flags() & Qt::ItemIsUserCheckable);
    EXPECT_EQ(workspace_item->checkState(0), Qt::Checked);
    EXPECT_EQ(workspace_item->text(1), "office");
    EXPECT_EQ(workspace_item->text(2), "servers");

    ASSERT_EQ(workspace_item->childCount(), 1);
    QTreeWidgetItem* host_item = workspace_item->child(0);
    EXPECT_EQ(host_item->text(0), "root-box");
    EXPECT_EQ(host_item->text(1), "office");
    EXPECT_EQ(host_item->text(2), "servers");
    EXPECT_TRUE(host_item->toolTip(0).contains(QLatin1String("default profiles of the workspace")));
}

//--------------------------------------------------------------------------------------------------
// The profile edit dialog is window-modal: the section that owns it is blocked while it is up,
// detached session windows are not.
TEST(RouterProfilesWidgetTest, ProfileEditDialogIsWindowModal)
{
    RouterProfileEditDialog dialog(true, "credentials", QString(), QJsonArray(), nullptr);
    EXPECT_EQ(dialog.windowModality(), Qt::WindowModal);
}
