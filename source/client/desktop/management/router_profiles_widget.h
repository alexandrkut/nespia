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

#include <functional>
#include <memory>

#include "client/desktop/management/content_widget.h"
#include "client/desktop/management/router_profile_draft.h"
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
// Assignments are edited in place: checking a folder makes the selected profile its default,
// checking a host assigns it explicitly, and excluding a host is the separate button, because
// the router keeps at most one row per profile and place - a host is assigned or excluded,
// never both. A host that sits in no folder (the root of its workspace) is marked as such: only
// an explicit assignment of its own reaches it.
//
// Nothing is sent at once: creations, edits, deletions and assignment changes are staged in a
// draft (RouterProfileDraft) and go out only from the Apply button, after a confirmation that
// lists them. The tree shows the server state overlaid with the draft, so what is checked is
// what Apply will send; Discard returns the section to the loaded state.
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
    void onExcludePressed();
    void onTransferRightPressed();
    void onTransferLeftPressed();
    void onTransferSelectionChanged();
    void onAssignmentContextMenu(const QPoint& pos);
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
    void updateAssignmentButtons();
    void rebuildTransferLists();
    void updateTransferButtons();

    void assignNode(const QJsonObject& node, bool is_default, bool excluded);
    void unassignNode(const QJsonObject& node);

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
