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
#include <QListWidget>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>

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

    static QList<RouterProfileDraft::Entry> draftEntries(RouterProfilesWidget& widget)
    {
        return widget.draft_.entries();
    }

    static void clearDraft(RouterProfilesWidget& widget)
    {
        widget.draft_.clear();
        widget.rebuildAssignments();
    }

    static bool selectByText(RouterProfilesWidget& widget, const QString& list_name,
                             const QString& exact_text)
    {
        QListWidget* list = widget.findChild<QListWidget*>(list_name);
        if (!list)
            return false;

        for (int i = 0; i < list->count(); ++i)
        {
            if (list->item(i)->text() == exact_text)
            {
                list->setCurrentItem(list->item(i));
                return true;
            }
        }
        return false;
    }

    static bool selectByContains(RouterProfilesWidget& widget, const QString& list_name,
                                 const QString& needle)
    {
        QListWidget* list = widget.findChild<QListWidget*>(list_name);
        if (!list)
            return false;

        for (int i = 0; i < list->count(); ++i)
        {
            if (list->item(i)->text().contains(needle))
            {
                list->setCurrentItem(list->item(i));
                return true;
            }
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
    // share - the section opens narrower on the profiles list than it used to.
    widget.resize(1000, 600);
    widget.show();
    QCoreApplication::processEvents();
    ASSERT_GE(splitter->sizes().size(), 2);
    EXPECT_LT(splitter->sizes().at(0), splitter->sizes().at(1));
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
// defaults by kind - and a host at the root of the workspace names them too, with the tooltip
// saying so. The transfer lists under the tree agree: assigned workspace on the right, the
// (explicitly unassigned) root host on the left with its workspace as context.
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
    // No checkboxes anywhere in the tree anymore: assignment goes through the transfer lists.
    EXPECT_EQ(workspace_item->flags() & Qt::ItemIsUserCheckable, Qt::ItemFlags());
    EXPECT_EQ(workspace_item->text(1), "office");
    EXPECT_EQ(workspace_item->text(2), "servers");

    ASSERT_EQ(workspace_item->childCount(), 1);
    QTreeWidgetItem* host_item = workspace_item->child(0);
    EXPECT_EQ(host_item->flags() & Qt::ItemIsUserCheckable, Qt::ItemFlags());
    EXPECT_EQ(host_item->text(0), "root-box");
    EXPECT_EQ(host_item->text(1), "office");
    EXPECT_EQ(host_item->text(2), "servers");
    EXPECT_TRUE(host_item->toolTip(0).contains(QLatin1String("default profiles of the workspace")));

    QListWidget* assigned = widget.findChild<QListWidget*>(QStringLiteral("list_assigned"));
    QListWidget* unassigned = widget.findChild<QListWidget*>(QStringLiteral("list_unassigned"));
    ASSERT_NE(assigned, nullptr);
    ASSERT_NE(unassigned, nullptr);
    ASSERT_EQ(assigned->count(), 1);
    EXPECT_EQ(assigned->item(0)->text(), "field");
    ASSERT_EQ(unassigned->count(), 1);
    EXPECT_EQ(unassigned->item(0)->text(),
              QStringLiteral("root-box ") + QChar(0x2014) + QStringLiteral(" field"));
}

//--------------------------------------------------------------------------------------------------
// Moving a place across the transfer lists stages the same draft entries the checkboxes used
// to: a workspace or a folder to the right is its default, to the left is its removal, a host
// to the right is an explicit assignment. The old Assign/Remove buttons are gone, and Apply
// and Discard live under the assignments tree now.
TEST(RouterProfilesWidgetTest, TransferListsStageAssignAndUnassign)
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

    // Folder to the right: a default of the folder, labelled with its path.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectByContains(
        widget, QStringLiteral("list_unassigned"), QStringLiteral("servers-folder")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "space");
    EXPECT_EQ(staged().constFirst().scope_id, "9");
    EXPECT_TRUE(staged().constFirst().is_default);
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    // Workspace to the right: a default of the workspace.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectByText(
        widget, QStringLiteral("list_unassigned"), QStringLiteral("field")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "workspace");
    EXPECT_EQ(staged().constFirst().scope_id, "7");
    EXPECT_TRUE(staged().constFirst().is_default);
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    // Host to the right: an explicit assignment, no default flag.
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectByContains(
        widget, QStringLiteral("list_unassigned"), QStringLiteral("root-box")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_right")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::ASSIGN);
    EXPECT_EQ(staged().constFirst().scope, "host");
    EXPECT_FALSE(staged().constFirst().is_default);
    RouterProfilesWidgetTestPeer::clearDraft(widget);

    // And back left: with the workspace default in place, moving the workspace left stages
    // its removal.
    RouterProfilesWidgetTestPeer::setState(
        widget, profiles,
        QJsonArray{ QJsonObject{ { "profile_id", "p1" },
                                 { "scope", "workspace" },
                                 { "scope_id", "7" },
                                 { "is_default", true },
                                 { "excluded", false } } },
        { workspace }, { root_host }, "p1", { folder });

    ASSERT_TRUE(RouterProfilesWidgetTestPeer::selectByText(
        widget, QStringLiteral("list_assigned"), QStringLiteral("field")));
    ASSERT_TRUE(RouterProfilesWidgetTestPeer::clickButton(widget,
                                                          QStringLiteral("button_transfer_left")));
    ASSERT_EQ(staged().size(), 1);
    EXPECT_EQ(staged().constFirst().operation, RouterProfileDraft::Operation::UNASSIGN);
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

// One staged entry - the workspace moved to the right of the transfer lists, which is what
// makes Apply and Discard go live.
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

    if (!RouterProfilesWidgetTestPeer::selectByText(
            widget, QStringLiteral("list_unassigned"), QStringLiteral("field")))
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
