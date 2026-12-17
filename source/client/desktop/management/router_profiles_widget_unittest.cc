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
#include <QHeaderView>
#include <QHideEvent>
#include <QInputDialog>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSize>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>

#include <functional>

#include <gtest/gtest.h>

#include "client/desktop/management/router_profile_edit_dialog.h"
#include "client/desktop/management/router_profile_draft.h"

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

    static QList<RouterProfileDraft::Entry> draftEntries(RouterProfilesWidget& widget)
    {
        return widget.draft_.entries();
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

    // The stored state of a node, the refusal the resolution reads, and the requests the
    // toggle of the inheritance sends.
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

    static QList<QPair<std::string, QJsonObject>> inheritanceRequestsForNodes(
        const RouterProfilesWidget& widget, const QList<QJsonObject>& nodes, bool enabled)
    {
        return widget.inheritanceRequestsForNodes(nodes, enabled);
    }
};

//--------------------------------------------------------------------------------------------------
// The assignments tree: three manually resizable columns under Hosts/User Profiles/Host
// Settings Profiles, equal at the first show, and the section opens narrower than it used to -
// the left panel of the splitter is the smaller share. A saved header state (user-resized
// widths) is restored as it stands, not re-equalized.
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

    // First show with no saved state: the three columns are equal.
    const int first_width = header->sectionSize(0);
    EXPECT_GT(first_width, 0);
    EXPECT_NEAR(header->sectionSize(1), first_width, 2);
    EXPECT_NEAR(header->sectionSize(2), first_width, 2);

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
// The workspace node carries a default like a folder does: the two columns name the workspace
// defaults by kind - and a host at the root of the workspace takes them over by inheritance,
// marked with "*" and with the tooltip naming the workspace they come from.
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
    EXPECT_EQ(host_item->text(1), "*office");
    EXPECT_EQ(host_item->text(2), "*servers");
    EXPECT_TRUE(host_item->toolTip(0).contains(QLatin1String("default profiles of the workspace")));
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from workspace \"field\"")));
    EXPECT_TRUE(host_item->toolTip(2).contains(QLatin1String("from workspace \"field\"")));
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

    const QJsonArray apply = {
        QJsonObject{ { "host_id", "101" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "detail", "{}" },
                     { "version", 3 },
                     { "last_attempt", 0 } },
        QJsonObject{ { "host_id", "555" },
                     { "profile_id", "p1" },
                     { "state", "pending" },
                     { "detail", "{}" },
                     { "version", 1 },
                     { "last_attempt", 0 } }
    };

    RouterProfilesWidgetTestPeer::setState(widget, {}, {}, {}, { known }, QString(), {}, apply);

    QTreeWidget* tree = widget.findChild<QTreeWidget*>(QStringLiteral("tree_apply"));
    ASSERT_NE(tree, nullptr);
    ASSERT_EQ(tree->topLevelItemCount(), 2);

    // The label, the id in parentheses - and a bare id when there is no host to name.
    EXPECT_EQ(tree->topLevelItem(0)->text(0), QStringLiteral("root-box (101)"));
    EXPECT_EQ(tree->topLevelItem(1)->text(0), QStringLiteral("555"));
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
// The columns name what a node actually takes, by inheritance: a host in a chain of folders
// takes the default of the nearest folder first, then of the folders above it, then of its
// workspace - every inherited name marked with "*" and the tooltip naming the folder it comes
// over from. The folder columns agree: a folder takes what its hosts would, its own default
// first.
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
    // the workspace - all of them inherited, all of them marked.
    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), "*field, *branch, *office");
    EXPECT_EQ(host_item->text(2), "*servers");
    EXPECT_TRUE(host_item->toolTip(1).contains(
        QLatin1String("from folder \"field / root / leaf\"")));
    EXPECT_TRUE(host_item->toolTip(2).contains(QLatin1String("from workspace \"field\"")));

    // The inner folder: its own default unmarked, the ones above it and the workspace marked.
    QTreeWidgetItem* inner_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(inner_item, nullptr);
    EXPECT_EQ(inner_item->text(1), "field, *branch, *office");

    // The outer folder: its own default and the workspace, the inner folder's out of reach.
    QTreeWidgetItem* outer_item = itemAt(tree, { 0 });
    ASSERT_NE(outer_item, nullptr);
    EXPECT_EQ(outer_item->text(1), "branch, *office");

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
    EXPECT_EQ(host_item->text(1), "office, *branch, *field");
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("office\n")));
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from folder \"field / servers\"")));
    EXPECT_TRUE(host_item->toolTip(1).contains(QLatin1String("from workspace \"field\"")));
}

//--------------------------------------------------------------------------------------------------
// The inheritance a host turned off, and the one a disabled folder stops: the defaults of the
// place are taken from nowhere - the columns of the host name only what it is assigned by
// name, the host and the folder both carry the mark, and the columns of the stopped folder
// stay empty.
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
    EXPECT_EQ(host_item->text(1), "office");
    EXPECT_EQ(host_item->text(2), QStringLiteral("—"));
    EXPECT_EQ(host_item->text(0), QStringLiteral("box (no inheritance)"));

    // The folder itself keeps its place: the refusal is the host's, it reaches nobody else.
    QTreeWidgetItem* folder_item = itemAt(tree, { 0 });
    ASSERT_NE(folder_item, nullptr);
    EXPECT_EQ(folder_item->text(0), QStringLiteral("servers"));
}

//--------------------------------------------------------------------------------------------------
// A folder with the inheritance off stops the defaults for its hosts: its label carries the
// mark, its columns are empty, and the hosts under it show the mark and take their explicit
// assignments only.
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
    EXPECT_EQ(host_item->text(0), QStringLiteral("box (no inheritance)"));
    EXPECT_EQ(host_item->text(1), "office");
    EXPECT_EQ(host_item->text(2), QStringLiteral("—"));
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
    ASSERT_EQ(itemAt(tree, { 0 })->text(1), QStringLiteral("—"));
    ASSERT_EQ(itemAt(tree, { 0, 0 })->text(1), QStringLiteral("—"));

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
    EXPECT_EQ(folder_item->text(1), "office");

    QTreeWidgetItem* host_item = itemAt(tree, { 0, 0 });
    ASSERT_NE(host_item, nullptr);
    EXPECT_EQ(host_item->text(1), "*office");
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

    const QString question = RouterProfilesWidgetTestPeer::resetToInheritedText(widget,
                                                                                "42");
    EXPECT_TRUE(question.contains(QLatin1String("box")));
    EXPECT_TRUE(question.contains(QLatin1String("office")));
    EXPECT_TRUE(question.contains(QLatin1String("from folder \"field / servers\"")));

    // Staging the reset takes the explicit assignment out, so there is nothing left to reset.
    RouterProfilesWidgetTestPeer::stageResetToInherited(widget, node);
    EXPECT_FALSE(RouterProfilesWidgetTestPeer::canResetToInherited(widget, node));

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

    // A host without a choice of its own under a disabled folder is refused as well.
    RouterHost automatic = host;
    automatic.workspace_inheritance.clear();
    RouterGroup disabled = folder;
    disabled.inheritance = 2;
    RouterProfilesWidgetTestPeer::setState(widget, {}, QJsonArray(), { workspace },
                                           { automatic }, QString(), { disabled });

    const QJsonObject auto_node = hostNode(QStringLiteral("42"), 1, 11);
    EXPECT_EQ(RouterProfilesWidgetTestPeer::storedInheritanceState(widget, auto_node), 0);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::inheritanceRefusedForNode(widget, auto_node));

    // A folder node answers with the group's own state.
    const QJsonObject group_node = QJsonObject{ { "node", "group" },
                                                { "workspace_id", 1 },
                                                { "group_id", 11 } };
    EXPECT_EQ(RouterProfilesWidgetTestPeer::storedInheritanceState(widget, group_node), 2);
    EXPECT_TRUE(RouterProfilesWidgetTestPeer::inheritanceRefusedForNode(widget, group_node));
}

//--------------------------------------------------------------------------------------------------
// The requests the toggle of the inheritance sends: one per selected host (its node's
// workspace) and one per selected folder, with the state by word. A workspace in the
// selection gives nothing - it has no flag of its own.
TEST(RouterProfilesWidgetTest, TheToggleRequestsNameHostWorkspaceGroupAndState)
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

    const auto requests =
        RouterProfilesWidgetTestPeer::inheritanceRequestsForNodes(widget, nodes, false);
    ASSERT_EQ(requests.size(), 2);

    QSet<QPair<QString, QString>> sent;
    for (const auto& request : requests)
        sent.insert({ QString::fromStdString(request.first),
                      QJsonDocument(request.second).toJson(QJsonDocument::Compact) });

    EXPECT_TRUE(sent.contains({
        QStringLiteral("profile_set_host_inheritance"),
        QStringLiteral("{\"host_id\":\"101\",\"state\":\"disabled\",\"workspace_id\":7}") }));
    EXPECT_TRUE(sent.contains({
        QStringLiteral("profile_set_group_inheritance"),
        QStringLiteral("{\"group_id\":9,\"state\":\"disabled\"}") }));

    const auto enabling =
        RouterProfilesWidgetTestPeer::inheritanceRequestsForNodes(widget, nodes, true);
    ASSERT_EQ(enabling.size(), 2);
    EXPECT_EQ(enabling.constFirst().second.value("state").toString(), QStringLiteral("enabled"));
}

//--------------------------------------------------------------------------------------------------
// The two inheritance buttons: the first is live while any selected host has something to
// turn on, the second also when a host carries an explicit assignment; without hosts both
// stay dark.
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

    // The host back on: the first button has nothing to turn on. The global one still answers,
    // because there is nothing explicit to remove either - the host is empty otherwise.
    RouterHost enabled = host;
    enabled.workspace_inheritance.insert(7, 1); // The host turned the workspace back on.
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, { enabled },
                                           "p1");
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(widget,
                                                                  QStringLiteral("root-box")));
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
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectAssignmentNode(widget,
                                                                  QStringLiteral("root-box")));
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_TRUE(global->isEnabled());

    // No hosts at all: both stay dark.
    RouterProfilesWidgetTestPeer::setState(widget, profiles, {}, { workspace }, {}, "p1");
    EXPECT_FALSE(enable->isEnabled());
    EXPECT_FALSE(global->isEnabled());
}

//--------------------------------------------------------------------------------------------------
// The apply-status table: six manually resizable columns, none of them stretched, equal at
// the first show; a saved header state restores the user's widths and the modes come back
// Interactive.
TEST(RouterProfilesWidgetTest, ApplyTreeColumnsAreInteractiveAndEqual)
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

    // First show with no saved state: the six columns are equal.
    const int first_width = header->sectionSize(0);
    EXPECT_GT(first_width, 0);
    for (int section = 1; section < 6; ++section)
        EXPECT_NEAR(header->sectionSize(section), first_width, 2) << section;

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
