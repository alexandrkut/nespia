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
// A host or a folder that must not inherit the defaults of its workspace is turned off from
// its context menu or from the button of the row below the tree - staged like everything
// else, going out with Apply. The two buttons of that row put the selected hosts back to
// inheriting - one per workspace of the node, the other in every workspace of the host
// together with the removal of its explicit assignments. The two profile columns name what a
// node actually takes: its own assignments first, then what it inherits up the chain of
// folders and from its workspace, in the order the router resolves them - the inherited
// profiles are named without a mark of their own and their source is named in the tooltip.
// What is checked is what Apply will send, the draft included.
//
// Nothing of the section is sent at once: creations, edits, deletions, assignment changes and
// the flags of the inheritance are staged in a draft (RouterProfileDraft) and go out only
// from the Apply button, after a confirmation that lists them. The tree shows the server
// state overlaid with the draft, so what is checked is what Apply will send; Discard returns
// the section to the loaded state.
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
    void onForceApplyPressed();
    void onTransferRightPressed();
    void onTransferLeftPressed();
    void onAssignmentContextMenu(const QPoint& pos);
    void onResetToInheritedPressed();
    void onRefreshPressed();
    void onApplyPressed();
    void onDiscardPressed();
    void onRemoveApplyPressed();
    void onApplyItemDoubleClicked(QTreeWidgetItem* item, int column);
    QString applyDetailsText(const QTreeWidgetItem* item) const;
    void onApplyTimerTick();

protected:
    // QWidget implementation.
    void hideEvent(QHideEvent* event) final;
    void showEvent(QShowEvent* event) final;

private:
    void fetchProfileList();
    void fetchTreeData();
    void fetchHostsPage(int generation, qint64 offset);

    // The pin a fetch puts up before it empties the data: the first rebuild of the chain runs
    // over the emptied tree and clamps the position to the top, and the pin is what remembers
    // it until the chain is done. A fetch that finds the pin already up keeps it - the tree is
    // mid-chain, clamped, and reading the slider then would pin the clamp over the position
    // the user was at.
    void pinScrollForFetch();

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

    // The ids of the hosts of |nodes|, in the order of appearance and without repeats: a host
    // of several places appears under each of them, and the force apply command goes per host.
    QStringList forceApplyHosts(const QList<QJsonObject>& nodes) const;

    // The labels of |host_ids| as the section names them - the unknown ones as their id.
    QStringList hostLabelsOf(const QStringList& host_ids) const;

    // The question the force apply asks: the hosts it names with the labels the section uses,
    // cut short with a count of the rest like the question of the global reset, and the word
    // that the local changes on them are overwritten by the profiles.
    QString forceApplyQuestion(const QStringList& host_ids) const;

    // The run of the force apply commands, one host after another: the hosts go out one by
    // one, the failure of one is collected and shown in a single box at the end - a run of
    // several hosts must not spam one box per host - and the section reads itself again when
    // the last answer comes. The flag keeps the button out of the way of a run in flight.
    void startForceApply(const QStringList& host_ids);

    void updateAssignmentButtons();

    // The button of the apply journal: it works on the one host row the journal has selected -
    // the row carries the host id in its data - and only when the clear has something to take:
    // the rows that are not applied of a host the router knows, any row of one it does not (its
    // every row goes with it). It stays out of the way of a clear that is still sending. Called
    // on every change of the selection and after every rebuild of the journal, which takes the
    // selection with it.
    void updateApplyButtons();

    // Whether |host_id| is one of the hosts the section lists - the router knows it. A journal
    // row of a host it does not know is a host gone from the router: the clear takes every row
    // of it, applied included.
    bool hostIsKnown(const QString& host_id) const;

    // Whether the clear of |host_id| has something to take: a row that is not applied - the
    // queue of a host the router knows, whose applied rows stay - or any row of a host it does
    // not know. A host whose rows are all applied is done: there is nothing to remove.
    bool applyHasWorkToRemove(const QString& host_id) const;

    // The question the clear apply asks: the host its records go with - the label the journal
    // names it by - and the profiles the clear will touch: the ones the records speak for, minus
    // the applied rows of a host the router keeps.
    QString clearApplyQuestion(const QString& host_id) const;

    // The stored inheritance state of the host of |node| in the workspace the node stands in:
    // 0 - auto, 2 - disabled. The legacy "enabled" (1) reads as auto: the personal "on" is no
    // longer a state of its own, the default inheritance is what every state but the refusal
    // gives. A node of a group answers the group's own state - enabled (1) or disabled (2) -
    // the same way.
    qint64 storedInheritanceState(const QJsonObject& node) const;

    // The flag of the inheritance staged for the node in the draft, or -1 when the draft holds
    // none for it. Staged state is what Apply will leave behind, stored state what the router
    // holds right now.
    qint64 stagedInheritanceState(const QJsonObject& node) const;

    // The state of the node as the tree and the buttons show it: the staged flag when the
    // draft holds one for the place, the stored state otherwise.
    qint64 effectiveInheritanceState(const QJsonObject& node) const;

    // Whether the node carries the refusal of its own: a folder with the inheritance off, a
    // host that turned it off for itself - staged flags count, so the mark is where Apply
    // will put it. A host under a disabled folder carries no mark of its own: it keeps
    // inheriting the defaults of that folder, the cut is above the folder.
    bool inheritanceRefusedForNode(const QJsonObject& node) const;

    // The hosts and the folders of the selection - the places a flag can be staged for. A
    // workspace in the selection gives nothing: it has no flag of its own.
    QList<QJsonObject> inheritancePlaces() const;

    // The staged flag of one place of the tree: a host for the workspace of its node, a
    // folder for its own workspace, the state by word ("enabled", "disabled", "auto").
    RouterProfileDraft::Entry inheritanceEntryForNode(const QJsonObject& node,
                                                      const QString& state) const;

    // The staged flag of every place of |nodes|, each in the workspace of its own node, in
    // the shape the draft stages them in - the commands the toggle used to send at once.
    QList<RouterProfileDraft::Entry> inheritanceEntriesForNodes(
        const QList<QJsonObject>& nodes, const QString& state) const;

    // The flags of the draft for one host (workspace -> state) and for every folder
    // (folder id -> state): what refusedDefaultPlaces needs to read the state that Apply
    // will leave behind instead of the one the router holds now.
    QHash<qint64, qint64> stagedHostFlags(const RouterHost& host) const;
    QHash<qint64, qint64> stagedGroupFlags() const;

    // The inheritance mask the two profile columns of a host row carry in front of their
    // lists: one sign per level that still supplies the host with defaults - the workspace
    // and every folder of the chain the row is drawn in, one more sign for every nesting of
    // the folders ("***" for a host under two of them, a single "-" or "*" for a host at the
    // root of one). The signs read the flags the way the resolution does - the staged flag of
    // the draft in place of the stored one of the same place - so a flag staged a moment ago
    // already shows here what Apply will leave behind.
    QString inheritanceMaskForHost(const QJsonObject& node,
                                   const QHash<qint64, RouterGroup>& group_by_id,
                                   const QStringList& workspace_chain,
                                   const QHash<qint64, qint64>& staged_group_flags) const;

    // The same mask on a folder row: the workspace and the folders from the root down to this
    // folder, one sign each. The folder itself always passes its own defaults down, so a
    // disabled folder cuts the levels above it and keeps its own star. The workspace level
    // supplies defaults only while the workspace the folder belongs to is real - a folder
    // whose workspace is gone from the tree reads that level as the cut it is.
    QString inheritanceMaskForGroup(const QJsonObject& node,
                                    const QHash<qint64, RouterGroup>& group_by_id,
                                    const QHash<qint64, qint64>& staged_group_flags) const;

    // The nearest folder of |folder_chain| that turned the inheritance off - the cut the
    // resolution makes: that folder keeps passing its own defaults down, the folders over it
    // and the workspace are refused. The chain runs nearest-first, so the first disabled
    // folder in it is the nearest one; -1 when no folder of the chain stands in the way. A
    // flag staged in the draft takes the place of the stored one of the same folder, and a
    // folder the router no longer holds reads as enabled, the way the resolution reads them.
    int inheritanceCutForChain(const QStringList& folder_chain,
                               const QHash<qint64, RouterGroup>& group_by_id,
                               const QHash<qint64, qint64>& staged_group_flags) const;

    // The signs of the inheritance mask for a chain and its cut, from the workspace down to
    // the folder of the row: the workspace sign in front - a cut, or a workspace that supplies
    // nothing, reads as the cut it is - then one sign per folder, from the root down: a folder
    // passes its own defaults down when it is the cut or stands below it, and the folders over
    // the cut are refused. With no disabled folder at all every level passes. The chain runs
    // nearest-first; the mask reads from the root down, so the folder signs go on in reverse
    // order of the chain.
    QString inheritanceMaskForChain(const QStringList& folder_chain, int cut,
                                    bool workspace_cut) const;

    // Stages the flags of |places| as |state| ("enabled", "disabled", "auto" - the last one
    // what Enable stages for a host: the personal choice taken back, and a folder has no such
    // state, only its enabled and disabled exist) and refreshes the tree: the confirmation,
    // when there is one, has been answered before this is called.
    void stageInheritanceForSelection(const QList<QJsonObject>& places, const QString& state);

    // The question turning the inheritance off asks: what the hosts and the folders of
    // |places| stop getting. Turning it on asks nothing.
    QString disableInheritanceQuestion(const QList<QJsonObject>& places) const;

    // The toggle of the inheritance for the whole selection, hosts and folders alike, each in
    // the workspace of its own node - the one handler the two panel buttons and the item of
    // the context menu all go through. |enable| is the direction; only turning it off asks a
    // word first, about what the places stop getting. On the way up the two kinds take the
    // word of their own state: a host goes to "auto" (the personal choice taken back), a
    // folder to "enabled" (it has no auto of its own). Both directions stage the flags in the
    // draft - they go out with Apply, like everything else of the section.
    void toggleInheritanceForSelection(bool enable);

    // The folder as every confirmation of this section names it: with the workspace it stands
    // in, because a folder name is unique only inside one workspace.
    QString folderLabel(const RouterGroup& group) const;

    // What the global reset of |nodes| touches: the flags it turns on, the hosts they reach
    // (in the order the flags name them, without repeats), and the words the confirmation is
    // built from. A host reaches every workspace of it, a folder the hosts of its subtree in
    // the workspace of the folder, a workspace every group and every host of it - a selection
    // of several kinds merges into one scope, each place counted once.
    struct GlobalResetScope
    {
        QList<RouterProfileDraft::Entry> flags;
        QStringList host_ids;
        QStringList host_labels;
        QStringList group_labels;
        QString place;      // the workspace, the folder or the host the question names
        bool reaches_groups = false; // the selection holds a folder or a workspace
        bool has_disabled = false;   // a place of the scope is disabled - stored or staged
    };

    // The whole reset: the scope it reaches, the explicit assignments of its hosts to take
    // away, the profiles those removals are about and the words of the question. Collected
    // first so the question and the staging read the same thing.
    struct GlobalResetPlan
    {
        GlobalResetScope scope;
        QList<QPair<QString, QString>> removals; // (host_id, profile_id)
        QHash<QString, QJsonObject> profiles;    // profile id -> the profile record
        QStringList profile_names;
    };

    GlobalResetScope globalResetScope(const QList<QJsonObject>& nodes) const;
    GlobalResetPlan globalResetPlan(const QList<QJsonObject>& nodes) const;

    // The question the reset asks, scaled to what it touches: a selection of hosts keeps the
    // wording it always had, a folder or a workspace names the groups and the hosts it
    // reaches, and every list of names is cut short with a count of the rest.
    QString globalResetQuestion(const GlobalResetPlan& plan) const;

    // Stages the whole plan: the flags as entries of the draft and the removals in the very
    // shape the left arrow stages them. The confirmation has been answered before this.
    void stageGlobalReset(const GlobalResetPlan& plan);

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
    // in the order the router applies them, without a mark of their own, and a tooltip naming
    // the folder or workspace each inherited one comes from. |group_by_id| is the folder-by-id
    // map the caller built once - the tooltip reads the path of a folder through it, and
    // rebuilding the map per entry turned the tree rebuild quadratic in the number of folders.
    ProfileColumn profileColumn(
        const QList<RouterProfileParams::EffectiveProfile>& in_effect,
        const QHash<qint64, RouterGroup>& group_by_id) const;

    // What the tooltip says an inherited profile comes from: the folder with the path that
    // tells it apart from a folder of the same name elsewhere, or the workspace. The
    // confirmation of the reset asks with the same words. |group_by_id| as above.
    QString sourcePhrase(const RouterProfileParams::EffectiveProfile& entry,
                         const QHash<qint64, RouterGroup>& group_by_id) const;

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

    // A run of the force apply commands is going out: the button stays off for as long as it
    // stands, so a second run cannot send the same hosts twice.
    bool force_apply_in_flight_ = false;

    // A clear-apply command is going out: the button of the journal stays off for as long as it
    // stands, so a second clear cannot take the same host's rows twice.
    bool clear_apply_in_flight_ = false;

    // The self-refresh of the application journal while the section is shown (the updates
    // section pattern): ticking is skipped while a fetch is already in flight.
    QTimer* apply_timer_ = nullptr;
    bool profile_list_in_flight_ = false;

    int profiles_generation_ = 0;
    int tree_generation_ = 0;

    // The scroll position pinned for the chain of rebuilds a fetchTreeData run drives: the
    // first rebuild of the chain runs over the emptied data and clamps the position to the
    // top, and the ones after it would restore that clamp - the tree would jump to the start
    // on every refresh and Apply. While the pin stands (-1 when it does not) the rebuilds
    // read and restore this value instead of the scrollbar's; the last rebuild of the chain,
    // or an error that stops it, lets it go.
    int pinned_scroll_ = -1;

    Q_DISABLE_COPY_MOVE(RouterProfilesWidget)

    friend class RouterProfilesWidgetTestPeer;
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILES_WIDGET_H
