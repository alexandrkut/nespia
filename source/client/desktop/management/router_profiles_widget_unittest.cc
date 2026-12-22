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

#include <QAbstractButton>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QHeaderView>
#include <QHideEvent>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSize>
#include <QSplitter>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>

#include <functional>

#include <gtest/gtest.h>

#include "client/desktop/management/router_profile_apply_dialog.h"
#include "client/desktop/management/router_profile_edit_dialog.h"
#include "client/desktop/management/router_profile_draft.h"
#include "client/router/router_test_fixture.h"
#include "client/storage/settings_store.h"

class RouterProfilesWidgetTestPeer
{
public:
    static void setState(RouterProfilesWidget& widget, const QJsonArray& profiles,
                         const QJsonArray& assignments, const QList<RouterWorkspace>& workspaces,
                         const QList<RouterHost>& hosts, const QString& selected_profile_id,
                         const QList<RouterGroup>& groups = {}, const QJsonArray& apply = {})
    {
        widget.profiles_ = profiles;
        widget.assignments_ = assignments;
        widget.workspaces_ = workspaces;
        widget.groups_ = groups;
        widget.hosts_ = hosts;
        widget.apply_ = apply;
        widget.selected_profile_id_ = selected_profile_id;
        widget.rebuildAssignments();
        widget.rebuildApply();
    }

    // The rebuild of the assignments tree on its own - the step every staged change, every
    // profile switch and every refresh of the data goes through.
    static void rebuildAssignments(RouterProfilesWidget& widget)
    {
        widget.rebuildAssignments();
    }

    // The rebuild of the journal table on its own - the step every tick of the journal timer
    // and every profile fetch goes through.
    static void rebuildApply(RouterProfilesWidget& widget)
    {
        widget.rebuildApply();
    }

    // The pin of a fetchTreeData chain, put up the way the fetch puts it: the rebuilds read
    // and restore this position instead of the scrollbar's until it lets go.
    static void pinScroll(RouterProfilesWidget& widget)
    {
        QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
        widget.pinned_scroll_ = tree ? tree->verticalScrollBar()->value() : -1;
    }

    static void unpinScroll(RouterProfilesWidget& widget)
    {
        widget.pinned_scroll_ = -1;
    }

    // The pin step a fetch puts up before it empties the data - the real one of fetchTreeData,
    // which a unit test cannot run whole without a live session: a fetch that finds the pin
    // already up keeps it.
    static void pinScrollForFetch(RouterProfilesWidget& widget)
    {
        widget.pinScrollForFetch();
    }

    // The fetch itself, without a session it cannot find - the dead end that drops the pin.
    static void fetchTreeData(RouterProfilesWidget& widget)
    {
        widget.fetchTreeData();
    }

    static int pinnedScroll(const RouterProfilesWidget& widget)
    {
        return widget.pinned_scroll_;
    }

    // The steps of the fetch chain around the data: the clear of fetchTreeData and the fill
    // of its answers, each followed by the rebuild the chain runs over it.
    static void clearTreeData(RouterProfilesWidget& widget)
    {
        widget.workspaces_.clear();
        widget.groups_.clear();
        widget.hosts_.clear();
        widget.rebuildAssignments();
    }

    static void fillTreeData(RouterProfilesWidget& widget,
                             const QList<RouterWorkspace>& workspaces)
    {
        widget.workspaces_ = workspaces;
        widget.rebuildAssignments();
    }

    static QList<RouterProfileDraft::Entry> draftEntries(RouterProfilesWidget& widget)
    {
        return widget.draft_.entries();
    }

    static QString applyDetailsText(const RouterProfilesWidget& widget, const QTreeWidgetItem* item)
    {
        return widget.applyDetailsText(item);
    }

    // The same entries in the order the Apply run sends them.
    static QList<RouterProfileDraft::Entry> orderedDraftEntries(const RouterProfilesWidget& widget)
    {
        return widget.draft_.orderedEntries();
    }

    static void clearDraft(RouterProfilesWidget& widget)
    {
        widget.draft_.clear();
        widget.rebuildAssignments();
    }

    static bool selectAssignmentNode(RouterProfilesWidget& widget, const QString& text)
    {
        QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
        if (!tree)
            return false;

        // Depth-first over the places of the tree: the workspace, its folders and the hosts
        // under them. The first item whose label matches is the one the user would have
        // clicked.
        const std::function<bool(QTreeWidgetItem*)> visit =
            [&visit, tree, &text](QTreeWidgetItem* item) -> bool
        {
            if (item->text(0) == text)
            {
                tree->setCurrentItem(item);
                return true;
            }

            for (int i = 0; i < item->childCount(); ++i)
            {
                if (visit(item->child(i)))
                    return true;
            }

            return false;
        };

        for (int i = 0; i < tree->topLevelItemCount(); ++i)
        {
            if (visit(tree->topLevelItem(i)))
                return true;
        }

        return false;
    }

    static bool clickButton(RouterProfilesWidget& widget, const QString& object_name)
    {
        QAbstractButton* button = widget.findChild<QAbstractButton*>(object_name);
        if (!button || !button->isEnabled())
            return false;

        button->click();
        QCoreApplication::processEvents();
        return true;
    }

    // What sendDraftEntries sets while it is sending and endDraftRun takes down again: the
    // flag both Apply and Discard read.
    static void setDraftRunInFlight(RouterProfilesWidget& widget, bool in_flight)
    {
        widget.draft_run_in_flight_ = in_flight;
        widget.updateDraftButtons();
    }

    static bool draftRunInFlight(const RouterProfilesWidget& widget)
    {
        return widget.draft_run_in_flight_;
    }

    // The hide of the section, delivered straight: the widget does not have to be shown for
    // its hideEvent to run the discard question.
    static void sendHideEvent(RouterProfilesWidget& widget)
    {
        QHideEvent event;
        widget.hideEvent(&event);
    }

    // The show of the section, delivered the same way - the pair of the hide above, which is
    // what puts the journal refresh back on its feet.
    static void sendShowEvent(RouterProfilesWidget& widget)
    {
        QShowEvent event;
        widget.showEvent(&event);
    }

    // What the "Reset to inherited" action works on: whether it is available for a node, what
    // it asks before it goes, and what it stages once the answer is yes.
    static bool canResetToInherited(const RouterProfilesWidget& widget, const QJsonObject& node)
    {
        return widget.canResetToInherited(node);
    }

    static QString resetToInheritedText(const RouterProfilesWidget& widget, const QString& host_id)
    {
        return widget.resetToInheritedText(host_id);
    }

    static void stageResetToInherited(RouterProfilesWidget& widget, const QJsonObject& node)
    {
        widget.stageResetToInherited(node);
    }

    static void unassignNode(RouterProfilesWidget& widget, const QJsonObject& node)
    {
        widget.unassignNode(node);
    }

    // The nodes of the selection, and a multi-selection built the way a Ctrl-click builds it.
    static QList<QJsonObject> selectedAssignmentNodes(const RouterProfilesWidget& widget)
    {
        return widget.selectedAssignmentNodes();
    }

    static bool selectAssignmentNodes(RouterProfilesWidget& widget, const QStringList& texts)
    {
        QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
        if (!tree)
            return false;

        QList<QTreeWidgetItem*> found;
        const std::function<bool(QTreeWidgetItem*)> visit =
            [&visit, &found, &texts](QTreeWidgetItem* item) -> bool
        {
            if (texts.contains(item->text(0)))
                found.append(item);

            for (int i = 0; i < item->childCount(); ++i)
                visit(item->child(i));

            return false;
        };
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            visit(tree->topLevelItem(i));

        if (found.size() != texts.size())
            return false;

        // The current item first: setCurrentItem clears the selection (the current is selected
        // alone), so the multi-selection is built after it.
        tree->setCurrentItem(found.first());
        tree->clearSelection();
        for (QTreeWidgetItem* item : found)
            item->setSelected(true);
        return true;
    }

    // The stored state of a node, the refusal the resolution reads, and the flags the toggle
    // of the inheritance stages.
    static qint64 storedInheritanceState(const RouterProfilesWidget& widget,
                                         const QJsonObject& node)
    {
        return widget.storedInheritanceState(node);
    }

    static bool inheritanceRefusedForNode(const RouterProfilesWidget& widget,
                                          const QJsonObject& node)
    {
        return widget.inheritanceRefusedForNode(node);
    }

    // The state of a node as the tree and the buttons show it: the staged flag when the draft
    // holds one for the place, the stored one otherwise.
    static qint64 effectiveInheritanceState(const RouterProfilesWidget& widget,
                                            const QJsonObject& node)
    {
        return widget.effectiveInheritanceState(node);
    }

    // The flags the toggle stages for |nodes| - what it used to send at once. The state is
    // the word the commands take: "enabled", "disabled" or "auto".
    static QList<RouterProfileDraft::Entry> inheritanceEntriesForNodes(
        const RouterProfilesWidget& widget, const QList<QJsonObject>& nodes,
        const QString& state)
    {
        return widget.inheritanceEntriesForNodes(nodes, state);
    }

    // The toggle of the inheritance without its modal question: the same staging the two
    // panel buttons and the menu item do, for the selection the widget holds. The question
    // itself cannot be answered in a test - it opens a modal box - so it is read through
    // disableInheritanceQuestion instead.
    static void stageInheritanceForSelection(RouterProfilesWidget& widget,
                                             const QString& state)
    {
        widget.stageInheritanceForSelection(widget.inheritancePlaces(), state);
    }

    // The toggle of the inheritance in the direction that asks no question - Enable. The
    // other direction opens a modal box and cannot be answered in a test, so the staging half
    // of it is read through stageInheritanceForSelection and the question itself through
    // disableInheritanceQuestion.
    static void toggleInheritanceForSelection(RouterProfilesWidget& widget, bool enable)
    {
        widget.toggleInheritanceForSelection(enable);
    }

    static QString disableInheritanceQuestion(const RouterProfilesWidget& widget,
                                              const QList<QJsonObject>& places)
    {
        return widget.disableInheritanceQuestion(places);
    }

    // The question the global reset asks for |nodes|, built the way the button builds it.
    static QString globalResetQuestion(const RouterProfilesWidget& widget,
                                       const QList<QJsonObject>& nodes)
    {
        return widget.globalResetQuestion(widget.globalResetPlan(nodes));
    }

    // The global reset staged without its modal question: the flags and the removals of the
    // selection into the draft.
    static void stageGlobalReset(RouterProfilesWidget& widget,
                                 const QList<QJsonObject>& nodes)
    {
        widget.stageGlobalReset(widget.globalResetPlan(nodes));
    }

    // Whether the section reads itself as shown - the flag the journal refresh ticks on, the
    // pair of what hideEvent takes down.
    static bool isShown(const RouterProfilesWidget& widget) { return widget.shown_; }

    // The ids the force apply sends for |nodes|: the hosts of the selection, once each.
    static QStringList forceApplyHosts(RouterProfilesWidget& widget,
                                       const QList<QJsonObject>& nodes)
    {
        return widget.forceApplyHosts(nodes);
    }

    // The labels the questions and the error messages of the section read for |host_ids|: the
    // hosts by name and id, the unknown ones by their id alone.
    static QStringList hostLabelsOf(RouterProfilesWidget& widget, const QStringList& host_ids)
    {
        return widget.hostLabelsOf(host_ids);
    }
};

//--------------------------------------------------------------------------------------------------
// The assignments tree: three manually resizable columns under Hosts/User Profiles/Host
// Settings Profiles, the host column at first show twice as wide as either profile column, and
// the section opens narrower than it used to - the left panel of the splitter is the smaller
// share. A saved header state (user-resized widths) is restored as it stands, not resized.
TEST(RouterProfilesWidgetTest, AssignmentsTreeHasTwoProfileColumns)
{
    RouterProfilesWidget widget;

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->columnCount(), 3);
    EXPECT_EQ(tree->headerItem()->text(0), "Hosts");
    EXPECT_EQ(tree->headerItem()->text(1), "User Profiles");
    EXPECT_EQ(tree->headerItem()->text(2), "Host Settings Profiles");

    QHeaderView* header = tree->header();
    EXPECT_EQ(header->sectionResizeMode(0), QHeaderView::Interactive);
    EXPECT_EQ(header->sectionResizeMode(1), QHeaderView::Interactive);
    EXPECT_EQ(header->sectionResizeMode(2), QHeaderView::Interactive);

    QSplitter* splitter = widget.findChild<QSplitter*>(QStringLiteral("splitter"));
    ASSERT_NE(splitter, nullptr);

    // At a realistic width the right side (assignments and applications) gets the larger
    // share, the profiles panel keeps a modest one, and the narrow middle column holds the
    // staging arrows.
    widget.resize(1000, 600);
    widget.show();
    QCoreApplication::processEvents();
    ASSERT_EQ(splitter->sizes().size(), 3);
    EXPECT_LT(splitter->sizes().at(0), splitter->sizes().at(2));
    EXPECT_LT(splitter->sizes().at(1), splitter->sizes().at(0));
    EXPECT_EQ(widget.minimumWidth(), 640);

    // First show with no saved state: the host column is twice as wide as either profile
    // column (half the viewport against a quarter each).
    const int host_width = header->sectionSize(0);
    const int user_width = header->sectionSize(1);
    EXPECT_GT(host_width, 0);
    EXPECT_GT(user_width, 0);
    EXPECT_NEAR(host_width, user_width * 2, 2);
    EXPECT_NEAR(header->sectionSize(2), user_width, 2);

    // A user-resized width saved into the state survives a restore untouched.
    header->resizeSection(0, 123);
    const QVariantMap state = widget.saveState();

    RouterProfilesWidget restored;
    restored.restoreState(state);
    restored.resize(1000, 600);
    restored.show();
    QCoreApplication::processEvents();

    QTreeWidget* restored_tree =
        restored.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(restored_tree, nullptr);
    EXPECT_EQ(restored_tree->header()->sectionSize(0), 123);
    EXPECT_EQ(restored_tree->header()->sectionResizeMode(0), QHeaderView::Interactive);
}

//--------------------------------------------------------------------------------------------------
// The profiles list opens with a column wide enough for the profile names, the version column
// filling the rest of the panel. A saved header state (user-resized widths) survives a restore
// untouched.
TEST(RouterProfilesWidgetTest, ProfileListOpensWithRoomForProfileNames)
{
    RouterProfilesWidget widget;

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_profiles"));
    ASSERT_NE(tree, nullptr);
    QHeaderView* header = tree->header();
    EXPECT_GE(header->sectionSize(0), 200);

    // A user-resized width saved into the state survives a restore untouched.
    header->resizeSection(0, 123);
    const QVariantMap state = widget.saveState();

    RouterProfilesWidget restored;
    restored.restoreState(state);
    restored.resize(1000, 600);
    restored.show();
    QCoreApplication::processEvents();

    QTreeWidget* restored_tree =
        restored.findChild<QTreeWidget*>(QStringLiteral("tree_profiles"));
    ASSERT_NE(restored_tree, nullptr);
    EXPECT_EQ(restored_tree->header()->sectionSize(0), 123);
}

//--------------------------------------------------------------------------------------------------
// The workspace node carries a default like a folder does: the two columns name the workspace
// defaults by kind - and a host at the root of the workspace takes them over by inheritance,
// with the tooltip naming the workspace they come from.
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
                     { "is_default", true } },
        QJsonObject{ { "profile_id", "p2" },
                     { "scope", "workspace" },
                     { "scope_id", "7" },
                     { "is_default", true } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterHost root_host;
    root_host.host_id = 101;
    root_host.workspace_id = 7;
    // At the root of the workspace: the membership of the root - the workspace and no folder.
    // The inheritance walks the memberships, the way the router does; the scalar workspace the
    // tree would draw the host under is a drawing matter, not a chain (the router reports no
    // membership for such a host and gives it nothing).
    root_host.memberships.append(QPair<qint64, qint64>(7, 0));
    root_host.display_name = "root-box";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace },
                                           { root_host }, "p1");

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 1);

    QTreeWidgetItem* workspace_item = tree->topLevelItem(0);
    EXPECT_EQ(workspace_item->text(0), "field");
    // No checkboxes anywhere in the tree anymore: assignment goes through the arrows.
    EXPECT_EQ(workspace_item->flags() & Qt::ItemIsUserCheckable, Qt::ItemFlags());
    EXPECT_EQ(workspace_item->text(1), "office");
    EXPECT_EQ(workspace_item->text(2), "servers");

    ASSERT_EQ(workspace_item->childCount(), 1);
    QTreeWidgetItem* host_item = workspace_item->child(0);
    EXPECT_EQ(host_item->flags() & Qt::ItemIsUserCheckable, Qt::ItemFlags());
    EXPECT_EQ(host_item->text(0), "root-box");
    // Inherited, and marked as such: the workspace carries both and the host takes them over.
    // The mask of a host at the root of a workspace is a single sign - the workspace level
    // still supplies the host with its defaults.
    EXPECT_EQ(host_item->text(1), "* office");
    EXPECT_EQ(host_item->text(2), "* servers");
    EXPECT_TRUE(host_item->toolTip(0).contains(QLatin1String("default profiles of the workspace")));
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from workspace \"field\"")));
    EXPECT_TRUE(host_item->toolTip(2).contains(QLatin1String("from workspace \"field\"")));
}

//--------------------------------------------------------------------------------------------------
// The landing space is marked with "*" in the tree: the node shows "*field" while an ordinary
// space shows its name. The mark is display only - the node data keeps the workspace id, so
// the arrows and the columns work on the space as before.
TEST(RouterProfilesWidgetTest, LandingWorkspaceIsMarkedWithAStar)
{
    RouterProfilesWidget widget;

    RouterWorkspace landing;
    landing.entry_id = 7;
    landing.name = "field";
    landing.landing = 1;

    RouterWorkspace plain;
    plain.entry_id = 8;
    plain.name = "office";

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, { landing, plain }, {}, "");

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);

    EXPECT_EQ(tree->topLevelItem(0)->text(0), "*field");
    EXPECT_EQ(tree->topLevelItem(1)->text(0), "office");

    const QJsonObject landing_node =
        tree->topLevelItem(0)->data(0, Qt::UserRole).value<QJsonObject>();
    EXPECT_EQ(landing_node.value(QStringLiteral("node")).toString(), QStringLiteral("workspace"));
    EXPECT_EQ(landing_node.value(QStringLiteral("workspace_id")).toInteger(), 7);
}

//--------------------------------------------------------------------------------------------------
// The landing space stands first in the assignments tree whatever the order of names the
// router reports them in: the two passes over workspaces_ create its node first, the rest
// follow in the reported order. A landing named last in the list - the router sorts the
// workspaces by the clean name - still comes out on top, and a third space between the two
// does not take its place.
TEST(RouterProfilesWidgetTest, TheLandingWorkspaceStandsFirstWhateverItsName)
{
    RouterProfilesWidget widget;

    RouterWorkspace plain;
    plain.entry_id = 8;
    plain.name = "alpha";

    RouterWorkspace middle;
    middle.entry_id = 9;
    middle.name = "middle";

    RouterWorkspace landing;
    landing.entry_id = 7;
    landing.name = "z-landing"; // Lexicographically last - the order alone would put it below.
    landing.landing = 1;

    // The order the router reports them in - by name, the landing last.
    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, { plain, landing }, {}, "");

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);

    EXPECT_EQ(tree->topLevelItem(0)->text(0), "*z-landing");
    EXPECT_EQ(tree->topLevelItem(1)->text(0), "alpha");

    // The mark is display only: the node keeps the workspace id, the arrows work on it.
    const QJsonObject landing_node =
        tree->topLevelItem(0)->data(0, Qt::UserRole).value<QJsonObject>();
    EXPECT_EQ(landing_node.value(QStringLiteral("node")).toString(), QStringLiteral("workspace"));
    EXPECT_EQ(landing_node.value(QStringLiteral("workspace_id")).toInteger(), 7);

    // And with a space between them: the landing stays first, the rest keep the name order.
    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, { plain, middle, landing }, {}, "");

    ASSERT_EQ(tree->topLevelItemCount(), 3);
    EXPECT_EQ(tree->topLevelItem(0)->text(0), "*z-landing");
    EXPECT_EQ(tree->topLevelItem(1)->text(0), "alpha");
    EXPECT_EQ(tree->topLevelItem(2)->text(0), "middle");
}

//--------------------------------------------------------------------------------------------------
// Staging a place over with the arrows works on the place selected in the tree, and stages the
// same draft entries the checkboxes used to: a workspace or a folder over the right arrow is
// its default, over the left arrow is its removal, a host over the right arrow is an explicit
// assignment. The old Assign/Remove buttons are gone, and Apply and Discard live under the
// assignments tree now.
TEST(RouterProfilesWidgetTest, ArrowsStageAssignAndUnassign)
{
    RouterProfilesWidget widget;

    EXPECT_EQ(widget.findChild<QAbstractButton*>(QStringLiteral("button_assign")), nullptr);
    EXPECT_EQ(widget.findChild<QAbstractButton*>(QStringLiteral("button_unassign")), nullptr);

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "office" } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder;
    folder.entry_id = 9;
    folder.workspace_id = 7;
    folder.parent_id = 0;
    folder.name = "servers-folder";

    RouterHost root_host;
    root_host.host_id = 101;
    root_host.workspace_id = 7;
    root_host.display_name = "root-box";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { root_host },
                                           "p1", { folder });

    const auto staged = [&widget]() { return RouterProfilesWidgetTestPeer::draftEntries(widget); };

    // Folder selected in the tree, right arrow: a default of the folder.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers-folder")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "space");
    EXPECT_EQ(staged().constFirst().scope_id, "9");
    EXPECT_TRUE(staged().constFirst().is_default);
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    // Workspace selected, right arrow: a default of the workspace.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "workspace");
    EXPECT_EQ(staged().constFirst().scope_id, "7");
    EXPECT_TRUE(staged().constFirst().is_default);
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    // Host selected, right arrow: an explicit assignment, no default flag.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "host");
    EXPECT_FALSE(staged().constFirst().is_default);
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    // And back: with the workspace default in place, the left arrow on the selected workspace
    // stages its removal.
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles,
        QJsonArray{ QJsonObject{ { "profile_id", "p1" },
                                 { "scope", "workspace" },
                                 { "scope_id", "7" },
                                 { "is_default", true } } },
        { workspace }, { root_host }, "p1", { folder });

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_left")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::UNASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "workspace");

    // The rebuild that the staging caused kept the place selected: the next arrow works on it
    // without a fresh selection, and the assignment over the removal replaces it in the draft.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "workspace");

    // Apply and Discard sit under the assignments tree (the right panel), not in the left
    // column with New/Edit/Delete.
    for (const char* name : { "button_apply", "button_discard" })
    {
        QAbstractButton* button = widget.findChild<QAbstractButton*>(QString::fromLatin1(name));
        ASSERT_NE(button, nullptr) << name;

        bool in_assignments = false;
        bool in_profiles = false;
        for (const QObject* ancestor = button; ancestor; ancestor = ancestor->parent())
        {
            in_assignments = in_assignments || ancestor->objectName() == "panel_assignments";
            in_profiles = in_profiles || ancestor->objectName() == "panel_profiles";
        }

        EXPECT_TRUE(in_assignments) << name;
        EXPECT_FALSE(in_profiles) << name;
    }
}

//--------------------------------------------------------------------------------------------------
// The Host column of the apply-status table writes the host label with its id in
// parentheses, and falls back to the bare id for a host the section does not know.
TEST(RouterProfilesWidgetTest, ApplyTableHostColumnShowsNameAndId)
{
    RouterProfilesWidget widget;

    RouterHost known;
    known.host_id = 101;
    known.display_name = "root-box";

    // A host the section knows but that has neither a display nor a computer name yet: its
    // label is already the bare id, so the id must not be appended to it a second time.
    RouterHost nameless;
    nameless.host_id = 202;

    const QJsonArray apply = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "detail", "{}" },
                     { "version", 3 },
                     { "last_attempt", 0 } },
        QJsonObject{ { "host_id", "202" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "detail", "{}" },
                     { "version", 2 },
                     { "last_attempt", 0 } },
        QJsonObject{ { "host_id", "555" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "detail", "{}" },
                     { "version", 1 },
                     { "last_attempt", 0 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known, nameless }, QString(), {},
                                           apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 3);

    // The label, the id in parentheses - and a bare id when the host has no name or is unknown.
    EXPECT_EQ(tree->topLevelItem(0)->text(0), QStringLiteral("root-box (101)"));
    EXPECT_EQ(tree->topLevelItem(1)->text(0), QStringLiteral("202"));
    EXPECT_EQ(tree->topLevelItem(2)->text(0), QStringLiteral("555"));
}

//--------------------------------------------------------------------------------------------------
// The profile edit dialog is window-modal: the section that owns it is blocked while it is up,
// detached session windows are not.
TEST(RouterProfilesWidgetTest, ProfileEditDialogIsWindowModal)
{
    RouterProfileEditDialog dialog(true, "credentials", QString(), QJsonArray(), nullptr);
    EXPECT_EQ(dialog.windowModality(), Qt::WindowModal);
}

namespace {

// One staged entry - the workspace selected in the tree and moved over with the right arrow,
// which is what makes Apply and Discard go live.
bool stageOneDraftEntry(RouterProfilesWidget& widget)
{
    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "office" } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterHost root_host;
    root_host.host_id = 101;
    root_host.workspace_id = 7;
    root_host.display_name = "root-box";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { root_host },
                                           "p1");

    if (!RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("field")))
    {
        return false;
    }

    if (!RouterProfilesWidgetTestPeer::clickButton(widget,
                                                   QStringLiteral("button_transfer_right")))
    {
        return false;
    }

    return RouterProfilesWidgetTestPeer::draftEntries(widget).size() == 1;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// A run of the draft owns it: Apply and Discard are off while it goes out - a second Apply
// cannot take a second snapshot of the same entries, a Discard cannot clear the draft under a
// run still sending it - and both are back the moment the run ends.
TEST(RouterProfilesWidgetTest, DraftRunDisablesApplyAndDiscardUntilItEnds)
{
    RouterProfilesWidget widget;
    ASSERT_TRUE(stageOneDraftEntry(widget));

    QAbstractButton* apply = widget.findChild<QAbstractButton*>(QStringLiteral("button_apply"));
    QAbstractButton* discard =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_discard"));
    ASSERT_NE(apply, nullptr);
    ASSERT_NE(discard, nullptr);

    EXPECT_TRUE(apply->isEnabled());
    EXPECT_TRUE(discard->isEnabled());
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::draftRunInFlight(widget));

    // The run takes both buttons away - and a click on either of them goes nowhere.
    RouterProfilesWidgetTestPeer::setDraftRunInFlight(widget, true);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::draftRunInFlight(widget));
    EXPECT_FALSE(apply->isEnabled());
    EXPECT_FALSE(discard->isEnabled());
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::clickButton(widget, QStringLiteral("button_apply")));
    EXPECT_FALSE(
        RouterProfilesWidgetTestPeer::clickButton(widget, QStringLiteral("button_discard")));

    // The draft the run is sending is still there while the buttons are off.
    EXPECT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);

    // The run ends: both buttons take their state from the draft again.
    RouterProfilesWidgetTestPeer::setDraftRunInFlight(widget, false);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::draftRunInFlight(widget));
    EXPECT_TRUE(apply->isEnabled());
    EXPECT_TRUE(discard->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// Hiding the section during a run does not touch the draft: the run sends the entries it
// snapshotted and takes them out of the draft as the router answers, so clearing it here would
// leave an empty draft under changes that still go out. With no run the question is asked as
// it always was - that path is not exercised here, it opens a modal box.
TEST(RouterProfilesWidgetTest, HidingDuringADraftRunKeepsTheDraft)
{
    RouterProfilesWidget widget;
    ASSERT_TRUE(stageOneDraftEntry(widget));

    RouterProfilesWidgetTestPeer::setDraftRunInFlight(widget, true);
    RouterProfilesWidgetTestPeer::sendHideEvent(widget);

    // The draft is still staged and the run still owns it - the hide changed nothing.
    EXPECT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::draftRunInFlight(widget));

    const QAbstractButton* apply =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_apply"));
    ASSERT_NE(apply, nullptr);
    EXPECT_FALSE(apply->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The chooser of a list of hosts reads the row, not the text: the dialog this section drives by
// hand exposes its combo box, and the index of that box is the row the user picked. The static
// QInputDialog::getItem() would hand back only the string, which two hosts with the same label
// make ambiguous - the code behind it (onSnapshotPressed, the source chooser of the hosts
// section) reads the index for exactly that reason.
TEST(RouterProfilesWidgetTest, TheChooserReportsTheRowAndNotTheText)
{
    QInputDialog dialog;
    dialog.setInputMode(QInputDialog::TextInput);
    dialog.setWindowTitle(QStringLiteral("Host"));
    dialog.setLabelText(QStringLiteral("Host:"));
    dialog.setComboBoxItems({ QStringLiteral("twin"), QStringLiteral("twin"),
                              QStringLiteral("other") });
    dialog.setComboBoxEditable(false);
    dialog.show();
    QCoreApplication::processEvents();

    QComboBox* combo = dialog.findChild<QComboBox*>();
    ASSERT_NE(combo, nullptr);
    EXPECT_EQ(combo->count(), 3);

    // The second of the two identical labels is the second row, and the box says so.
    combo->setCurrentIndex(1);
    EXPECT_EQ(combo->currentIndex(), 1);
    EXPECT_EQ(combo->currentText(), QStringLiteral("twin"));
}

namespace {

// A profile record the tree lists: an id, a kind and a name.
QJsonObject profileRecord(const char* id, const char* kind, const char* name)
{
    QJsonObject profile;
    profile.insert("id", id);
    profile.insert("kind", kind);
    profile.insert("name", name);
    return profile;
}

// An assignment row the way the router keeps one.
QJsonObject assignmentRow(const char* profile_id, const char* scope, const QString& scope_id,
                          bool is_default)
{
    QJsonObject row;
    row.insert("profile_id", profile_id);
    row.insert("scope", scope);
    row.insert("scope_id", scope_id);
    row.insert("is_default", is_default);
    return row;
}

RouterGroup folderRecord(qint64 entry_id, qint64 workspace_id, qint64 parent_id,
                         const char* name)
{
    RouterGroup group;
    group.entry_id = entry_id;
    group.workspace_id = workspace_id;
    group.parent_id = parent_id;
    group.name = name;
    return group;
}

// The node of a host the way the tree records it in the item data.
QJsonObject hostNode(const QString& host_id, qint64 workspace_id, qint64 group_id)
{
    return QJsonObject{ { "node", "host" },
                        { "host_id", host_id },
                        { "workspace_id", workspace_id },
                        { "group_id", group_id } };
}

// The item at |path| down from the single workspace of a one-workspace fixture: {} is the
// workspace, {0} its first child, and so on. Null when the tree is not shaped that way.
QTreeWidgetItem* itemAt(QTreeWidget* tree, const QList<int>& path)
{
    QTreeWidgetItem* item = tree->topLevelItemCount() > 0 ? tree->topLevelItem(0) : nullptr;

    for (const int row : path)
    {
        if (!item || row < 0 || row >= item->childCount())
            return nullptr;
        item = item->child(row);
    }

    return item;
}

// The staged records of a widget as plain objects, so two widgets can be compared field by
// field without an operator== on the entry.
QJsonArray stagedRecords(RouterProfilesWidget& widget)
{
    QJsonArray records;
    for (const RouterProfileDraft::Entry& entry : RouterProfilesWidgetTestPeer::draftEntries(widget))
    {
        records.append(QJsonObject{ { "operation", static_cast<int>(entry.operation) },
                                    { "profile_id", entry.profile_id },
                                    { "scope", entry.scope },
                                    { "scope_id", entry.scope_id },
                                    { "is_default", entry.is_default } });
    }
    return records;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// The details window of a journal row (opened by a double click) carries every record of the
// host in full: the profile name, the state, the version, the attempt and the whole detail that
// the narrow columns elide.
TEST(RouterProfilesWidgetTest, ApplyDetailsTextCarriesEveryRecordInFull)
{
    RouterProfilesWidget widget;

    RouterHost known;
    known.host_id = 101;
    known.display_name = "root-box";

    const QJsonArray profiles = {
        profileRecord("p1", "credentials", "Operators"),
        profileRecord("p2", "host_config", "Settings")
    };
    const QString detail = QStringLiteral(
        "conflict: user name \"duty\" is already taken on the host, the whole long text");
    const QJsonArray apply = {
        QJsonObject{ { "host_id", "101" }, { "profile_id", "p1" },
                     { "state", "error" }, { "detail", detail },
                     { "version", 3 }, { "last_attempt", 1797700000 } },
        QJsonObject{ { "host_id", "101" }, { "profile_id", "p2" },
                     { "state", "pending" }, { "detail", "" },
                     { "version", 1 }, { "last_attempt", 0 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, {}, { known }, QString(), {},
                                           apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 1);

    const QString text =
        RouterProfilesWidgetTestPeer::applyDetailsText(widget, tree->topLevelItem(0));
    EXPECT_TRUE(text.contains(QLatin1String("root-box (101)")));
    EXPECT_TRUE(text.contains(QLatin1String("Operators")));
    EXPECT_TRUE(text.contains(QLatin1String("Settings")));
    EXPECT_TRUE(text.contains(QLatin1String("Error")));
    EXPECT_TRUE(text.contains(QLatin1String("Pending")));
    EXPECT_TRUE(text.contains(QLatin1String("v3")));
    EXPECT_TRUE(text.contains(QLatin1String("v1")));
    EXPECT_TRUE(text.contains(detail));
}

//--------------------------------------------------------------------------------------------------
// The labels the questions and the errors of the section read for their hosts: a host by its
// name with the id in brackets after it - "box (42)" - a host without a name as its id alone,
// without empty brackets, and an id the section does not know as it stands.
TEST(RouterProfilesWidgetTest, TheHostLabelsReadAsNameAndId)
{
    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    RouterHost named;
    named.host_id = 42;
    named.display_name = "box";
    named.memberships.append(QPair<qint64, qint64>(1, 0));

    RouterHost nameless;
    nameless.host_id = 43;
    nameless.memberships.append(QPair<qint64, qint64>(1, 0));

    RouterProfilesWidget widget;
    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, { workspace }, { named, nameless },
                                           QString());

    EXPECT_EQ(RouterProfilesWidgetTestPeer::hostLabelsOf(widget,
                                                         { QStringLiteral("42"),
                                                           QStringLiteral("43"),
                                                           QStringLiteral("99") }),
              (QStringList{ QStringLiteral("box (42)"),
                            QStringLiteral("43"),
                            QStringLiteral("99") }));
}

//--------------------------------------------------------------------------------------------------
// The questions and the staged entries of the section name a host with its id: the disable
// question carries "box (42)" for the host with a name and "43" for the one without, the reset
// question names the host the same way, and the draft entries follow - a host entry carries
// the mention, while the workspace and the folder entries keep their own names, no host id in
// them.
TEST(RouterProfilesWidgetTest, TheQuestionsAndTheDraftEntriesNameTheHostWithItsId)
{
    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost named;
    named.host_id = 42;
    named.display_name = "box";
    named.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterHost nameless;
    nameless.host_id = 43;
    nameless.memberships.append(QPair<qint64, qint64>(1, 11));

    const QJsonArray profiles = { profileRecord("p1", "credentials", "office") };

    RouterProfilesWidget widget;
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace },
                                           { named, nameless }, "p1", { folder });

    // The disable question over both hosts: the named one with its id, the nameless one as its
    // id alone.
    const QString disable_question =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(
            widget, { hostNode(QStringLiteral("42"), 1, 11),
                      hostNode(QStringLiteral("43"), 1, 11) });
    EXPECT_TRUE(disable_question.contains(QLatin1String("box (42)")));
    EXPECT_TRUE(disable_question.contains(QLatin1String("43")));

    // The reset question names the host with its id.
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::resetToInheritedText(widget, "42")
                    .contains(QLatin1String("box (42)")));

    // The draft entries the arrows stage: the host carries the mention, the workspace and the
    // folder keep their own names - no host id in them.
    const auto target_label_of = [&widget](const QString& scope)
    {
        for (const RouterProfileDraft::Entry& entry :
             RouterProfilesWidgetTestPeer::draftEntries(widget))
        {
            if (entry.scope == scope)
                return entry.target_label;
        }
        return QString();
    };

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("box")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    EXPECT_EQ(target_label_of(QStringLiteral("host")), QStringLiteral("box (42)"));
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    EXPECT_EQ(target_label_of(QStringLiteral("workspace")), QStringLiteral("field"));
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    EXPECT_EQ(target_label_of(QStringLiteral("space")), QStringLiteral("servers"));
    RouterProfilesWidgetTestPeer::clearDraft(widget);
}

//--------------------------------------------------------------------------------------------------
// The columns name what a node actually takes, by inheritance: a host in a chain of folders
// takes the default of the nearest folder first, then of the folders above it, then of its
// workspace - every inherited name carries no mark of its own, the mask in front of the list
// says which levels pass their defaults down, and the tooltip names the folder the profile
// comes over from. The folder columns agree: a folder takes what its hosts would, its own
// default first.
TEST(RouterProfilesWidgetTest, HostColumnShowsTheChainOfFolders)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cred-field", "credentials", "field"),
        profileRecord("cred-office", "credentials", "office"),
        profileRecord("cfg-servers", "host_config", "servers")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-field", "space", "12", true),
        assignmentRow("cred-branch", "space", "11", true),
        assignmentRow("cred-office", "workspace", "1", true),
        assignmentRow("cfg-servers", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup outer = folderRecord(11, 1, 0, "root");
    const RouterGroup inner = folderRecord(12, 1, 11, "leaf");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 12));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { outer, inner });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    // The host, drawn under the innermost folder: nearest folder first, then its parent, then
    // the workspace - all of them inherited, none marked. The mask reads as three stars: the
    // two folders and the workspace all still supply the host with defaults.
    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), "*** field, branch, office");
    EXPECT_EQ(host_item->text(2), "*** servers");
    EXPECT_TRUE(host_item->toolTip(1).contains(
        QLatin1String("from folder \"field / root / leaf\"")));
    EXPECT_TRUE(host_item->toolTip(2).contains(QLatin1String("from workspace \"field\"")));

    // The inner folder: its own default unmarked, the ones above it and the workspace marked;
    // the mask reads the workspace and both folders - "***" - exactly as the host below it.
    QTreeWidgetItem* inner_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(inner_item, nullptr);
    EXPECT_EQ(inner_item->text(1), "*** field, branch, office");

    // The outer folder: its own default and the workspace, the inner folder's out of reach;
    // the mask reads the workspace and this folder - "**".
    QTreeWidgetItem* outer_item = itemAt(tree, { 0 });
    ASSERT_NE(outer_item, nullptr);
    EXPECT_EQ(outer_item->text(1), "** branch, office");

    // The workspace node itself has nothing above it: its defaults stand unmarked, as before.
    QTreeWidgetItem* workspace_item = tree->topLevelItem(0);
    ASSERT_NE(workspace_item, nullptr);
    EXPECT_EQ(workspace_item->text(1), "office");
}

//--------------------------------------------------------------------------------------------------
// An explicit assignment of the host is what it takes first - the inheritance behind it is
// still there and still named, because both reach the host: the explicit one wins, the rest
// is what it would fall back to.
TEST(RouterProfilesWidgetTest, HostColumnKeepsTheExplicitAssignmentFirst)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cred-field", "credentials", "field"),
        profileRecord("cred-office", "credentials", "office")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "42", false),
        assignmentRow("cred-branch", "space", "11", true),
        assignmentRow("cred-field", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), "** office, branch, field");
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("office\n")));
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from folder \"field / servers\"")));
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from workspace \"field\"")));
}

//--------------------------------------------------------------------------------------------------
// The inheritance a host turned off for itself: the defaults of the place are taken from
// nowhere - the columns of the host name only what it is assigned by name, and the host alone
// carries the mark. The folder it sits in is enabled and keeps its place: the refusal is the
// host's, it reaches nobody else.
TEST(RouterProfilesWidgetTest, AnInheritanceOffStopsWhatTheNodeInherits)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cred-office", "credentials", "office")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "42", false),
        assignmentRow("cred-branch", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));
    host.workspace_inheritance.insert(1, 2); // The host turned the workspace off.

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);

    // Only the explicit assignment is left, and the label says what the host stopped taking.
    // The mask reads as two minuses: the host cut both levels for itself, and the empty
    // column shows the mask in place of the dash.
    EXPECT_EQ(host_item->text(1), "-- office");
    EXPECT_EQ(host_item->text(2), QStringLiteral("--"));
    EXPECT_EQ(host_item->text(0), QStringLiteral("box (no inheritance)"));

    // The folder itself keeps its place: the refusal is the host's, it reaches nobody else.
    QTreeWidgetItem* folder_item = itemAt(tree, { 0 });
    ASSERT_NE(folder_item, nullptr);
    EXPECT_EQ(folder_item->text(0), QStringLiteral("servers"));
}

//--------------------------------------------------------------------------------------------------
// A folder with the inheritance off stops the defaults for its hosts: its label carries the
// mark, its row shows its own defaults only, and the hosts under it take their explicit
// assignments only - without a mark of their own, the refusal is the folder's, not theirs.
TEST(RouterProfilesWidgetTest, AFolderWithTheInheritanceOffStopsItsHosts)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cred-office", "credentials", "office")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "42", false),
        assignmentRow("cred-branch", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    RouterGroup folder = folderRecord(11, 1, 0, "servers");
    folder.inheritance = 2; // The folder turned the inheritance off for its hosts.

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QTreeWidgetItem* folder_item = itemAt(tree, { 0 });
    ASSERT_NE(folder_item, nullptr);
    EXPECT_EQ(folder_item->text(0), QStringLiteral("servers (no inheritance)"));

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    // The host keeps inheriting its folder, so it carries no mark of its own - the refusal is
    // the folder's. Its explicit assignment is still there; the workspace default above the
    // folder does not come down to it. The mask reads as a cut workspace and a folder that
    // still supplies the host: "-*", and the empty column shows the mask in place of the dash.
    EXPECT_EQ(host_item->text(0), QStringLiteral("box"));
    EXPECT_EQ(host_item->text(1), "-* office");
    EXPECT_EQ(host_item->text(2), QStringLiteral("-*"));
}

//--------------------------------------------------------------------------------------------------
// What the draft stages shows in the columns before anything is applied - a folder default
// staged from the selected node over the right arrow reaches the folder column as its own and
// the host column as inherited, with no Apply in between.
TEST(RouterProfilesWidgetTest, TheDraftIsVisibleInTheColumnsBeforeApply)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = { profileRecord("cred-office", "credentials", "office") };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    // Nothing is assigned on the router yet.
    RouterProfilesWidgetTestPeer::setState(widget, profiles, QJsonArray(), { workspace }, { host },
                                           "cred-office", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_NE(itemAt(tree, { 0 }), nullptr);
    ASSERT_NE(itemAt(tree, { 0, 0 }), nullptr);
    // Both the folder and the host are empty, but under the mask the dash is gone: the signs
    // say what the row inherits, and they stand in for the dash - "**" for the folder, the
    // workspace and the folder, and the same for the host under it.
    ASSERT_EQ(itemAt(tree, { 0 })->text(1), QStringLiteral("**"));
    ASSERT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("**"));

    // The folder default goes into the draft through the arrows, the way a user stages it.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);

    // The tree is rebuilt from the draft: the folder owns it, the host inherits it.
    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QTreeWidgetItem* folder_item = itemAt(tree, { 0 });
    ASSERT_NE(folder_item, nullptr);
    EXPECT_EQ(folder_item->text(1), "** office");

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), "** office");
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from folder \"field / servers\"")));
}

//--------------------------------------------------------------------------------------------------
// "Reset to inherited" is only there for a host that carries an explicit assignment of the
// selected profile, and it says where that profile comes over from once the assignment is
// gone - the folder, the workspace, or nowhere at all.
TEST(RouterProfilesWidgetTest, ResetToInheritedNamesWhereTheProfileComesFrom)
{
    const QJsonArray profiles = {
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cred-office", "credentials", "office")
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    const QJsonObject node = hostNode(QStringLiteral("42"), 1, 11);

    // The host carries the profile explicitly and the folder would carry it too.
    RouterProfilesWidget widget;
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles,
        QJsonArray{ assignmentRow("cred-office", "host", "42", false),
                    assignmentRow("cred-office", "space", "11", true),
                    assignmentRow("cred-branch", "workspace", "1", true) },
        { workspace }, { host }, "cred-office", { folder });

    EXPECT_TRUE(RouterProfilesWidgetTestPeer::canResetToInherited(widget, node));

    // The separate panel button follows the selection: live while a host with an explicit
    // assignment of the selected profile is selected, off once nothing is left to reset.
    QAbstractButton* reset_button =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_reset_inherited"));
    ASSERT_NE(reset_button, nullptr);
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("box")));
    EXPECT_TRUE(reset_button->isEnabled());

    const QString question = RouterProfilesWidgetTestPeer::resetToInheritedText(widget,
                                                                                "42");
    EXPECT_TRUE(question.contains(QLatin1String("box")));
    EXPECT_TRUE(question.contains(QLatin1String("office")));
    EXPECT_TRUE(question.contains(QLatin1String("from folder \"field / servers\"")));

    // Staging the reset takes the explicit assignment out, so there is nothing left to reset.
    RouterProfilesWidgetTestPeer::stageResetToInherited(widget, node);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::canResetToInherited(widget, node));
    EXPECT_FALSE(reset_button->isEnabled());

    // A host with the profile only of its own, and nothing above it to fall back to: the
    // question says the host stops getting the profile instead of naming a source.
    RouterProfilesWidget alone;
    RouterHost root_host;
    root_host.host_id = 43;
    root_host.display_name = "lone";
    root_host.memberships.append(QPair<qint64, qint64>(1, 0));

    RouterProfilesWidgetTestPeer::setState(
        alone, profiles, QJsonArray{ assignmentRow("cred-office", "host", "43", false) },
        { workspace }, { root_host }, "cred-office", { folder });

    const QJsonObject alone_node = hostNode(QStringLiteral("43"), 1, 0);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::canResetToInherited(alone, alone_node));

    const QString alone_question =
        RouterProfilesWidgetTestPeer::resetToInheritedText(alone, "43");
    EXPECT_TRUE(alone_question.contains(QLatin1String("will stop getting the profile")));
    EXPECT_FALSE(alone_question.contains(QLatin1String("from folder")));
}

//--------------------------------------------------------------------------------------------------
// The question reads the flags the section has staged, not only the ones the router holds: a
// folder staged disabled a moment ago cuts the workspace default above it, and the reset does
// not promise a profile the tree will cut once the staged flags are applied - the host stops
// getting the profile instead of taking it "from the workspace".
TEST(RouterProfilesWidgetTest, ResetToInheritedReadsTheStagedFlags)
{
    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office")
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    // The host carries the profile explicitly; the workspace would carry it too - the default
    // above the folder the host sits in.
    RouterProfilesWidget widget;
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles,
        QJsonArray{ assignmentRow("cred-office", "host", "42", false),
                    assignmentRow("cred-office", "workspace", "1", true) },
        { workspace }, { host }, "cred-office", { folder });

    // Without a staged flag the workspace default stands: the reset names it.
    const QString question = RouterProfilesWidgetTestPeer::resetToInheritedText(widget, "42");
    EXPECT_TRUE(question.contains(QLatin1String("box")));
    EXPECT_TRUE(question.contains(QLatin1String("from workspace \"field\"")));

    // The folder is staged disabled: the cut is at the folder, the workspace default above it
    // is refused - the tree will cut the profile once Apply goes. The reset reads the staged
    // flag: the host stops getting the profile, and the question does not promise the one the
    // tree will cut.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("disabled"));
    ASSERT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);

    const QString staged_question =
        RouterProfilesWidgetTestPeer::resetToInheritedText(widget, "42");
    EXPECT_TRUE(staged_question.contains(QLatin1String("will stop getting the profile")));
    EXPECT_FALSE(staged_question.contains(QLatin1String("from workspace")));
}

//--------------------------------------------------------------------------------------------------
// The reset stages the very record the transfer to the left stages: Apply and the router see
// one and the same thing under two names, and the two paths are pinned to each other here so
// they can not drift apart.
TEST(RouterProfilesWidgetTest, ResetToInheritedStagesWhatTheTransferLeftStages)
{
    const QJsonArray profiles = { profileRecord("cred-office", "credentials", "office") };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    const QJsonObject node = hostNode(QStringLiteral("42"), 1, 11);

    const auto setUp = [&](RouterProfilesWidget& widget)
    {
        RouterProfilesWidgetTestPeer::setState(
            widget, profiles,
            QJsonArray{ assignmentRow("cred-office", "host", "42", false),
                        assignmentRow("cred-office", "space", "11", true) },
            { workspace }, { host }, "cred-office", { folder });
    };

    RouterProfilesWidget via_reset;
    setUp(via_reset);
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::canResetToInherited(via_reset, node));
    RouterProfilesWidgetTestPeer::stageResetToInherited(via_reset, node);

    RouterProfilesWidget via_left;
    setUp(via_left);
    RouterProfilesWidgetTestPeer::unassignNode(via_left, node);

    const QJsonArray reset_records = stagedRecords(via_reset);
    const QJsonArray left_records = stagedRecords(via_left);

    ASSERT_EQ(reset_records.size(), 1);
    EXPECT_EQ(reset_records, left_records);

    const QJsonObject record = reset_records.first().toObject();
    EXPECT_EQ(record.value("operation").toInt(),
              static_cast<int>(RouterProfileDraft::Operation::UNASSIGN));
    EXPECT_EQ(record.value("profile_id").toString(), QStringLiteral("cred-office"));
    EXPECT_EQ(record.value("scope").toString(), QStringLiteral("host"));
    EXPECT_EQ(record.value("scope_id").toString(), QStringLiteral("42"));
}

//--------------------------------------------------------------------------------------------------
// The staging arrows live in their own narrow column between the profiles panel and the right
// side - not inside either of them, the splitter carries three children, and the profiles
// panel keeps a modest width. The arrows work only when a profile is selected and a place is
// current in the tree.
TEST(RouterProfilesWidgetTest, ArrowsLiveBetweenThePanelsAndFollowTheSelection)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "office" } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, {}, "p1");

    for (const char* name : { "button_transfer_right", "button_transfer_left" })
    {
        QAbstractButton* button = widget.findChild<QAbstractButton*>(QString::fromLatin1(name));
        ASSERT_NE(button, nullptr) << name;

        bool in_profiles = false;
        bool in_assignments = false;
        bool in_transfer = false;
        for (const QObject* ancestor = button; ancestor; ancestor = ancestor->parent())
        {
            in_profiles = in_profiles || ancestor->objectName() == "panel_profiles";
            in_assignments = in_assignments || ancestor->objectName() == "panel_assignments";
            in_transfer = in_transfer || ancestor->objectName() == "panel_transfer";
        }

        EXPECT_FALSE(in_profiles) << name;
        EXPECT_FALSE(in_assignments) << name;
        EXPECT_TRUE(in_transfer) << name;

        // A profile is selected, but no place is yet: the arrows wait.
        EXPECT_FALSE(button->isEnabled()) << name;
    }

    QSplitter* splitter = widget.findChild<QSplitter*>(QStringLiteral("splitter"));
    ASSERT_NE(splitter, nullptr);
    EXPECT_EQ(splitter->count(), 3);
    ASSERT_NE(splitter->widget(1), nullptr);
    EXPECT_EQ(splitter->widget(1)->objectName(), QStringLiteral("panel_transfer"));

    QWidget* profiles_panel = widget.findChild<QWidget*>(QStringLiteral("panel_profiles"));
    ASSERT_NE(profiles_panel, nullptr);
    EXPECT_EQ(profiles_panel->maximumWidth(), 340);

    // The arrows are real buttons: 40 px a side, with a 24 px icon inside - big enough to hit.
    for (const char* name : { "button_transfer_right", "button_transfer_left" })
    {
        const QAbstractButton* button =
            widget.findChild<QAbstractButton*>(QString::fromLatin1(name));
        ASSERT_NE(button, nullptr) << name;
        EXPECT_EQ(button->size(), QSize(40, 40)) << name;
        EXPECT_EQ(button->cursor().shape(), Qt::PointingHandCursor) << name;
    }

    const QToolButton* right = widget.findChild<QToolButton*>(
        QStringLiteral("button_transfer_right"));
    ASSERT_NE(right, nullptr);
    EXPECT_EQ(right->iconSize(), QSize(24, 24));

    // With a place selected in the tree both arrows go live.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    for (const char* name : { "button_transfer_right", "button_transfer_left" })
    {
        const QAbstractButton* button =
            widget.findChild<QAbstractButton*>(QString::fromLatin1(name));
        ASSERT_NE(button, nullptr) << name;
        EXPECT_TRUE(button->isEnabled()) << name;
    }

    // Without a selected profile nothing stages, place or not.
    RouterProfilesWidget no_profile;
    RouterProfilesWidgetTestPeer::setState(no_profile, profiles, {}, { workspace }, {},
                                           QString());
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(no_profile,
                                                                   QStringLiteral("field")));
    for (const char* name : { "button_transfer_right", "button_transfer_left" })
    {
        const QAbstractButton* button =
            no_profile.findChild<QAbstractButton*>(QString::fromLatin1(name));
        ASSERT_NE(button, nullptr) << name;
        EXPECT_FALSE(button->isEnabled()) << name;
    }
}

//--------------------------------------------------------------------------------------------------
// The arrows stage for every selected place: a mixed selection of a folder and a host stages
// the folder default and the explicit assignment in one go, the left arrow stages both
// removals, and the tree keeps the whole selection over the rebuild the staging causes.
TEST(RouterProfilesWidgetTest, TheArrowsAndTheSelectionWorkOnEverySelectedPlace)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "office" } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder;
    folder.entry_id = 9;
    folder.workspace_id = 7;
    folder.parent_id = 0;
    folder.name = "servers-folder";

    RouterHost root_host;
    root_host.host_id = 101;
    root_host.workspace_id = 7;
    root_host.display_name = "root-box";

    RouterHost second_host;
    second_host.host_id = 102;
    second_host.workspace_id = 7;
    second_host.display_name = "second-box";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace },
                                           { root_host, second_host }, "p1", { folder });

    // Mixed selection: the folder and both hosts.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNodes(
        widget, { QStringLiteral("servers-folder"), QStringLiteral("root-box"),
                  QStringLiteral("second-box") }));

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    const QJsonArray records = stagedRecords(widget);
    ASSERT_EQ(records.size(), 3);

    QSet<QPair<QString, bool>> staged;
    for (const QJsonValue& value : records)
    {
        const QJsonObject record = value.toObject();
        staged.insert({ record.value("scope_id").toString(),
                        record.value("is_default").toBool() });
    }
    EXPECT_TRUE(staged.contains({ QStringLiteral("9"), true }));
    EXPECT_TRUE(staged.contains({ QStringLiteral("101"), false }));
    EXPECT_TRUE(staged.contains({ QStringLiteral("102"), false }));

    // The selection survived the rebuild the staging caused: all three places are still in it.
    ASSERT_EQ(RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget).size(), 3);

    // The left arrow stages a removal for every selected place that has an assignment to
    // remove - which, in the draft just built, are all three.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_left")));
    // Assign then unassign of the same places cancel out of the draft.
    EXPECT_TRUE(stagedRecords(widget).isEmpty());
    ASSERT_EQ(RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget).size(), 3);
}

//--------------------------------------------------------------------------------------------------
// The state of a node and the refusal behind it: what the router reported is read back per
// node, and the mark of the tree follows the refusal, not the stored state alone.
TEST(RouterProfilesWidgetTest, TheStateOfANodeIsReadBackAndRefusedWithTheFolders)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));
    host.workspace_inheritance.insert(1, 2);

    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace }, { host },
                                           QString(), { folder });

    const QJsonObject node = hostNode(QStringLiteral("42"), 1, 11);

    EXPECT_EQ(RouterProfilesWidgetTestPeer::storedInheritanceState(widget, node), 2);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::inheritanceRefusedForNode(widget, node));

    // A host without a choice of its own under a disabled folder is not refused: the cut stands
    // at the folder, above the host, and the host keeps inheriting the defaults of the folder it
    // sits in - so it carries no mark of its own.
    RouterHost automatic = host;
    automatic.workspace_inheritance.clear();
    RouterGroup disabled = folder;
    disabled.inheritance = 2;
    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace },
                                           { automatic }, QString(), { disabled });

    const QJsonObject auto_node = hostNode(QStringLiteral("42"), 1, 11);
    EXPECT_EQ(RouterProfilesWidgetTestPeer::storedInheritanceState(widget, auto_node), 0);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::inheritanceRefusedForNode(widget, auto_node));

    // The legacy "enabled" (1) reads as auto: no state of its own any more, and under a
    // disabled folder it is no more refused than the auto one - the cut stands at the folder.
    RouterHost legacy = host;
    legacy.workspace_inheritance.clear();
    legacy.workspace_inheritance.insert(1, 1);
    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace },
                                           { legacy }, QString(), { disabled });

    EXPECT_EQ(RouterProfilesWidgetTestPeer::storedInheritanceState(widget, auto_node), 0);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::inheritanceRefusedForNode(widget, auto_node));

    // A folder node answers with the group's own state.
    const QJsonObject group_node = QJsonObject{ { "node", "group" },
                                                { "workspace_id", 1 },
                                                { "group_id", 11 } };
    EXPECT_EQ(RouterProfilesWidgetTestPeer::storedInheritanceState(widget, group_node), 2);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::inheritanceRefusedForNode(widget, group_node));
}

//--------------------------------------------------------------------------------------------------
// The flags the toggle of the inheritance stages: one per selected host (for the workspace of
// its node) and one per selected folder, with the state by word and the params the router's
// state commands take. A workspace in the selection gives nothing - it has no flag of its
// own. They are entries of the draft now: Apply sends them, Discard drops them.
TEST(RouterProfilesWidgetTest, TheToggleStagesFlagsNameHostWorkspaceGroupAndState)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder;
    folder.entry_id = 9;
    folder.workspace_id = 7;
    folder.parent_id = 0;
    folder.name = "servers-folder";

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 0));

    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace }, { host },
                                           QString(), { folder });

    // The hosts and the folder of the fixture, selected the way a Ctrl-click selects.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNodes(
        widget, { QStringLiteral("root-box"), QStringLiteral("servers-folder") }));
    const QList<QJsonObject> nodes =
        RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget);

    // Selection: the root host and the folder.
    ASSERT_EQ(nodes.size(), 2);

    const QList<RouterProfileDraft::Entry> disabling =
        RouterProfilesWidgetTestPeer::inheritanceEntriesForNodes(widget, nodes,
                                                             QStringLiteral("disabled"));
    ASSERT_EQ(disabling.size(), 2);

    const RouterProfileDraft::Entry* host_flag = nullptr;
    const RouterProfileDraft::Entry* folder_flag = nullptr;
    for (const RouterProfileDraft::Entry& entry : disabling)
    {
        if (entry.scope == QLatin1String("host"))
            host_flag = &entry;
        else
            folder_flag = &entry;
    }

    ASSERT_NE(host_flag, nullptr);
    ASSERT_NE(folder_flag, nullptr);

    EXPECT_EQ(host_flag->operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(host_flag->scope_id, QStringLiteral("101"));
    EXPECT_EQ(host_flag->workspace_id, 7);
    EXPECT_EQ(host_flag->inheritance_state, QStringLiteral("disabled"));

    EXPECT_EQ(folder_flag->operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(folder_flag->scope_id, QStringLiteral("9"));
    EXPECT_EQ(folder_flag->workspace_id, 7);
    EXPECT_EQ(folder_flag->inheritance_state, QStringLiteral("disabled"));

    // The params the router's state commands take: the host with its workspace, the folder
    // with itself, the state by word.
    const QJsonObject host_params = RouterProfileDraft::paramsOf(*host_flag);
    EXPECT_EQ(host_params.value("host_id").toString(), QStringLiteral("101"));
    EXPECT_EQ(host_params.value("workspace_id").toInteger(), 7);
    EXPECT_EQ(host_params.value("state").toString(), QStringLiteral("disabled"));

    const QJsonObject folder_params = RouterProfileDraft::paramsOf(*folder_flag);
    EXPECT_EQ(folder_params.value("group_id").toInteger(), 9);
    EXPECT_EQ(folder_params.value("state").toString(), QStringLiteral("disabled"));

    const QList<RouterProfileDraft::Entry> enabling =
        RouterProfilesWidgetTestPeer::inheritanceEntriesForNodes(widget, nodes,
                                                             QStringLiteral("enabled"));
    ASSERT_EQ(enabling.size(), 2);
    EXPECT_EQ(enabling.constFirst().inheritance_state, QStringLiteral("enabled"));
}

//--------------------------------------------------------------------------------------------------
// The staged flags are ordinary entries of the draft: they count on the Apply button, they
// leave with Discard, and the draft sends them before the assignments (the order is checked
// in RouterProfileDraftTest.SendingOrderPutsTheFlagsBeforeTheAssignments).
TEST(RouterProfilesWidgetTest, StagedFlagsCountOnTheApplyButton)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder;
    folder.entry_id = 9;
    folder.workspace_id = 7;
    folder.parent_id = 0;
    folder.name = "servers-folder";

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 0));

    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace }, { host },
                                           QString(), { folder });

    QAbstractButton* apply = widget.findChild<QAbstractButton*>(QStringLiteral("button_apply"));
    ASSERT_NE(apply, nullptr);
    EXPECT_FALSE(apply->isEnabled());

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNodes(
        widget, { QStringLiteral("root-box"), QStringLiteral("servers-folder") }));

    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("disabled"));

    EXPECT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 2);
    EXPECT_TRUE(apply->isEnabled());
    EXPECT_EQ(apply->property("text").toString(), QStringLiteral("Apply (2)"));

    // The other direction - the Enable toggle the buttons run: the host goes to "auto" and
    // the folder to "enabled", and both are the states the router already holds, so the
    // staging goes away instead of turning into commands that change nothing.
    RouterProfilesWidgetTestPeer::toggleInheritanceForSelection(widget, true);

    EXPECT_TRUE(RouterProfilesWidgetTestPeer::draftEntries(widget).isEmpty());
    EXPECT_FALSE(apply->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The two inheritance buttons: the first is live while any selected place carries the refusal
// (there is something to turn on), the second while any place does not; without places both
// stay dark. The legacy "enabled" state of a host carries no mark of its own any more - it
// reads as auto, the default inheritance.
TEST(RouterProfilesWidgetTest, TheInheritanceButtonsFollowTheSelection)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "office" } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 0));
    host.workspace_inheritance.insert(7, 2); // The host turned the workspace off.

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { host }, "p1");

    QPushButton* enable =
        widget.findChild<QPushButton*>(QStringLiteral("button_enable_inheritance"));
    QPushButton* global =
        widget.findChild<QPushButton*>(QStringLiteral("button_global_reset"));
    ASSERT_NE(enable, nullptr);
    ASSERT_NE(global, nullptr);

    // The host is in the tree (as the current place of a fresh rebuild) and its state is off:
    // both buttons answer for it, the global one for the same host alone. The label carries
    // the mark of the stopped inheritance.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box (no inheritance)")));
    EXPECT_TRUE(enable->isEnabled());
    EXPECT_TRUE(global->isEnabled());

    // The legacy "enabled" state of the host: it reads as auto now - no mark of its own on
    // the label, and the first button has nothing to turn on. The global one stays dark,
    // there is nothing explicit to remove either - the host is empty otherwise.
    RouterHost enabled = host;
    enabled.workspace_inheritance.insert(7, 1); // The legacy "enabled" flag on the host.
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { enabled },
                                           "p1");
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box")));
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_FALSE(global->isEnabled());

    // An explicit assignment turns the global reset back on.
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles,
        QJsonArray{ QJsonObject{ { "profile_id", "p1" },
                                 { "scope", "host" },
                                 { "scope_id", "101" },
                                 { "is_default", false } } },
        { workspace }, { enabled }, "p1");
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box")));
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_TRUE(global->isEnabled());

    // No hosts at all: both stay dark.
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, {}, "p1");
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_FALSE(global->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The global reset button by the spec: a place of the scope disabled - stored or staged - or an
// explicit assignment of one of the hosts it touches. A host everything auto about, with nothing
// explicit, gives the reset nothing - its folders already decide for it - and the button stays
// dark. A flag staged a moment ago counts as the state the tree shows: a disabled staged a
// moment ago is a disabled place the reset turns on, and one turned back to auto is not.
TEST(RouterProfilesWidgetTest, TheGlobalResetButtonWaitsForADisabledPlaceOrAnExplicit)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("p1", "credentials", "office")
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder = folderRecord(9, 7, 0, "servers"); // enabled, nothing to turn

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 0));
    // No flag of its own: everything auto.

    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { host },
                                           "p1", { folder });

    QAbstractButton* enable =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_enable_inheritance"));
    QAbstractButton* disable =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_disable_inheritance"));
    QAbstractButton* global =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_global_reset"));
    ASSERT_NE(enable, nullptr);
    ASSERT_NE(disable, nullptr);
    ASSERT_NE(global, nullptr);

    // All auto, nothing explicit: only the way down stands for the host - there is nothing to
    // turn on, the folders already decide for it - and the reset has nothing to do, dark.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box")));
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_TRUE(disable->isEnabled());
    EXPECT_FALSE(global->isEnabled());

    // A disabled flag staged a moment ago: the reset turns it on - the button is live.
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("disabled"));
    EXPECT_TRUE(global->isEnabled());

    // The stage turned back to auto - what Enable stages now: the host is where the folders
    // already leave it, nothing disabled, nothing explicit - dark again.
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("auto"));
    EXPECT_FALSE(global->isEnabled());

    // An explicit assignment of the host: the reset takes it away - the button is live, the
    // staged flag above notwithstanding.
    RouterProfilesWidgetTestPeer::clearDraft(widget);
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles,
        QJsonArray{ assignmentRow("p1", "host", "101", false) },
        { workspace }, { host }, "p1", { folder });
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box")));
    EXPECT_TRUE(global->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The global reset button over a folder or a workspace: the scope reaches the groups and the
// hosts under the node. A disabled folder of the workspace is a disabled place - the button is
// live even though every host of it is auto and nothing is explicit. All folders enabled, hosts
// auto, nothing explicit: the folders already decide, dark.
TEST(RouterProfilesWidgetTest, TheGlobalResetButtonCountsTheFoldersOfAWorkspace)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("p1", "credentials", "office")
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 9));

    QAbstractButton* global =
        widget.findChild<QAbstractButton*>(QStringLiteral("button_global_reset"));
    ASSERT_NE(global, nullptr);

    // The folder of the workspace is disabled.
    RouterGroup disabled = folderRecord(9, 7, 0, "servers");
    disabled.inheritance = 2;
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { host },
                                           "p1", { disabled });

    // The workspace: the reset has a place to turn on - live.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    EXPECT_TRUE(global->isEnabled());

    // The disabled folder itself, selected alone: the same place, the same answer.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers (no inheritance)")));
    EXPECT_TRUE(global->isEnabled());

    // The folder enabled, the host auto, nothing explicit: the folders decide for the hosts -
    // the reset has nothing to do, dark.
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { host },
                                           "p1", { folderRecord(9, 7, 0, "servers") });
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    EXPECT_FALSE(global->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The toggle of the inheritance as the menu and the buttons run it: the question the selection
// gets, the staging of the whole selection - one flag per host and folder, each in the workspace
// of its own node - and the workspace node giving nothing, it has no flag of its own. The auto
// of the personal choice goes to a host alone: a folder is stored enabled or disabled, it has
// no such state to take back.
TEST(RouterProfilesWidgetTest, TheMenuToggleActsOnTheWholeSelectionAndSkipsWorkspaces)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder = folderRecord(9, 7, 0, "servers-folder"); // enabled

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 0));

    RouterHost other;
    other.host_id = 102;
    other.workspace_id = 7;
    other.display_name = "folder-box";
    other.memberships.append(QPair<qint64, qint64>(7, 0));
    other.workspace_inheritance.insert(7, 2); // a choice of its own to take back

    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace },
                                           { host, other }, QString(), { folder });

    // The whole selection - the workspace, the folder and the host - a Ctrl-click builds.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNodes(
        widget, { QStringLiteral("field"), QStringLiteral("servers-folder"),
                  QStringLiteral("root-box") }));
    const QList<QJsonObject> nodes =
        RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget);
    ASSERT_EQ(nodes.size(), 3);

    // The question the toggle asks: the general wording for a mixed selection, the folder named
    // with its workspace, the host by its label - the workspace itself not named.
    const QString question =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(widget, nodes);
    EXPECT_TRUE(question.contains(QLatin1String("root-box")));
    EXPECT_TRUE(question.contains(QLatin1String("servers-folder (field)")));
    EXPECT_TRUE(question.contains(QLatin1String("The hosts will stop getting")));

    // The toggle stages every host and folder of the selection; the workspace gives nothing.
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("disabled"));

    const QList<RouterProfileDraft::Entry> staged =
        RouterProfilesWidgetTestPeer::draftEntries(widget);
    ASSERT_EQ(staged.size(), 2);

    const RouterProfileDraft::Entry* host_flag = nullptr;
    const RouterProfileDraft::Entry* folder_flag = nullptr;
    for (const RouterProfileDraft::Entry& entry : staged)
    {
        if (entry.scope == QLatin1String("host"))
            host_flag = &entry;
        else
            folder_flag = &entry;
    }

    ASSERT_NE(host_flag, nullptr);
    EXPECT_EQ(host_flag->operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(host_flag->scope_id, QStringLiteral("101"));
    EXPECT_EQ(host_flag->workspace_id, 7);
    EXPECT_EQ(host_flag->inheritance_state, QStringLiteral("disabled"));

    ASSERT_NE(folder_flag, nullptr);
    EXPECT_EQ(folder_flag->operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(folder_flag->scope_id, QStringLiteral("9"));
    EXPECT_EQ(folder_flag->workspace_id, 7);
    EXPECT_EQ(folder_flag->inheritance_state, QStringLiteral("disabled"));

    // The personal choice taken back: the auto goes to the host that made a choice alone.
    RouterProfilesWidgetTestPeer::clearDraft(widget);
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("folder-box (no inheritance)")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("auto"));

    const QList<RouterProfileDraft::Entry> auto_staged =
        RouterProfilesWidgetTestPeer::draftEntries(widget);
    ASSERT_EQ(auto_staged.size(), 1);
    EXPECT_EQ(auto_staged.constFirst().operation,
              RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(auto_staged.constFirst().scope, QLatin1String("host"));
    EXPECT_EQ(auto_staged.constFirst().scope_id, QStringLiteral("102"));
    EXPECT_EQ(auto_staged.constFirst().inheritance_state, QStringLiteral("auto"));
}

//--------------------------------------------------------------------------------------------------
// The global reset of a folder: the flag of the folder it turns on, the flags of the disabled
// hosts of its subtree (a host already in auto or in the legacy "enabled" owes nothing - the
// reset would stage the very state it holds), and the removals of the explicit assignments of
// the hosts - one draft, one Apply sends them. The question names the folder with its workspace
// and every host of the subtree, whatever its state.
TEST(RouterProfilesWidgetTest, TheGlobalResetOfAFolderTurnsItsFlagAndTheHostsOfTheSubtree)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("p1", "credentials", "office")
    };

    const QJsonArray assignments = {
        assignmentRow("p1", "host", "102", false)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup outer = folderRecord(9, 7, 0, "servers");
    outer.inheritance = 2; // the flag the reset turns on
    RouterGroup inner = folderRecord(10, 7, 9, "inside"); // enabled, nothing to turn

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 10)); // auto

    RouterHost other;
    other.host_id = 102;
    other.workspace_id = 7;
    other.display_name = "folder-box";
    other.memberships.append(QPair<qint64, qint64>(7, 10)); // auto, with an explicit p1

    RouterHost refused;
    refused.host_id = 103;
    refused.workspace_id = 7;
    refused.display_name = "refused-box";
    refused.memberships.append(QPair<qint64, qint64>(7, 10)); // disabled - owes a flag
    refused.workspace_inheritance.insert(7, 2);

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace },
                                           { host, other, refused }, "p1", { outer, inner });

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers (no inheritance)")));

    const QList<QJsonObject> nodes =
        RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget);
    ASSERT_EQ(nodes.size(), 1);

    // The question: the folder with its workspace, every host of the subtree, and the profile
    // the removals take away.
    const QString question =
        RouterProfilesWidgetTestPeer::globalResetQuestion(widget, nodes);
    EXPECT_TRUE(question.contains(QLatin1String("Enable inheritance in servers (field)")));
    EXPECT_TRUE(question.contains(QLatin1String("root-box")));
    EXPECT_TRUE(question.contains(QLatin1String("folder-box")));
    EXPECT_TRUE(question.contains(QLatin1String("refused-box")));
    EXPECT_TRUE(question.contains(QLatin1String("office")));

    RouterProfilesWidgetTestPeer::stageGlobalReset(widget, nodes);

    // The folder's flag, the flag of the one disabled host of the subtree - the two hosts in
    // auto owe nothing, the reset stages the state they already hold - and the removal of the
    // explicit assignment of one of them: three entries, one Apply sends them.
    const QList<RouterProfileDraft::Entry> staged =
        RouterProfilesWidgetTestPeer::draftEntries(widget);
    ASSERT_EQ(staged.size(), 3);

    int flags = 0;
    const RouterProfileDraft::Entry* removal = nullptr;
    for (const RouterProfileDraft::Entry& entry : staged)
    {
        if (entry.operation == RouterProfileDraft::Operation::SET_INHERITANCE)
        {
            ++flags;
            // The folder turns back on with "enabled" - it has no auto of its own - and the
            // disabled host of the subtree goes to "auto", the default inheritance.
            EXPECT_EQ(entry.inheritance_state,
                      entry.scope == QLatin1String("host") ? QStringLiteral("auto")
                                                           : QStringLiteral("enabled"));
        }
        else if (entry.operation == RouterProfileDraft::Operation::UNASSIGN)
        {
            EXPECT_EQ(entry.profile_id, QStringLiteral("p1"));
            EXPECT_EQ(entry.scope, QLatin1String("host"));
            EXPECT_EQ(entry.scope_id, QStringLiteral("102"));
            removal = &entry;
        }
    }
    EXPECT_EQ(flags, 2);
    ASSERT_NE(removal, nullptr);

    QAbstractButton* apply = widget.findChild<QAbstractButton*>(QStringLiteral("button_apply"));
    ASSERT_NE(apply, nullptr);
    EXPECT_EQ(apply->property("text").toString(), QStringLiteral("Apply (3)"));
}

//--------------------------------------------------------------------------------------------------
// The id collector of the force apply: the hosts of the selection go out once each - a host of
// several places is one host - while the folders and the workspaces give the command nothing,
// and a node without an id gives nothing either.
TEST(RouterProfilesWidgetTest, ForceApplyTakesTheHostsOfTheSelectionOnce)
{
    RouterProfilesWidget widget;

    // The same host in the two workspaces appears under each of them: the selection may hold
    // both nodes of it, and the command goes once, in the order of appearance.
    const QList<QJsonObject> nodes = {
        hostNode(QStringLiteral("101"), 7, 0),
        hostNode(QStringLiteral("101"), 8, 0),
        hostNode(QStringLiteral("102"), 7, 11),
        QJsonObject{ { "node", "group" }, { "workspace_id", 7 }, { "group_id", 11 } },
        QJsonObject{ { "node", "workspace" }, { "workspace_id", 7 } }
    };

    EXPECT_EQ(RouterProfilesWidgetTestPeer::forceApplyHosts(widget, nodes),
              (QStringList{ QStringLiteral("101"), QStringLiteral("102") }));

    EXPECT_EQ(RouterProfilesWidgetTestPeer::forceApplyHosts(
                  widget, { QJsonObject{ { "node", "host" } } }),
              QStringList());
}

//--------------------------------------------------------------------------------------------------
// The force apply button answers for the hosts of the selection alone: a host lights it, a
// folder or a workspace leaves it dark, and so does an empty selection.
TEST(RouterProfilesWidgetTest, TheForceApplyButtonFollowsTheHostsOfTheSelection)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 7, 0, "servers");

    RouterHost host;
    host.host_id = 101;
    host.workspace_id = 7;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 11));

    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace }, { host },
                                           QString(), { folder });

    QPushButton* force_apply =
        widget.findChild<QPushButton*>(QStringLiteral("button_force_apply"));
    ASSERT_NE(force_apply, nullptr);
    EXPECT_FALSE(force_apply->isEnabled()); // No selection yet: dark.

    // The host of the tree: the button answers for it.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("root-box")));
    EXPECT_TRUE(force_apply->isEnabled());

    // The folder and the workspace of the selection give the command nothing.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers")));
    EXPECT_FALSE(force_apply->isEnabled());

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("field")));
    EXPECT_FALSE(force_apply->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The apply-status table: six manually resizable columns, none of them stretched, sized by shares
// at the first show (the version takes the narrowest share); a saved header state restores the
// user's widths and the modes come back Interactive.
TEST(RouterProfilesWidgetTest, ApplyTreeColumnsAreInteractiveWithCompactVersion)
{
    RouterProfilesWidget widget;

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->columnCount(), 6);

    QHeaderView* header = tree->header();
    EXPECT_FALSE(header->stretchLastSection());
    for (int section = 0; section < 6; ++section)
        EXPECT_EQ(header->sectionResizeMode(section), QHeaderView::Interactive) << section;

    widget.resize(1000, 600);
    widget.show();
    QCoreApplication::processEvents();

    // First show with no saved state: every column has a width and the version column is the
    // narrowest - it only carries "vN".
    for (int section = 0; section < 6; ++section)
        EXPECT_GT(header->sectionSize(section), 0) << section;
    EXPECT_LT(header->sectionSize(3), header->sectionSize(0));
    EXPECT_LT(header->sectionSize(3), header->sectionSize(1));
    EXPECT_LT(header->sectionSize(3), header->sectionSize(2));
    EXPECT_LT(header->sectionSize(3), header->sectionSize(4));
    EXPECT_LT(header->sectionSize(3), header->sectionSize(5));

    // A user-resized width saved into the state survives a restore untouched.
    header->resizeSection(3, 123);
    const QVariantMap state = widget.saveState();

    RouterProfilesWidget restored;
    restored.restoreState(state);
    restored.resize(1000, 600);
    restored.show();
    QCoreApplication::processEvents();

    QTreeWidget* restored_tree = restored.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(restored_tree, nullptr);
    EXPECT_EQ(restored_tree->header()->sectionSize(3), 123);
    EXPECT_FALSE(restored_tree->header()->stretchLastSection());
    for (int section = 0; section < 6; ++section)
    {
        EXPECT_EQ(restored_tree->header()->sectionResizeMode(section),
                  QHeaderView::Interactive) << section;
    }
}

//--------------------------------------------------------------------------------------------------
// The journal is read as a timeline: the newest attempt on top, and the rows that were never
// attempted - last_attempt is 0, the smallest value there is - at the end. The order the
// router lists the rows in says nothing about when they happened, so the sort is over a copy
// of them and the list itself stays what the router sent.
TEST(RouterProfilesWidgetTest, ApplyJournalListsTheNewestAttemptFirst)
{
    RouterProfilesWidget widget;

    const QJsonArray apply = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "detail", QString() },
                     { "version", 1 },
                     { "last_attempt", 100 } },
        QJsonObject{ { "host_id", "102" },
                     { "profile_id", "p1" },
                     { "state", "applied" },
                     { "detail", "{}" },
                     { "version", 1 },
                     { "last_attempt", 300 } },
        QJsonObject{ { "host_id", "103" },
                     { "profile_id", "p1" },
                     { "state", "error" },
                     { "detail", "failed" },
                     { "version", 1 },
                     { "last_attempt", 0 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), QList<RouterWorkspace>(),
                                           QList<RouterHost>(), QString(), QList<RouterGroup>(),
                                           apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 3);

    // 300 first, then 100, and the row that was never sent last.
    EXPECT_EQ(tree->topLevelItem(0)->text(0), QStringLiteral("102"));
    EXPECT_EQ(tree->topLevelItem(1)->text(0), QStringLiteral("101"));
    EXPECT_EQ(tree->topLevelItem(2)->text(0), QStringLiteral("103"));
}

 //--------------------------------------------------------------------------------------------------
// One row per host: a host with several profiles keeps a single row of the journal - the values
// of its profiles are joined into the cells in one order, the newest attempt first - and the row
// carries the host id in its data, the one the button of the journal acts on. A host of mixed
// states has no icon and the color of the worst state; a host of a single state keeps the icon
// and the color it always had. The hosts themselves are ordered by their newest attempt.
TEST(RouterProfilesWidgetTest, ApplyTableKeepsOneRowPerHost)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "alpha" } },
        QJsonObject{ { "id", "p2" }, { "kind", "credentials" }, { "name", "beta" } },
        QJsonObject{ { "id", "p3" }, { "kind", "host_config" }, { "name", "gamma" } }
    };

    // The rows of host 10 are scrambled on purpose: the table reads them in its own order - the
    // newest attempt first, then the name of the profile.
    const QJsonArray apply = {
        QJsonObject{ { "host_id", "10" },
                     { "profile_id", "p2" },
                     { "state", "applied" },
                     { "detail", QString() },
                     { "version", 1 },
                     { "last_attempt", 100 } },
        QJsonObject{ { "host_id", "10" },
                     { "profile_id", "p1" },
                     { "state", "error" },
                     { "detail", "boom" },
                     { "version", 3 },
                     { "last_attempt", 200 } },
        QJsonObject{ { "host_id", "10" },
                     { "profile_id", "p3" },
                     { "state", "pending" },
                     { "detail", QString() },
                     { "version", 1 },
                     { "last_attempt", 0 } },
        // The uniform host: two applications that went through.
        QJsonObject{ { "host_id", "20" },
                     { "profile_id", "p2" },
                     { "state", "applied" },
                     { "detail", "{}" },
                     { "version", 1 },
                     { "last_attempt", 150 } },
        QJsonObject{ { "host_id", "20" },
                     { "profile_id", "p1" },
                     { "state", "applied" },
                     { "detail", "{}" },
                     { "version", 2 },
                     { "last_attempt", 300 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, profiles, QJsonArray(),
                                           QList<RouterWorkspace>(), QList<RouterHost>(),
                                           QString(), QList<RouterGroup>(), apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    // One row per host, the newest attempt of the host on top: 300 of host 20 before the 200 of
    // host 10.
    ASSERT_EQ(tree->topLevelItemCount(), 2);

    QTreeWidgetItem* mixed = tree->topLevelItem(1);
    ASSERT_NE(mixed, nullptr);
    EXPECT_EQ(mixed->text(0), QStringLiteral("10"));
    EXPECT_EQ(mixed->data(0, Qt::UserRole).toString(), QStringLiteral("10"));

    // The cells hold the values of both profiles in the one order of the row - newest attempt
    // first, then the name: alpha (200), beta (100), gamma (0, never sent).
    EXPECT_EQ(mixed->text(1), QStringLiteral("alpha; beta; gamma"));
    EXPECT_EQ(mixed->text(2), QStringLiteral("Error; Applied; Pending"));
    EXPECT_EQ(mixed->text(3), QStringLiteral("v3; v1; v1"));

    const auto date_of = [](qint64 secs)
    {
        return QDateTime::fromSecsSinceEpoch(secs, Qt::LocalTime)
            .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    };

    EXPECT_EQ(mixed->text(4),
              QStringLiteral("%1; %2; —").arg(date_of(200), date_of(100)));
    EXPECT_EQ(mixed->text(5), QStringLiteral("boom"));

    // Mixed states: no icon - there is no icon for a mix - and the color of the worst state the
    // host has, an error first of all.
    EXPECT_TRUE(mixed->icon(2).isNull());
    EXPECT_EQ(mixed->foreground(2).color(), QColor(QStringLiteral("#c62828")));

    // The tooltips say the same per profile: the ids of the row, and the state, version, attempt
    // and detail of each.
    EXPECT_EQ(mixed->toolTip(1), QStringLiteral("p1\np2\np3"));
    EXPECT_EQ(mixed->toolTip(2),
              QStringLiteral("alpha — Error, v3, %1, boom\n"
                             "beta — Applied, v1, %2\n"
                             "gamma — Pending, v1, —")
                  .arg(date_of(200), date_of(100)));

    QTreeWidgetItem* uniform = tree->topLevelItem(0);
    ASSERT_NE(uniform, nullptr);
    EXPECT_EQ(uniform->text(0), QStringLiteral("20"));
    EXPECT_EQ(uniform->data(0, Qt::UserRole).toString(), QStringLiteral("20"));
    EXPECT_EQ(uniform->text(1), QStringLiteral("alpha; beta"));
    EXPECT_EQ(uniform->text(2), QStringLiteral("Applied; Applied"));
    EXPECT_EQ(uniform->text(3), QStringLiteral("v2; v1"));
    EXPECT_EQ(uniform->text(5), QStringLiteral("{}; {}"));

    // The uniform host keeps what it always had: the icon of the applied state and its color.
    EXPECT_FALSE(uniform->icon(2).isNull());
    EXPECT_EQ(uniform->foreground(2).color(), QColor(QStringLiteral("#2e7d32")));
}

//--------------------------------------------------------------------------------------------------
// A state the journal does not know is read as a pending one everywhere: in the text and in the
// order of concern the mixed row takes - a state over an applied one is a state still waiting,
// not an application that went through, and the row keeps the color of the waiting one.
TEST(RouterProfilesWidgetTest, AnUnknownStateReadsAsAPendingOne)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        QJsonObject{ { "id", "p1" }, { "kind", "credentials" }, { "name", "alpha" } },
        QJsonObject{ { "id", "p2" }, { "kind", "credentials" }, { "name", "beta" } }
    };

    // The rows of one host: an unknown state and an applied one - newest attempt first in the
    // cells, beta (200) before alpha (100).
    const QJsonArray apply = {
        QJsonObject{ { "host_id", "10" },
                     { "profile_id", "p1" },
                     { "state", "weird" },
                     { "detail", QString() },
                     { "version", 1 },
                     { "last_attempt", 100 } },
        QJsonObject{ { "host_id", "10" },
                     { "profile_id", "p2" },
                     { "state", "applied" },
                     { "detail", QString() },
                     { "version", 1 },
                     { "last_attempt", 200 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, profiles, QJsonArray(),
                                           QList<RouterWorkspace>(), QList<RouterHost>(),
                                           QString(), QList<RouterGroup>(), apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 1);

    QTreeWidgetItem* row = tree->topLevelItem(0);

    // The text: the unknown state reads as pending, the applied one as it is.
    EXPECT_EQ(row->text(2), QStringLiteral("Applied; Pending"));

    // The color: the mixed row takes the worst state - the unknown one reads as a pending one,
    // and a pending one over an applied one is still waiting, not done. The color of the
    // waiting one, not the green of an application that went through.
    EXPECT_EQ(row->foreground(2).color(), QColor(QStringLiteral("#b58900")));
}

 //--------------------------------------------------------------------------------------------------
// The button of the journal follows the selection of its table: off with an empty journal and
// with nothing selected, on with the one host row the user picked - the row carries the host id
// the command would act on.
TEST(RouterProfilesWidgetTest, TheRemoveApplyButtonFollowsTheJournalSelection)
{
    RouterProfilesWidget widget;

    QPushButton* button = widget.findChild<QPushButton*>(QStringLiteral("button_remove_apply"));
    ASSERT_NE(button, nullptr);

    const QJsonArray apply = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "version", 1 } },
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p2" },
                     { "state", "applied" },
                     { "version", 1 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString(), {}, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    // The journal has a row, but nothing is selected: the button is off.
    ASSERT_EQ(tree->topLevelItemCount(), 1);
    EXPECT_FALSE(button->isEnabled());

    // The row carries the host the command would act on.
    EXPECT_EQ(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(),
              QStringLiteral("101"));

    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_TRUE(button->isEnabled());

    // The selection taken away: the button is off again.
    tree->setCurrentItem(nullptr);
    EXPECT_FALSE(button->isEnabled());

    // An empty journal: nothing to select, the button stays off.
    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString());
    ASSERT_EQ(tree->topLevelItemCount(), 0);
    EXPECT_FALSE(button->isEnabled());
}

 //--------------------------------------------------------------------------------------------------
// The button of the journal works when the clear has something to take: the queue of a host the
// router knows - its applied rows stay, so a host whose rows are all applied is done - and any
// row of a host the router does not know, whose every row goes with the clear.
TEST(RouterProfilesWidgetTest, TheRemoveApplyButtonWaitsForSomethingToRemove)
{
    RouterProfilesWidget widget;

    QPushButton* button = widget.findChild<QPushButton*>(QStringLiteral("button_remove_apply"));
    ASSERT_NE(button, nullptr);

    RouterHost known;
    known.host_id = 101;
    known.display_name = "root-box";

    // A host the router knows with a pending row: the queue is there to take - the button is on.
    const QJsonArray queued = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "version", 1 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known }, QString(), {}, queued);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_TRUE(button->isEnabled());

    // The same host with only an applied row: the router knows it and the applied row stays -
    // there is nothing for the clear to take, and the button is off.
    const QJsonArray applied_only = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "applied" },
                     { "version", 1 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known }, QString(), {},
                                           applied_only);
    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_FALSE(button->isEnabled());

    // The same rows, but the host is not one of the hosts the section lists: every row of it goes
    // with the clear - the button is on again.
    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString(), {}, applied_only);
    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_TRUE(button->isEnabled());

    // The selection taken away: off with nothing selected, the work or not.
    tree->setCurrentItem(nullptr);
    EXPECT_FALSE(button->isEnabled());
}

 //--------------------------------------------------------------------------------------------------
// The flag of the row decides what the clear of a known host takes: the work the host never
// received - a row that is not applied and whose flag says the host does not carry the profile
// - goes with the clear, and the rows the flag says the host carries stay with the host: a
// newer-version row queued while it still has the old profile, the unapplication a removal
// queued because it does. A host whose rows are all kept is done - the button is off; the same
// rows of a host the router does not know go whole - the button is on.
TEST(RouterProfilesWidgetTest, TheRemoveApplyButtonReadsTheCarriedFlagOfTheRows)
{
    RouterProfilesWidget widget;

    QPushButton* button = widget.findChild<QPushButton*>(QStringLiteral("button_remove_apply"));
    ASSERT_NE(button, nullptr);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    RouterHost known;
    known.host_id = 101;
    known.display_name = "root-box";

    // A known host with a pending row the flag marks as never received: the queue is there to
    // take - the button is on.
    const QJsonArray never_received = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "version", 1 },
                     { "host_has_profile", false } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known }, QString(), {},
                                           never_received);
    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_TRUE(button->isEnabled());

    // The same row with the flag: the host carries the profile - the row is newer-version work
    // queued over an application the host has, and it stays with the host. The clear has
    // nothing to take, the button is off.
    const QJsonArray carried = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "version", 2 },
                     { "host_has_profile", true } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known }, QString(), {}, carried);
    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_FALSE(button->isEnabled());

    // The unapplication a removal queued because the host carries the profile: the flag says
    // so - the row stays owed to the host, the button is off.
    const QJsonArray owed_removal = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "unapply" },
                     { "version", 1 },
                     { "host_has_profile", true } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known }, QString(), {},
                                           owed_removal);
    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_FALSE(button->isEnabled());

    // The same carried rows of a host the router does not know: the host is gone and nothing
    // is owed on its name any more - every row goes with the clear, the button is on.
    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString(), {}, carried);
    tree->setCurrentItem(tree->topLevelItem(0));
    EXPECT_TRUE(button->isEnabled());
}

 //--------------------------------------------------------------------------------------------------
// The limit of the journal lives in the client database the widget reads. The fixture gives the
// tests a database of their own to store the limit in, and takes the instance away from it when
// they end: the bare tests of this file run without a database and read the default of the
// journal, and a limit stored here must not leak into them.
class RouterProfilesWidgetApplyLimitTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(dir_.isValid());
        DatabaseTestPeer::setFilePath(dir_.filePath("client.db3"));
        ASSERT_TRUE(Database::instance().isValid());
    }

    void TearDown() override
    {
        // The instance is unselected - the way the removal of a database leaves it - so the next
        // test reads no stored limit and the default of the journal follows.
        Database::select(QString());
    }

    QTemporaryDir dir_;
};

 //--------------------------------------------------------------------------------------------------
// The default of the journal: with no setting stored, the newest thirty hosts are shown, and a
// host that still has work queued is shown past them - the queue does not hide behind the limit.
TEST_F(RouterProfilesWidgetApplyLimitTest, TheJournalShowsTheDefaultLimitPlusTheQueued)
{
    RouterProfilesWidget widget;

    // Forty hosts with an application that went through and a fortieth-one that owes a removal,
    // the last one attempted - the queue of the last in the order of the table.
    QJsonArray apply;
    for (int i = 1; i <= 40; ++i)
    {
        apply.append(QJsonObject{ { "host_id", QString::number(i) },
                                  { "profile_id", "p1" },
                                  { "state", "applied" },
                                  { "version", 1 },
                                  { "last_attempt", 1000 - i } });
    }
    apply.append(QJsonObject{ { "host_id", "41" },
                              { "profile_id", "p2" },
                              { "state", "unapply" },
                              { "version", 1 },
                              { "last_attempt", 0 } });

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString(), {}, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    // The thirty newest of the forty - hosts 1 down to 30, the newest attempts first - plus the
    // queued host 41: the hosts 31 to 40 are the ones the limit leaves out, and the queue is
    // what keeps 41 in the table.
    ASSERT_EQ(tree->topLevelItemCount(), 31);
    EXPECT_EQ(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(), QStringLiteral("1"));
    EXPECT_EQ(tree->topLevelItem(29)->data(0, Qt::UserRole).toString(), QStringLiteral("30"));
    EXPECT_EQ(tree->topLevelItem(30)->data(0, Qt::UserRole).toString(), QStringLiteral("41"));

    QStringList shown;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        shown.append(tree->topLevelItem(i)->data(0, Qt::UserRole).toString());
    EXPECT_FALSE(shown.contains(QStringLiteral("31")));
    EXPECT_TRUE(shown.contains(QStringLiteral("41")));
}

 //--------------------------------------------------------------------------------------------------
// A stored limit replaces the default: five hosts of the newest, plus the queued one past them.
TEST_F(RouterProfilesWidgetApplyLimitTest, AStoredLimitReplacesTheDefault)
{
    ASSERT_TRUE(SettingsStore().setApplyJournalLimit(5));
    ASSERT_EQ(SettingsStore().applyJournalLimit(), 5);

    RouterProfilesWidget widget;

    QJsonArray apply;
    for (int i = 1; i <= 40; ++i)
    {
        apply.append(QJsonObject{ { "host_id", QString::number(i) },
                                  { "profile_id", "p1" },
                                  { "state", "applied" },
                                  { "version", 1 },
                                  { "last_attempt", 1000 - i } });
    }
    apply.append(QJsonObject{ { "host_id", "41" },
                              { "profile_id", "p2" },
                              { "state", "unapply" },
                              { "version", 1 },
                              { "last_attempt", 0 } });

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString(), {}, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    // The five newest - hosts 1 down to 5 - plus the queued host 41.
    ASSERT_EQ(tree->topLevelItemCount(), 6);
    EXPECT_EQ(tree->topLevelItem(0)->data(0, Qt::UserRole).toString(), QStringLiteral("1"));
    EXPECT_EQ(tree->topLevelItem(4)->data(0, Qt::UserRole).toString(), QStringLiteral("5"));
    EXPECT_EQ(tree->topLevelItem(5)->data(0, Qt::UserRole).toString(), QStringLiteral("41"));
}

 //--------------------------------------------------------------------------------------------------
// A host that owes work is shown wherever it stands: a host with an error and a host with an
// owed removal stand past the limit of thirty and are in the table all the same.
TEST_F(RouterProfilesWidgetApplyLimitTest, TheQueuedHostsStandPastTheLimit)
{
    RouterProfilesWidget widget;

    QJsonArray apply;
    for (int i = 1; i <= 32; ++i)
    {
        apply.append(QJsonObject{ { "host_id", QString::number(i) },
                                  { "profile_id", "p1" },
                                  { "state", "applied" },
                                  { "version", 1 },
                                  { "last_attempt", 1000 - i } });
    }

    // The error of host 33 and the removal of host 34 - the last attempted, past the thirty.
    apply.append(QJsonObject{ { "host_id", "33" },
                              { "profile_id", "p2" },
                              { "state", "error" },
                              { "version", 1 },
                              { "last_attempt", 0 } });
    apply.append(QJsonObject{ { "host_id", "34" },
                              { "profile_id", "p3" },
                              { "state", "unapply" },
                              { "version", 1 },
                              { "last_attempt", 0 } });

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, {}, QString(), {}, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    // The thirty newest - hosts 1 down to 30 - plus the two that owe work.
    ASSERT_EQ(tree->topLevelItemCount(), 32);

    QStringList shown;
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        shown.append(tree->topLevelItem(i)->data(0, Qt::UserRole).toString());
    EXPECT_TRUE(shown.contains(QStringLiteral("33")));
    EXPECT_TRUE(shown.contains(QStringLiteral("34")));
    EXPECT_FALSE(shown.contains(QStringLiteral("31")));
    EXPECT_FALSE(shown.contains(QStringLiteral("32")));
}

//--------------------------------------------------------------------------------------------------
// A rebuild of the assignments tree does not throw the user back to the top: the rows are the
// same rows, so the scrollbar takes the same range, and the position is put back after the
// last thing that can move it - the selection restore, which makes the view scroll the current
// row into view. The selection has to survive the rebuild as well; both are checked here.
TEST(RouterProfilesWidgetTest, AssignmentsTreeKeepsItsScrollAndSelectionAcrossARebuild)
{
    RouterProfilesWidget widget;

    // Enough workspaces to make the tree taller than the widget: with a tree that fits there
    // is nothing to scroll and the test would pass without testing anything.
    QList<RouterWorkspace> workspaces;
    for (int i = 1; i <= 60; ++i)
    {
        RouterWorkspace workspace;
        workspace.entry_id = i;
        workspace.name = QStringLiteral("workspace %1").arg(i);
        workspaces.append(workspace);
    }

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), workspaces,
                                           QList<RouterHost>(), QString());

    widget.resize(700, 320);
    widget.show();
    QCoreApplication::processEvents();

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QScrollBar* bar = tree->verticalScrollBar();
    ASSERT_NE(bar, nullptr);
    ASSERT_GT(bar->maximum(), 0)
        << "the tree has to be scrollable for this test to mean anything";

    // A row down the tree, made current the way a click would leave it.
    QTreeWidgetItem* picked = tree->topLevelItem(10);
    ASSERT_NE(picked, nullptr);
    tree->setCurrentItem(picked);
    const QJsonObject picked_node = picked->data(0, Qt::UserRole).toJsonObject();

    bar->setValue(bar->maximum() / 2);
    const int before = bar->value();
    ASSERT_GT(before, 0);

    RouterProfilesWidgetTestPeer::rebuildAssignments(widget);

    // The position: restored after everything that could have moved it.
    EXPECT_EQ(bar->value(), before);

    // The selection: the same place is current again, found by its node data - the rows
    // themselves are new objects after the rebuild.
    QTreeWidgetItem* current = tree->currentItem();
    ASSERT_NE(current, nullptr);
    EXPECT_EQ(current->data(0, Qt::UserRole).toJsonObject(), picked_node);
    EXPECT_TRUE(current->isSelected());
}

//--------------------------------------------------------------------------------------------------
// The journal table keeps its scroll across a rebuild too: it is redrawn on every tick of the
// journal timer and after every profile fetch, and clearing the rows takes the scrollbar back
// to the top - the position is remembered and put back once the rows are all there for the
// scrollbar to take the range it had. The same rows, the same range, the same position.
TEST(RouterProfilesWidgetTest, ApplyJournalKeepsItsScrollAcrossARebuild)
{
    RouterProfilesWidget widget;

    // Enough journal rows to make the table taller than the widget: with a table that fits
    // there is nothing to scroll and the test would pass without testing anything. The hosts
    // are all distinct - the table keeps one row per host - and all of them applied, so the
    // limit of the journal is what decides how many of them reach the table: the first thirty
    // of the sixty, which is still more than the table can hold at once.
    QJsonArray apply;
    for (int i = 0; i < 60; ++i)
    {
        apply.append(QJsonObject{ { "host_id", QString::number(42 + i) },
                                  { "profile_id", "p1" },
                                  { "state", "applied" },
                                  { "version", 1 } });
    }

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(),
                                           QList<RouterWorkspace>(), QList<RouterHost>(),
                                           QString(), QList<RouterGroup>(), apply);

    widget.resize(700, 320);
    widget.show();
    QCoreApplication::processEvents();

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);

    QScrollBar* bar = tree->verticalScrollBar();
    ASSERT_NE(bar, nullptr);
    ASSERT_GT(bar->maximum(), 0)
        << "the journal has to be scrollable for this test to mean anything";

    bar->setValue(bar->maximum() / 2);
    const int before = bar->value();
    ASSERT_GT(before, 0);

    RouterProfilesWidgetTestPeer::rebuildApply(widget);

    // The position: restored after the rows are rebuilt.
    EXPECT_EQ(bar->value(), before);
}

//--------------------------------------------------------------------------------------------------
// The scroll of the assignments tree survives the chain of rebuilds a fetch drives: the fetch
// empties the data and rebuilds over nothing - the scrollbar has no range to hold the position
// and clamps it to the top - then fills it and rebuilds again. The pin the fetch puts up before
// emptying the data stands in for the reading until the last rebuild, so the position comes back
// instead of being lost at the first clamp. The whole async chain needs a live router session
// the unit test does not have, so the pin and the rebuilds it guards are driven here directly.
TEST(RouterProfilesWidgetTest, ThePinnedScrollHoldsTheTreeThroughAFetchChain)
{
    RouterProfilesWidget widget;

    // Enough workspaces to make the tree taller than the widget.
    QList<RouterWorkspace> workspaces;
    for (int i = 1; i <= 60; ++i)
    {
        RouterWorkspace workspace;
        workspace.entry_id = i;
        workspace.name = QStringLiteral("workspace %1").arg(i);
        workspaces.append(workspace);
    }

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), workspaces,
                                           QList<RouterHost>(), QString());

    widget.resize(700, 320);
    widget.show();
    QCoreApplication::processEvents();

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QScrollBar* bar = tree->verticalScrollBar();
    ASSERT_NE(bar, nullptr);
    ASSERT_GT(bar->maximum(), 0)
        << "the tree has to be scrollable for this test to mean anything";

    bar->setValue(bar->maximum() / 2);
    const int before = bar->value();
    ASSERT_GT(before, 0);

    // The pin of a fetch, put up before the data is emptied: the first rebuild of the chain
    // runs over the empty tree and clamps the position to the top - the pin is what remembers it.
    RouterProfilesWidgetTestPeer::pinScroll(widget);
    RouterProfilesWidgetTestPeer::clearTreeData(widget);
    EXPECT_EQ(bar->value(), 0)
        << "the empty tree clamps the scrollbar - that is what the pin is for";

    // The data arrives and the tree is rebuilt over it: the pin puts the position back.
    RouterProfilesWidgetTestPeer::fillTreeData(widget, workspaces);
    EXPECT_EQ(bar->value(), before);

    // The pin lets go with the last rebuild of the chain: the next one reads the scrollbar
    // again, so a position taken by hand survives and the old pin does not come back.
    RouterProfilesWidgetTestPeer::unpinScroll(widget);
    bar->setValue(0);
    RouterProfilesWidgetTestPeer::rebuildAssignments(widget);
    EXPECT_EQ(bar->value(), 0);
}

//--------------------------------------------------------------------------------------------------
// A second fetch while the first chain is still running: the tree is mid-chain, emptied and
// clamped, and the pin of the running chain is what remembers the position the user was at -
// the second fetch keeps the pin it finds instead of reading the clamped slider over it, or
// the chain would restore the clamp and the tree would jump to the start. The pin lets go
// with the last rebuild of the chain, as the first test pins.
TEST(RouterProfilesWidgetTest, ASecondFetchDuringAChainKeepsThePinItFound)
{
    RouterProfilesWidget widget;

    QList<RouterWorkspace> workspaces;
    for (int i = 1; i <= 60; ++i)
    {
        RouterWorkspace workspace;
        workspace.entry_id = i;
        workspace.name = QStringLiteral("workspace %1").arg(i);
        workspaces.append(workspace);
    }

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), workspaces,
                                           QList<RouterHost>(), QString());

    widget.resize(700, 320);
    widget.show();
    QCoreApplication::processEvents();

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QScrollBar* bar = tree->verticalScrollBar();
    ASSERT_NE(bar, nullptr);
    ASSERT_GT(bar->maximum(), 0)
        << "the tree has to be scrollable for this test to mean anything";

    bar->setValue(bar->maximum() / 2);
    const int before = bar->value();
    ASSERT_GT(before, 0);

    // The first fetch: it pins the position before the data goes.
    RouterProfilesWidgetTestPeer::pinScrollForFetch(widget);
    RouterProfilesWidgetTestPeer::clearTreeData(widget);
    EXPECT_EQ(bar->value(), 0);

    // The second fetch starts while the first chain is still running: the pin is up, so it
    // keeps the pin it found - the clamped slider is not read over the position the user was
    // at. Reading the slider now would pin the clamp; the chain restores the wrong thing.
    RouterProfilesWidgetTestPeer::pinScrollForFetch(widget);
    EXPECT_EQ(RouterProfilesWidgetTestPeer::pinnedScroll(widget), before);

    // The data arrives and the tree is rebuilt over it: the pin puts the position back.
    RouterProfilesWidgetTestPeer::fillTreeData(widget, workspaces);
    EXPECT_EQ(bar->value(), before);

    // The pin lets go with the last rebuild of the chain.
    RouterProfilesWidgetTestPeer::unpinScroll(widget);
    EXPECT_EQ(RouterProfilesWidgetTestPeer::pinnedScroll(widget), -1);
}

//--------------------------------------------------------------------------------------------------
// A fetch that finds no session: the chain that holds the pin cannot run on without it, and a
// pin must not outlive the chain that set it - the fetch drops it, the way the dead ends of
// the chain drop it, and the next rebuild reads the scrollbar again.
TEST(RouterProfilesWidgetTest, AFetchWithoutASessionDropsThePin)
{
    RouterProfilesWidget widget;

    QList<RouterWorkspace> workspaces;
    for (int i = 1; i <= 60; ++i)
    {
        RouterWorkspace workspace;
        workspace.entry_id = i;
        workspace.name = QStringLiteral("workspace %1").arg(i);
        workspaces.append(workspace);
    }

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), workspaces,
                                           QList<RouterHost>(), QString());

    widget.resize(700, 320);
    widget.show();
    QCoreApplication::processEvents();

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QScrollBar* bar = tree->verticalScrollBar();
    ASSERT_NE(bar, nullptr);
    ASSERT_GT(bar->maximum(), 0);

    bar->setValue(bar->maximum() / 2);
    RouterProfilesWidgetTestPeer::pinScrollForFetch(widget);
    ASSERT_GE(RouterProfilesWidgetTestPeer::pinnedScroll(widget), 0);

    // The fetch runs without a session - the unit test has none - and drops the pin.
    RouterProfilesWidgetTestPeer::fetchTreeData(widget);
    EXPECT_EQ(RouterProfilesWidgetTestPeer::pinnedScroll(widget), -1);

    // The old pin does not come back: a position taken by hand survives the rebuild.
    bar->setValue(0);
    RouterProfilesWidgetTestPeer::rebuildAssignments(widget);
    EXPECT_EQ(bar->value(), 0);
}

//--------------------------------------------------------------------------------------------------
// A flag staged in the draft reads the way the tree will show it after Apply, before Apply:
// the mark of the folder, the column of its row (its own defaults only - the cut ones are
// gone) and the columns of the host under it all follow the staged state, and so do the two
// buttons - a Disable staged a moment ago takes the Disable button down and leaves the Enable
// button up. The host carries no mark of its own: the refusal is the folder's.
TEST(RouterProfilesWidgetTest, StagedFlagsTurnTheMarksAndTheColumnsBeforeApply)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office"),
        profileRecord("cred-branch", "credentials", "branch")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "42", false),
        assignmentRow("cred-branch", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    // Before the flag: nothing is refused, the folder takes the workspace default and the
    // host takes its explicit assignment first and the inherited one after it.
    ASSERT_EQ(itemAt(tree, { 0 })->text(0), QStringLiteral("servers"));
    EXPECT_EQ(itemAt(tree, { 0 })->text(1), QStringLiteral("** branch"));
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(0), QStringLiteral("box"));
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("** office, branch"));

    QPushButton* enable =
        widget.findChild<QPushButton*>(QStringLiteral("button_enable_inheritance"));
    QPushButton* disable =
        widget.findChild<QPushButton*>(QStringLiteral("button_disable_inheritance"));
    ASSERT_NE(enable, nullptr);
    ASSERT_NE(disable, nullptr);

    // The folder selected: it is stored enabled (a folder is only ever enabled or
    // disabled), so only the way down is possible for it.
    ASSERT_TRUE(
        RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("servers")));
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_TRUE(disable->isEnabled());

    // The Disable staged - through the staging half of the toggle, the question of which is
    // modal and cannot be answered in a test.
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("disabled"));

    ASSERT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);

    // The tree reads the staged state: the folder says so and its row shows its own defaults
    // only - the workspace default above it is cut and gone, its row keeps the cut as the mask
    // and the workspace default is gone: the mask reads "-*" - while the host under it takes
    // only its assignment by name and carries no mark of its own.
    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    EXPECT_EQ(RouterProfilesWidgetTestPeer::effectiveInheritanceState(
                  widget, itemAt(tree, { 0 })->data(0, Qt::UserRole).toJsonObject()),
              2);
    EXPECT_EQ(itemAt(tree, { 0 })->text(0), QStringLiteral("servers (no inheritance)"));
    EXPECT_EQ(itemAt(tree, { 0 })->text(1), QStringLiteral("-*"));
    EXPECT_TRUE(itemAt(tree, { 0 })->toolTip(1).contains(QLatin1String("not passed to the hosts above")));
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(0), QStringLiteral("box"));
    // The staged folder flag already reads in the mask of the host: the workspace is cut,
    // the folder keeps supplying its own defaults - "-*" in front of the assignment.
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("-* office"));

    // The folder is still the selected place: the Disable button is gone for it (it is
    // already staged as disabled), the Enable button is the way back.
    EXPECT_TRUE(enable->isEnabled());
    EXPECT_FALSE(disable->isEnabled());

    // The host of the same fixture has no flag of its own staged: it reads as auto, so only
    // the way down stands for it - there is nothing to turn on.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("box")));
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_TRUE(disable->isEnabled());

    // Staging the state the router already holds takes the staging back: the folder is
    // enabled on the router, so Enable empties the draft and the tree returns to what the
    // router reports.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("servers (no inheritance)")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("enabled"));

    EXPECT_TRUE(RouterProfilesWidgetTestPeer::draftEntries(widget).isEmpty());

    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    EXPECT_EQ(itemAt(tree, { 0 })->text(0), QStringLiteral("servers"));
    EXPECT_EQ(itemAt(tree, { 0 })->text(1), QStringLiteral("** branch"));
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(0), QStringLiteral("box"));
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("** office, branch"));
}

//--------------------------------------------------------------------------------------------------
// The complaint from the stand: "the profiles already assigned disappear from the interface
// when the inheritance is switched off". They must not - an explicit assignment is taken by
// the host whatever the flag says, only the inherited defaults go away. Checked on both
// sides of Apply: with the flag staged in the draft, and with the flag reported by the
// router the way it is after the run.
TEST(RouterProfilesWidgetTest, ExplicitAssignmentSurvivesDisablingInheritance)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office"),
        profileRecord("cred-branch", "credentials", "branch")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "42", false),
        assignmentRow("cred-branch", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("** office, branch"));

    // The Disable staged for the host, the way the button stages it.
    ASSERT_TRUE(
        RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("box")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(
        widget, QStringLiteral("disabled"));
    ASSERT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);

    // Before Apply: the inherited default is gone from the column, the assignment by name
    // is still there - and the mask already reads as the refusal it stages.
    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    EXPECT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("-- office"));

    // After Apply: the router reports the flag, the section reads it back - the explicit
    // assignment still stands, only the defaults of the place are gone.
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    RouterHost flagged = host;
    flagged.workspace_inheritance.insert(1, 2);
    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace },
                                           { flagged }, "cred-office", { folder });

    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("-- office"));
    EXPECT_EQ(host_item->text(0), QStringLiteral("box (no inheritance)"));

    // The workspace default itself is untouched: it is still the default of the workspace,
    // it just does not reach this host anymore.
    EXPECT_EQ(tree->topLevelItem(0)->text(1), QStringLiteral("branch"));
}

//--------------------------------------------------------------------------------------------------
// A folder is named with the workspace it stands in everywhere a confirmation lists folders:
// the name alone tells two folders of different workspaces apart only by luck. The hosts
// keep the labels they have always had.
TEST(RouterProfilesWidgetTest, TheDisableConfirmationNamesFoldersWithTheirWorkspace)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");
    const RouterGroup other = folderRecord(12, 1, 0, "office");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), { workspace },
                                           { host }, QString(), { folder, other });

    ASSERT_TRUE(
        RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("servers")));
    const QString alone =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(
            widget, RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget));

    EXPECT_TRUE(alone.contains(QLatin1String("Disable inheritance for the folder")));
    EXPECT_TRUE(alone.contains(QLatin1String("servers (field)")));
    // The new rule in the words of the question: the folders above and the workspace stop,
    // the default profiles of the folder itself keep coming.
    EXPECT_TRUE(alone.contains(QLatin1String("keep coming")));

    // A selection of a folder and a host goes through the general wording - and the folder
    // of it is still named with its workspace.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNodes(
        widget, { QStringLiteral("servers"), QStringLiteral("box") }));
    const QString mixed =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(
            widget, RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget));

    EXPECT_TRUE(mixed.contains(QLatin1String("box")));
    EXPECT_TRUE(mixed.contains(QLatin1String("servers (field)")));
    EXPECT_FALSE(mixed.contains(QLatin1String("office")));
}

//--------------------------------------------------------------------------------------------------
// The global reset stages everything it used to split between "at once" and "with Apply":
// the flags it turns on and the removals of the explicit assignments of its hosts, in one
// draft, sent by one Apply - the flags first. The question names the folders with their
// workspace.
TEST(RouterProfilesWidgetTest, TheGlobalResetStagesTheFlagsAndTheRemovals)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "101", false)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 7;
    workspace.name = "field";

    RouterGroup folder = folderRecord(9, 7, 0, "servers");
    folder.inheritance = 2; // the folder has a flag to turn

    RouterHost host;
    host.host_id = 101;
    host.display_name = "root-box";
    host.memberships.append(QPair<qint64, qint64>(7, 0));
    host.workspace_inheritance.insert(7, 2); // the host has a flag to turn

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { folder });

    ASSERT_TRUE(
        RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("field")));

    const QList<QJsonObject> nodes =
        RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget);
    ASSERT_EQ(nodes.size(), 1);

    // The question: the folder with its workspace, the host by its label, and the profile
    // the removals take away.
    const QString question =
        RouterProfilesWidgetTestPeer::globalResetQuestion(widget, nodes);
    EXPECT_TRUE(question.contains(QLatin1String("Enable inheritance in field")));
    EXPECT_TRUE(question.contains(QLatin1String("servers (field)")));
    EXPECT_TRUE(question.contains(QLatin1String("root-box")));
    EXPECT_TRUE(question.contains(QLatin1String("office")));

    RouterProfilesWidgetTestPeer::stageGlobalReset(widget, nodes);

    // Two flags and one removal - all of them in one draft, one button sends them.
    const QList<RouterProfileDraft::Entry> staged =
        RouterProfilesWidgetTestPeer::draftEntries(widget);
    ASSERT_EQ(staged.size(), 3);

    QAbstractButton* apply = widget.findChild<QAbstractButton*>(QStringLiteral("button_apply"));
    ASSERT_NE(apply, nullptr);
    EXPECT_EQ(apply->property("text").toString(), QStringLiteral("Apply (3)"));

    // And in the sending order: the flags before the assignments they decide about - the
    // folder's first, "enabled" (it has no auto of its own), the host's after it, "auto" -
    // the default inheritance the reset gives it back.
    const QList<RouterProfileDraft::Entry> ordered =
        RouterProfilesWidgetTestPeer::orderedDraftEntries(widget);
    ASSERT_EQ(ordered.size(), 3);
    EXPECT_EQ(ordered.at(0).operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(ordered.at(0).scope, QLatin1String("space"));
    EXPECT_EQ(ordered.at(0).inheritance_state, QStringLiteral("enabled"));
    EXPECT_EQ(ordered.at(1).operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(ordered.at(1).scope, QLatin1String("host"));
    EXPECT_EQ(ordered.at(1).inheritance_state, QStringLiteral("auto"));
    EXPECT_EQ(ordered.at(2).operation, RouterProfileDraft::Operation::UNASSIGN);
    EXPECT_EQ(ordered.at(2).scope_id, QStringLiteral("101"));
}

//--------------------------------------------------------------------------------------------------
// The journal refreshes itself only while the section reads itself as shown: hideEvent takes
// the flag down on every hide, and the show has to bring it back - otherwise the timer keeps
// ticking into a guard that returns at once and the section never refreshes again until it
// is reopened from the sidebar by hand.
TEST(RouterProfilesWidgetTest, ShowEventBringsTheJournalRefreshBack)
{
    RouterProfilesWidget widget;

    // The section starts out hidden: the first thing that shows it is showRouter().
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::isShown(widget));

    RouterProfilesWidgetTestPeer::sendHideEvent(widget);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::isShown(widget));

    RouterProfilesWidgetTestPeer::sendShowEvent(widget);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::isShown(widget));

    // Another tab, another item of the sidebar - the hide takes it down, the show puts it
    // back, as many times as the user switches around.
    RouterProfilesWidgetTestPeer::sendHideEvent(widget);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::isShown(widget));

    RouterProfilesWidgetTestPeer::sendShowEvent(widget);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::isShown(widget));
}

//--------------------------------------------------------------------------------------------------
// The confirmation of Apply reads by the kind of profile the change is about: credentials
// first, host settings after them, and the flags of the inheritance - which are about no
// profile at all - in their own section, which a draft without flags does not show. An empty
// section is not drawn at all.
TEST(RouterProfilesWidgetTest, ApplyDialogGroupsTheLinesByProfileKind)
{
    RouterProfileDraft::Entry credentials;
    credentials.operation = RouterProfileDraft::Operation::ASSIGN;
    credentials.profile_id = "p1";
    credentials.profile_name = "office";
    credentials.profile_kind = "credentials";
    credentials.scope = "host";
    credentials.scope_id = "42";
    credentials.target_label = "box";

    RouterProfileDraft::Entry settings = credentials;
    settings.profile_id = "p2";
    settings.profile_name = "servers";
    settings.profile_kind = "host_config";

    RouterProfileDraft::Entry flag;
    flag.operation = RouterProfileDraft::Operation::SET_INHERITANCE;
    flag.scope = "space";
    flag.scope_id = "11";
    flag.workspace_id = 1;
    flag.inheritance_state = "disabled";
    flag.target_label = "servers";

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");
    context.profile_names.insert("p2", "servers");
    context.profile_kinds.insert("p2", "host_config");
    context.scope_hosts.insert("host:42", { "box" });
    context.scope_labels.insert("workspace:1", "field");

    RouterProfileApplyDialog dialog({ credentials, settings, flag }, context);

    const QList<QLabel*> headings = dialog.findChildren<QLabel*>();
    ASSERT_EQ(headings.size(), 3);
    EXPECT_EQ(headings.at(0)->text(), QStringLiteral("Credentials assignment"));
    EXPECT_EQ(headings.at(1)->text(), QStringLiteral("Settings assignment"));
    EXPECT_EQ(headings.at(2)->text(), QStringLiteral("Inheritance"));

    const QList<QListWidget*> lists = dialog.findChildren<QListWidget*>();
    ASSERT_EQ(lists.size(), 3);

    // The assignment of a credentials profile lands in the first section, alone.
    ASSERT_EQ(lists.at(0)->count(), 1);
    EXPECT_TRUE(lists.at(0)->item(0)->text().contains(QLatin1String("office")));

    // The assignment of a host settings profile lands in the second one with the line about
    // its payload - both lines of one change, in one section.
    ASSERT_EQ(lists.at(1)->count(), 2);
    EXPECT_TRUE(lists.at(1)->item(0)->text().contains(QLatin1String("servers")));

    // The flag, with the folder named by its workspace.
    ASSERT_EQ(lists.at(2)->count(), 1);
    EXPECT_EQ(lists.at(2)->item(0)->text(),
              QStringLiteral("Disable inheritance: folder servers (workspace field)"));
}

//--------------------------------------------------------------------------------------------------
// The rule from the stand, in the tree: a folder with the inheritance off shows its own default
// profiles only, without a mark - they are what it keeps passing to its hosts; the ones from
// above are cut and gone from the row entirely, and a folder without defaults of its own shows
// a dash. The hosts under the folder take the default of the folder and not the one of the
// workspace - also with the legacy "enabled" flag, which reads as auto now - and carry no mark
// of their own: the refusal is the folder's. Only the folder row says the inheritance is off.
TEST(RouterProfilesWidgetTest, ADisabledFolderRowShowsItsOwnDefaultsAndKeepsThemFlowing)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-test", "credentials", "test"),
        profileRecord("cred-admin", "credentials", "admin")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-test", "space", "11", true),
        assignmentRow("cred-admin", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    RouterGroup folder = folderRecord(11, 1, 0, "servers");
    folder.inheritance = 2;

    // A folder with no defaults of its own: its row shows only what the cut takes away.
    RouterGroup empty = folderRecord(12, 1, 0, "empty");
    empty.inheritance = 2;

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    // The host of the repro: the legacy "enabled" flag, which reads as auto now.
    RouterHost legacy = host;
    legacy.host_id = 43;
    legacy.display_name = "legacy-box";
    legacy.workspace_inheritance.insert(1, 1);

    RouterProfilesWidgetTestPeer::setState(
        widget, profiles, assignments, { workspace }, { host, legacy }, "cred-test",
        { folder, empty });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    // The folder keeps its own default without a mark - it is not inherited - and the
    // workspace default above it is cut and gone from the row; the mark of the stopped
    // inheritance stays on its name. The mask reads the cut workspace and the folder that
    // keeps passing its own defaults: "-*".
    QTreeWidgetItem* folder_item = itemAt(tree, { 0 });
    ASSERT_NE(folder_item, nullptr);
    EXPECT_EQ(folder_item->text(0), QStringLiteral("servers (no inheritance)"));
    EXPECT_EQ(folder_item->text(1), QStringLiteral("-* test"));
    EXPECT_TRUE(folder_item->toolTip(1).contains(QLatin1String("not passed to the hosts above")));

    // The folder without defaults of its own: the cut ones are gone, not shown; the mask
    // stands in for the dash and reads as the cut workspace with the folder's own level:
    // "-*".
    QTreeWidgetItem* empty_item = itemAt(tree, { 1 });
    ASSERT_NE(empty_item, nullptr);
    EXPECT_EQ(empty_item->text(0), QStringLiteral("empty (no inheritance)"));
    EXPECT_EQ(empty_item->text(1), QStringLiteral("-*"));

    // The host of the folder takes the default of the folder and not the one of the
    // workspace above it - the cut is at the folder. The host carries no mark of its own:
    // the refusal is the folder's. The mask reads as the cut workspace and the folder that
    // keeps supplying its own defaults: "-*".
    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(0), QStringLiteral("box"));
    EXPECT_EQ(host_item->text(1), QStringLiteral("-* test"));

    // The legacy "enabled" host reads as auto: the workspace default does not come down
    // through the disabled folder for it either, and it carries no mark of its own.
    QTreeWidgetItem* legacy_item = itemAt(tree, { 0, 1 });
    ASSERT_NE(legacy_item, nullptr);
    EXPECT_EQ(legacy_item->text(0), QStringLiteral("legacy-box"));
    EXPECT_EQ(legacy_item->text(1), QStringLiteral("-* test"));
}

//--------------------------------------------------------------------------------------------------
// The personal state of a host made visible under the new rule: the legacy "enabled" (1)
// carries no mark of its own any more - it reads as auto, the default inheritance, and there
// is nothing to explain. A host in auto carries no mark, one that turned it off carries the
// refusal mark, as before.
TEST(RouterProfilesWidgetTest, ThePersonalEnabledStateIsNoLongerMarkedInTheTree)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = { profileRecord("cred-test", "credentials", "test") };
    const QJsonArray assignments = { assignmentRow("cred-test", "space", "11", true) };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    const auto label_of = [&](qint64 state)
    {
        RouterHost record = host;
        record.workspace_inheritance.insert(1, state);

        RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace },
                                               { record }, QStringLiteral("cred-test"),
                                               { folder });

        QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
        if (!tree)
            return QString();

        QTreeWidgetItem* item = itemAt(tree, { 0, 0 });
        return item ? item->text(0) : QString();
    };

    // The legacy "enabled": no mark - it reads as auto, the folders decide for it.
    EXPECT_EQ(label_of(1), QStringLiteral("box"));

    // Auto: no mark - the folders decide and there is nothing to explain.
    EXPECT_EQ(label_of(0), QStringLiteral("box"));

    // The personal refusal keeps the mark it has always had.
    EXPECT_EQ(label_of(2), QStringLiteral("box (no inheritance)"));
}

//--------------------------------------------------------------------------------------------------
// The personal choice taken back - the work the Enable button does now, the menu item it
// replaced gone: a host that turned the inheritance off goes to auto, the flag carries the
// word the router's command reads, and the node reads as auto again.
TEST(RouterProfilesWidgetTest, TheEnableToggleTakesThePersonalChoiceBackToAuto)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));
    host.workspace_inheritance.insert(1, 2);

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), { workspace },
                                           { host }, QString(), { folder });

    const QJsonObject host_node = hostNode(QStringLiteral("42"), 1, 11);

    // The choice staged back to auto through the Enable toggle the buttons and the menu run:
    // the flag carries the word the router's command reads, and the node reads as auto again.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("box (no inheritance)")));
    RouterProfilesWidgetTestPeer::toggleInheritanceForSelection(widget, true);

    const QList<RouterProfileDraft::Entry> staged =
        RouterProfilesWidgetTestPeer::draftEntries(widget);
    ASSERT_EQ(staged.size(), 1);
    EXPECT_EQ(staged.constFirst().operation, RouterProfileDraft::Operation::SET_INHERITANCE);
    EXPECT_EQ(staged.constFirst().inheritance_state, QStringLiteral("auto"));

    const QJsonObject params = RouterProfileDraft::paramsOf(staged.constFirst());
    EXPECT_EQ(params.value("state").toString(), QStringLiteral("auto"));
    EXPECT_EQ(params.value("host_id").toString(), QStringLiteral("42"));
    EXPECT_EQ(params.value("workspace_id").toInteger(), 1);

    EXPECT_EQ(RouterProfilesWidgetTestPeer::effectiveInheritanceState(widget, host_node), 0);
}

//--------------------------------------------------------------------------------------------------
// The freeze in the column: an applied profile the resolution no longer lists - the inheritance
// was turned off under it - is still named in the host column, without a mark of its own, with
// a tooltip that says it stays on the host without updates. The effective ones are named the
// same way, the kind filter holds, the row of another host is not this host's, and a staged
// flag does not take the frozen name away before Apply - the journal is the state the router
// holds.
TEST(RouterProfilesWidgetTest, AFrozenProfileKeepsItsNameInTheHostColumn)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-admin", "credentials", "admin"),
        profileRecord("cfg-office", "host_config", "office")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-admin", "workspace", "1", true),
        assignmentRow("cfg-office", "workspace", "1", true)
    };

    const QJsonArray apply = {
        QJsonObject{ { "host_id", "42" }, { "profile_id", "cred-admin" },
                     { "state", "applied" }, { "version", 1 } },
        QJsonObject{ { "host_id", "42" }, { "profile_id", "cfg-office" },
                     { "state", "applied" }, { "version", 1 } },
        QJsonObject{ { "host_id", "43" }, { "profile_id", "cred-admin" },
                     { "state", "applied" }, { "version", 1 } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    RouterGroup folder = folderRecord(11, 1, 0, "servers");
    folder.inheritance = 2; // The folder stopped the inheritance: the cut is above its hosts.

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-admin", { folder }, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);

    // The workspace defaults are refused (the folder is the cut), but the journal says the host
    // still carries them: both are named without a mark of their own (they are not own
    // assignments), and the tooltip says they are frozen. The mask reads as the cut workspace
    // and the folder that keeps supplying its defaults: "-*".
    EXPECT_EQ(host_item->text(1), QStringLiteral("-* admin"));
    EXPECT_EQ(host_item->text(2), QStringLiteral("-* office"));
    EXPECT_TRUE(host_item->toolTip(1).contains(
        QLatin1String("stays on the host without updates")));
    EXPECT_TRUE(host_item->toolTip(2).contains(
        QLatin1String("stays on the host without updates")));

    // The staged flag reads the same way before Apply: the host in auto takes the default,
    // and staging the refusal for it leaves the frozen name in the column - the journal row is
    // what the router holds, the flag only stages what comes next.
    RouterGroup open_folder = folderRecord(11, 1, 0, "servers");

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-admin", { open_folder }, apply);
    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("** admin"));

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("box")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(widget, QStringLiteral("disabled"));

    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("-- admin"));
}

//--------------------------------------------------------------------------------------------------
// The bug from the stand: a default taken off the workspace with the draft (the staged
// UNASSIGN) must leave the host column at once. The journal row of the router is still
// "applied", but after Apply the router removes the profile - the default is not reachable
// any more - so showing it as frozen would promise what is about to go: the freeze is shown
// only while the profile is reachable as a default when the flags are ignored, over the
// current assignments the draft is already overlaid on. A default a disabled folder cuts
// above the host is the other side: the flags are what the freeze looks past, the profile is
// still reachable and stays frozen, as it has always been.
TEST(RouterProfilesWidgetTest, AStagedUnassignOfADefaultLeavesTheHostColumnAtOnce)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-test", "credentials", "test"),
        profileRecord("cred-admin", "credentials", "admin")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-test", "workspace", "1", true),
        assignmentRow("cred-admin", "workspace", "1", true)
    };

    const QJsonArray apply = {
        QJsonObject{ { "host_id", "42" }, { "profile_id", "cred-admin" },
                     { "state", "applied" }, { "version", 1 } },
        QJsonObject{ { "host_id", "42" }, { "profile_id", "cred-test" },
                     { "state", "applied" }, { "version", 1 } }
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-test", { folder }, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    // Both defaults in effect and both carried by the journal: the column shows them without
    // marks of their own - nothing is frozen while everything is in effect. The mask of the
    // host in the enabled folder reads as two stars.
    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("** admin, test"));

    // The default taken off the workspace with the draft - the staged UNASSIGN.
    const QJsonObject workspace_node =
        QJsonObject{ { "node", "workspace" }, { "workspace_id", 1 } };
    RouterProfilesWidgetTestPeer::unassignNode(widget, workspace_node);

    // The host column drops it at once - the journal row is still applied, but the default is
    // not reachable over the current assignments any more, so it is not frozen. The workspace
    // row shows the same: the tree reads the draft before Apply.
    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("** admin"));
    EXPECT_EQ(itemAt(tree, {})->text(1), QStringLiteral("admin"));

    // After Apply the router takes the profile off: its journal row is no longer applied and
    // the column keeps not showing it - the removal went through, nothing is promised back.
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles, assignments, { workspace }, { host }, "cred-test", { folder },
        QJsonArray{
            QJsonObject{ { "host_id", "42" }, { "profile_id", "cred-admin" },
                         { "state", "applied" }, { "version", 1 } },
            QJsonObject{ { "host_id", "42" }, { "profile_id", "cred-test" },
                         { "state", "unapply" }, { "version", 2 } } });

    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("** admin"));

    // The other side of the rule: a folder with the inheritance off cuts the workspace
    // defaults above it, but the flags are what the freeze looks past - both applied defaults
    // stay frozen, as they have always been. The mask of the host under the disabled folder
    // reads as "-*".
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    RouterGroup disabled = folder;
    disabled.inheritance = 2;
    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-test", { disabled }, apply);

    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), QStringLiteral("-* admin, test"));
}

//--------------------------------------------------------------------------------------------------
// The mask of a host at the root of a workspace reads as a single sign - the workspace is the
// only level there is. The host takes the defaults of the workspace ("*"), the host that turned
// the inheritance of the workspace off takes none of them ("-") and keeps its own assignment
// behind the sign, and a host the router reports no membership for is in no workspace chain
// either - the level is not inherited, and the sign reads as the cut it is. An empty column
// shows the mask in place of the dash.
TEST(RouterProfilesWidgetTest, TheRootHostMaskReadsTheWorkspaceLevel)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office"),
        profileRecord("cred-test", "credentials", "test")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "workspace", "1", true),
        assignmentRow("cred-test", "host", "2", false)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    // The host at the root of the workspace: the membership of the root - the workspace and no
    // folder. It takes the default of the workspace by inheritance.
    RouterHost root_host;
    root_host.host_id = 1;
    root_host.workspace_id = 1;
    root_host.memberships.append(QPair<qint64, qint64>(1, 0));
    root_host.display_name = "root-box";

    // The host that turned the inheritance of the workspace off: the default above it is cut,
    // its own assignment by name stays.
    RouterHost refused_host;
    refused_host.host_id = 2;
    refused_host.workspace_id = 1;
    refused_host.memberships.append(QPair<qint64, qint64>(1, 0));
    refused_host.workspace_inheritance.insert(1, 2);
    refused_host.display_name = "refused-box";

    // The host with no membership at all: the router reports no workspace chain for it, so
    // the workspace level is not inherited either.
    RouterHost stranger;
    stranger.host_id = 3;
    stranger.workspace_id = 1;
    stranger.display_name = "stranger";

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace },
                                           { root_host, refused_host, stranger }, "cred-office");

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 1);

    QTreeWidgetItem* workspace_item = tree->topLevelItem(0);
    ASSERT_NE(workspace_item, nullptr);
    // The workspace row itself is unchanged: its defaults stand unmarked, the empty column of
    // the second kind keeps its dash - the mask stands on the host rows alone.
    EXPECT_EQ(workspace_item->text(1), QStringLiteral("office"));
    EXPECT_EQ(workspace_item->text(2), QStringLiteral("—"));

    ASSERT_EQ(workspace_item->childCount(), 3);

    QTreeWidgetItem* root_item = workspace_item->child(0);
    ASSERT_NE(root_item, nullptr);
    EXPECT_EQ(root_item->text(0), QStringLiteral("root-box"));
    EXPECT_EQ(root_item->text(1), QStringLiteral("* office"));
    // The host_config column holds no profiles of its kind: the mask stands in for the dash.
    EXPECT_EQ(root_item->text(2), QStringLiteral("*"));

    QTreeWidgetItem* refused_item = workspace_item->child(1);
    ASSERT_NE(refused_item, nullptr);
    EXPECT_EQ(refused_item->text(0), QStringLiteral("refused-box (no inheritance)"));
    EXPECT_EQ(refused_item->text(1), QStringLiteral("- test"));
    EXPECT_EQ(refused_item->text(2), QStringLiteral("-"));

    QTreeWidgetItem* stranger_item = workspace_item->child(2);
    ASSERT_NE(stranger_item, nullptr);
    EXPECT_EQ(stranger_item->text(0), QStringLiteral("stranger"));
    EXPECT_EQ(stranger_item->text(1), QStringLiteral("-"));
    EXPECT_EQ(stranger_item->text(2), QStringLiteral("-"));
}

//--------------------------------------------------------------------------------------------------
// The mask of a host under a folder whose parent turned the inheritance off: the cut stands at
// the disabled folder - the workspace and every folder above it are refused - while the folder
// of the host itself keeps passing its own defaults down, and so does the default of the
// disabled folder above it (the cut is above it, its own defaults keep flowing). The mask
// reads as "-**": the workspace is cut, both folders of the chain still supply the host. The
// row of the folder itself under the cut reads as its hosts do: the workspace default is gone
// from it too, the default of the disabled folder above keeps coming.
TEST(RouterProfilesWidgetTest, ADisabledFolderAboveCutsTheWorkspaceOfTheHostsInside)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office"),
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cfg-servers", "host_config", "servers")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "space", "11", true),
        assignmentRow("cred-branch", "workspace", "1", true),
        assignmentRow("cfg-servers", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    // The cut stands at the outer folder: the workspace and the folders over it are refused.
    RouterGroup outer = folderRecord(11, 1, 0, "root-folder");
    outer.inheritance = 2;

    // The inner folder is enabled, under the cut: its own defaults keep flowing down.
    RouterGroup inner = folderRecord(12, 1, 11, "inner-folder");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 12));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { outer, inner });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    // The disabled folder keeps its own default unmarked - it is what it passes down.
    QTreeWidgetItem* outer_item = itemAt(tree, { 0 });
    ASSERT_NE(outer_item, nullptr);
    EXPECT_EQ(outer_item->text(0), QStringLiteral("root-folder (no inheritance)"));
    EXPECT_EQ(outer_item->text(1), QStringLiteral("-* office"));

    // The inner folder under the cut reads as the hosts inside it do: the workspace default
    // is gone from its row too - the disabled folder above it cut it - while the default of
    // the disabled folder itself keeps coming down. The mask says the same thing.
    QTreeWidgetItem* inner_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(inner_item, nullptr);
    EXPECT_EQ(inner_item->text(0), QStringLiteral("inner-folder"));
    EXPECT_EQ(inner_item->text(1), QStringLiteral("-** office"));
    EXPECT_EQ(inner_item->text(2), QStringLiteral("-**"));

    // The host under the inner folder: the workspace defaults are cut at the disabled folder,
    // but the default of the disabled folder above it - and anything the inner folder would
    // add - reach it. The mask reads as "-**": the workspace is cut, both folders supply.
    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(0), QStringLiteral("box"));
    EXPECT_EQ(host_item->text(1), QStringLiteral("-** office"));
    // The host_config column: the workspace default of that kind is cut and nothing of the
    // kind is left - the mask stands in for the dash.
    EXPECT_EQ(host_item->text(2), QStringLiteral("-**"));
}

//--------------------------------------------------------------------------------------------------
// The mask counts every nesting of the folders: a host under two folders of one chain carries
// three signs - the workspace and both folders. A flag staged in the draft reads here before
// Apply: the Disable staged for the folder of the host cuts the workspace and the folder above
// it while the folder itself keeps supplying its own defaults ("--*"), and the Disable staged
// for the host cuts every level with it ("---"). The empty column of such a row shows the mask
// alone - the dash of an empty list would read as a profile of its own.
TEST(RouterProfilesWidgetTest, ANestedChainOfFoldersCountsEveryLevelInTheMask)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = {
        profileRecord("cred-office", "credentials", "office"),
        profileRecord("cred-branch", "credentials", "branch"),
        profileRecord("cfg-servers", "host_config", "servers")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-office", "host", "42", false),
        assignmentRow("cred-branch", "space", "12", true),
        assignmentRow("cfg-servers", "workspace", "1", true)
    };

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    RouterGroup outer = folderRecord(11, 1, 0, "root-folder");
    RouterGroup inner = folderRecord(12, 1, 11, "inner-folder");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 12));

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { workspace }, { host },
                                           "cred-office", { outer, inner });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);

    // All three levels supplied: the mask reads as three stars in front of the assignment and
    // the default of the folder, and in front of the workspace default of the other column.
    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(0), QStringLiteral("box"));
    EXPECT_EQ(host_item->text(1), QStringLiteral("*** office, branch"));
    EXPECT_EQ(host_item->text(2), QStringLiteral("*** servers"));

    // The Disable staged for the folder of the host - through the staging half of the toggle,
    // the question of which is modal and cannot be answered in a test.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("inner-folder")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(widget,
                                                               QStringLiteral("disabled"));
    ASSERT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 1);

    // The staged folder flag already reads in the mask: the workspace and the folder above
    // the cut are refused, the folder itself keeps supplying its own defaults - the
    // assignment and the folder default stay, the workspace default is gone. The empty
    // host_config column shows the mask alone.
    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    host_item = itemAt(tree, { 0, 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(0), QStringLiteral("box"));
    EXPECT_EQ(host_item->text(1), QStringLiteral("--* office, branch"));
    EXPECT_EQ(host_item->text(2), QStringLiteral("--*"));

    // The Disable staged for the host itself: every level is cut with it, the own assignment
    // stays - three minuses in front of it, three minuses alone in the empty column. The
    // folder flag stays staged as well; the refusal of the host takes the whole chain with it
    // whatever the folders say.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(
        widget, QStringLiteral("box")));
    RouterProfilesWidgetTestPeer::stageInheritanceForSelection(widget,
                                                               QStringLiteral("disabled"));
    ASSERT_EQ(RouterProfilesWidgetTestPeer::draftEntries(widget).size(), 2);

    tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    host_item = itemAt(tree, { 0, 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(0), QStringLiteral("box (no inheritance)"));
    EXPECT_EQ(host_item->text(1), QStringLiteral("--- office"));
    EXPECT_EQ(host_item->text(2), QStringLiteral("---"));
}

//--------------------------------------------------------------------------------------------------
// A host of several spaces reads the mask per row: every row is a membership of its own, and
// the signs follow the workspace and the folder of that row. The same host stands under two
// spaces with two different masks - the row in the folder takes both levels, the row at the
// root of the other space reads as the cut, because the host turned the inheritance there off.
// The own assignment of the host stands behind the mask of every row: it belongs to the host,
// not to the place it is shown at. The lists behind the masks are the host's whole lists -
// the resolution walks every membership of the host at once - so the fixture gives the host
// nothing to inherit and the per-row mask is the whole story the rows tell.
TEST(RouterProfilesWidgetTest, TheMaskFollowsTheRowOfAHostInSeveralSpaces)
{
    RouterProfilesWidget widget;

    const QJsonArray profiles = { profileRecord("cred-test", "credentials", "test") };

    const QJsonArray assignments = { assignmentRow("cred-test", "host", "42", false) };

    RouterWorkspace first;
    first.entry_id = 1;
    first.name = "field";

    RouterWorkspace second;
    second.entry_id = 2;
    second.name = "office";

    RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));
    host.memberships.append(QPair<qint64, qint64>(2, 0));
    // The refusal is the host's, and it is per workspace: the second space reads as the cut,
    // the first one stays as it is.
    host.workspace_inheritance.insert(2, 2);

    RouterProfilesWidgetTestPeer::setState(widget, profiles, assignments, { first, second },
                                           { host }, "cred-test", { folder });

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_assignments"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);

    // The row under the folder of the first space: both levels still supply the host - "**" -
    // in front of the own assignment.
    QTreeWidgetItem* first_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(first_item, nullptr);
    EXPECT_EQ(first_item->text(0), QStringLiteral("box"));
    EXPECT_EQ(first_item->text(1), QStringLiteral("** test"));

    // The row at the root of the second space: the host turned the inheritance of that
    // workspace off - the single sign reads as the cut, the own assignment stays behind it,
    // and the row carries the refusal mark of its own. The same host, the same rebuild, a
    // different mask: the row is read on its own.
    QTreeWidgetItem* second_item = tree->topLevelItem(1)->child(0);
    ASSERT_NE(second_item, nullptr);
    EXPECT_EQ(second_item->text(0), QStringLiteral("box (no inheritance)"));
    EXPECT_EQ(second_item->text(1), QStringLiteral("- test"));
}

//--------------------------------------------------------------------------------------------------
// The confirmation of the Disable says what stays: the profiles already applied stay on the
// hosts without updates - the freeze is part of the word the user answers. All three variants
// carry it: a folder alone, a host alone, and a mixed selection.
TEST(RouterProfilesWidgetTest, TheDisableConfirmationMentionsTheAppliedProfiles)
{
    RouterProfilesWidget widget;

    RouterWorkspace workspace;
    workspace.entry_id = 1;
    workspace.name = "field";

    const RouterGroup folder = folderRecord(11, 1, 0, "servers");

    RouterHost host;
    host.host_id = 42;
    host.display_name = "box";
    host.memberships.append(QPair<qint64, qint64>(1, 11));

    RouterProfilesWidgetTestPeer::setState(widget, QJsonArray(), QJsonArray(), { workspace },
                                           { host }, QString(), { folder });

    // A folder alone: the hosts of it keep the profiles already applied.
    ASSERT_TRUE(
        RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("servers")));
    const QString folder_question =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(
            widget, RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget));
    EXPECT_TRUE(folder_question.contains(QLatin1String("already applied stay on the hosts")));

    // A host alone - the word is for the host, singular.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(widget, QStringLiteral("box")));
    const QString host_question =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(
            widget, RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget));
    EXPECT_TRUE(host_question.contains(QLatin1String("already applied stay on the host ")));

    // A mixed selection goes through the general wording.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNodes(
        widget, { QStringLiteral("servers"), QStringLiteral("box") }));
    const QString mixed_question =
        RouterProfilesWidgetTestPeer::disableInheritanceQuestion(
            widget, RouterProfilesWidgetTestPeer::selectedAssignmentNodes(widget));
    EXPECT_TRUE(mixed_question.contains(QLatin1String("already applied stay on the hosts")));
}
