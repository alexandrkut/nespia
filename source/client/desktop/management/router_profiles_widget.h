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

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILES_WIDGET_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILES_WIDGET_H

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>

#include <functional>
#include <memory>
#include <string>

#include "client/desktop/management/content_widget.h"
#include "client/desktop/management/router_profile_draft.h"
#include "client/desktop/management/router_profile_params.h"
#include "client/router/router_types.h"

namespace Ui {
class RouterProfilesWidget;
} // namespace Ui

namespace proto::router {
class ProfileResult;
} // namespace proto::router

class QHideEvent;
class QShowEvent;
class QTimer;
class QTreeWidgetItem;

// The Host Profiles section of the management tab: the host profiles kept on the router, where
// each of them is assigned, and what became of every application of them. The left column lists
// the profiles; the right one shows, for the selected profile, its assignments in the tree of
// the workspaces, folders and hosts above, and below that the application journal of every
// profile - the queue and the answers of phase 2.
//
// Assignments are staged from the selected places of the tree: the arrows between the panels
// make the selected profile the default of a folder or a workspace, assign it to a host
// explicitly, or take the assignment back. The tree takes a multi-selection - hosts, folders
// and workspaces, mixed - and the arrows and the toggles act on every selected place at once.
// A host or a folder that must not inherit the defaults of its workspace is turned off in its
// context menu (the command goes out at once, it is not staged); the two buttons of the row
// below the tree put the selected hosts back to inheriting - one per workspace of the node,
// the other in every workspace of the host together with the removal of its explicit
// assignments. The two profile columns name what a node actually takes: its own assignments
// first, then what it inherits up the chain of folders and from its workspace, in the order
// the router resolves them - an inherited profile marked with "*" and its source named in the
// tooltip. What is checked is what Apply will send, the draft included.
//
// Nothing of the profiles is sent at once: creations, edits, deletions and assignment changes
// are staged in a draft (RouterProfileDraft) and go out only from the Apply button, after a
// confirmation that lists them. The tree shows the server state overlaid with the draft, so
// what is checked is what Apply will send; Discard returns the section to the loaded state.
class RouterProfilesWidget final : public ContentWidget
{
    Q_OBJECT

public:
    explicit RouterProfilesWidget(QWidget* parent = nullptr);
    ~RouterProfilesWidget() final;

    void showRouter();

    // ContentWidget implementation.
    QVariantMap saveState() final;
    void restoreState(const QVariantMap& state) final;
    bool canReload() const final { return true; }
    void reload() final;

private slots:
    void onProfileCurrentChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous);
    void onNewProfile();
    void onEditProfile();
    void onDeleteProfile();
    void onSnapshotPressed();
    void onAssignmentCurrentChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous);
    void onProfileDoubleClicked(QTreeWidgetItem* item, int column);
    void onEnableInheritancePressed();
    void onDisableInheritancePressed();
    void onGlobalResetPressed();
    void onTransferRightPressed();
    void onTransferLeftPressed();
    void onAssignmentContextMenu(const QPoint& pos);
    void onResetToInheritedPressed();
    void onRefreshPressed();
    void onApplyPressed();
    void onDiscardPressed();
    void onApplyTimerTick();

protected:
    // QWidget implementation.
    void hideEvent(QHideEvent* event) final;
    void showEvent(QShowEvent* event) final;

private:
    void fetchProfileList();
    void fetchTreeData();
    void fetchHostsPage(int generation, qint64 offset);

    // Sends one profile command; on success hands the parsed result root to |on_ok| (when given)
    // and refreshes the section. A failure is shown in words and |on_failed| is called (when
    // given) - the run of the draft has to learn that it stopped.
    void sendProfileCommand(const char* command_name,
                            const QJsonObject& params,
                            const std::function<void(const QJsonObject&)>& on_ok,
                            const QString& failure_title,
                            const std::function<void()>& on_failed = {});

    void rebuildProfilesList();
    void rebuildAssignments();
    void rebuildApply();

    QJsonObject selectedProfile() const;
    QString selectedProfileId() const;
    QJsonObject nodeData(const QTreeWidgetItem* item) const;

    // The node data of every selected row of the assignments tree, in the order of the
    // selection. The arrows, the toggles of the context menu and the two buttons work on all
    // of them; the current item is the fallback when nothing is selected.
    QList<QJsonObject> selectedAssignmentNodes() const;

    void updateAssignmentButtons();

    // The stored inheritance state of the host of |node| in the workspace the node stands in:
    // 0 - auto, 1 - enabled, 2 - disabled, what the router reported and what the toggle
    // commands set. A node of a group answers the group's own state the same way.
    qint64 storedInheritanceState(const QJsonObject& node) const;

    // Whether the resolution refuses the defaults for the node: the state is disabled, or it
    // is auto and a disabled folder of the chain stops them. This is what the mark of the
    // tree describes - the behavior, not the stored flag.
    bool inheritanceRefusedForNode(const QJsonObject& node) const;

    // Sends the state commands of |requests| one after another (a state command of the
    // inheritance goes out at once, not through the draft) and refreshes the section when the
    // run is over; a failure shows the router's answer and stops the run.
    void sendInheritanceRequests(
        const QList<QPair<std::string, QJsonObject>>& requests);

    // The state commands of the inheritance toggle for the selected hosts and folders: every
    // host for the workspace of its node, every folder for its own workspace.
    QList<QPair<std::string, QJsonObject>> inheritanceRequestsForNodes(
        const QList<QJsonObject>& nodes, bool enabled) const;

    // The toggle of the inheritance for the whole selection, hosts and folders alike, each in
    // the workspace of its own node - the one handler the two panel buttons and the item of
    // the context menu all go through. |enable| is the direction; only turning it off asks a
    // word first, about what the places stop getting.
    void toggleInheritanceForSelection(bool enable);

    // What the global reset of |nodes| touches: the commands that turn the inheritance on, the
    // hosts they reach (in the order the commands name them, without repeats), and the words
    // the confirmation is built from. A host reaches every workspace of it, a folder the hosts
    // of its subtree in the workspace of the folder, a workspace every group and every host of
    // it - a selection of several kinds merges into one scope, each place counted once.
    struct GlobalResetScope
    {
        QList<QPair<std::string, QJsonObject>> requests;
        QStringList host_ids;
        QStringList host_labels;
        QStringList group_labels;
        QString place; // the workspace, the folder or the host the question names
    };

    GlobalResetScope globalResetScope(const QList<QJsonObject>& nodes) const;

    // The item of the assignments tree whose node data is |node|, or nullptr - the way
    // rebuildAssignments finds the selected place again after the tree was rebuilt under it.
    QTreeWidgetItem* assignmentItemOf(const QJsonObject& node) const;

    // Stages the assignment (or the removal of it) of the selected profile at |node| without
    // touching the tree: the arrows stage for every selected node first and rebuild once.
    void stageAssignment(const QJsonObject& node, bool is_default);
    void stageUnassignment(const QJsonObject& node);

    void assignNode(const QJsonObject& node, bool is_default);
    void unassignNode(const QJsonObject& node);

    // One profile column of the assignments tree: the text to draw and the tooltip that says
    // where every entry comes from.
    struct ProfileColumn
    {
        QString text;
        QString tooltip;
    };

    // The column of |kind| for a node the profiles of |in_effect| are in effect for: the names
    // in the order the router applies them, an inherited one marked with "*", and a tooltip
    // naming the folder or workspace it comes from.
    ProfileColumn profileColumn(const QList<RouterProfileParams::EffectiveProfile>& in_effect) const;

    // What the tooltip says an inherited profile comes from: the folder with the path that
    // tells it apart from a folder of the same name elsewhere, or the workspace. The
    // confirmation of the reset asks with the same words.
    QString sourcePhrase(const RouterProfileParams::EffectiveProfile& entry) const;

    // Whether the host of |node| can be reset to the profile it inherits: it has to carry an
    // explicit assignment of the selected profile right now, draft included.
    bool canResetToInherited(const QJsonObject& node) const;

    // The question "Reset to inherited" asks: where the host gets the selected profile from
    // after the reset, or that it gets nothing of it at all.
    QString resetToInheritedText(const QString& host_id) const;

    // Stages the reset of |node|: the explicit assignment goes, in the very record the left
    // arrow stages - Apply and the router see one and the same thing under two names.
    // The confirmation is asked before this is called, not here.
    void stageResetToInherited(const QJsonObject& node);

    // The assignments the tree shows: the ones the router reported, overlaid with the staged
    // assignment changes of the draft.
    QJsonArray effectiveAssignments() const;

    // The context of the confirmation text, assembled from the loaded profiles, assignments,
    // folders and hosts.
    RouterProfileDraft::DescribeContext buildDescribeContext() const;

    // Sends the staged draft one command after another in its sending order. An entry leaves
    // the draft as the router answers it; a failure stops the run with the rest still staged.
    void sendDraftEntries();

    // Ends the run of the draft: the flag that keeps Apply and Discard out of the way of a run
    // in flight goes down and the buttons take their state from the draft again. Called on
    // every way a run can stop - the last entry, a refusal, a lost connection - so the flag
    // cannot outlive the run it stands for.
    void endDraftRun();

    void updateDraftButtons();

    std::unique_ptr<Ui::RouterProfilesWidget> ui;

    QJsonArray profiles_;
    QJsonArray assignments_;
    QJsonArray apply_;

    QList<RouterWorkspace> workspaces_;
    QList<RouterGroup> groups_;
    QList<RouterHost> hosts_;

    QString selected_profile_id_;
    bool shown_ = false;
    bool rebuilding_assignments_ = false;
    bool assignments_columns_restored_ = false;
    bool assignments_columns_sized_ = false;
    bool apply_columns_restored_ = false;
    bool apply_columns_sized_ = false;

    RouterProfileDraft draft_;

    // A run of the draft is going out: Apply and Discard are off for as long as it stands, so
    // a second run cannot take a second snapshot of the same entries and a discard cannot
    // clear the draft under a run that is still sending it.
    bool draft_run_in_flight_ = false;

    // The self-refresh of the application journal while the section is shown (the updates
    // section pattern): ticking is skipped while a fetch is already in flight.
    QTimer* apply_timer_ = nullptr;
    bool profile_list_in_flight_ = false;

    int profiles_generation_ = 0;
    int tree_generation_ = 0;

    Q_DISABLE_COPY_MOVE(RouterProfilesWidget)

    friend class RouterProfilesWidgetTestPeer;
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILES_WIDGET_H
