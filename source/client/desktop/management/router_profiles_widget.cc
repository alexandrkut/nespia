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

#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QHash>
#include <QHeaderView>
#include <QHideEvent>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <utility>

#include "base/auto_qpointer.h"
#include "base/logging.h"
#include "base/peer/host_id.h"
#include "client/desktop/management/router_profile_apply_dialog.h"
#include "client/desktop/management/router_profile_edit_dialog.h"
#include "client/desktop/management/router_profile_params.h"
#include "client/desktop/management/ui_router_profiles_widget.h"
#include "client/router/router_controller.h"
#include "common/desktop/msg_box.h"
#include "proto/router_admin.h"
#include "proto/router_constants.h"

namespace {

const char kColumnsKey[] = "columns";
const char kAssignmentsColumnsKey[] = "assignments_columns";
const char kApplyColumnsKey[] = "apply_columns";
const char kSplitterKey[] = "splitter";
const char kRightSplitterKey[] = "splitter_right";

// The kinds of a host profile, as the router keeps them.
const char kKindCredentials[] = "credentials";
const char kKindHostConfig[] = "host_config";

// The scopes of an assignment, as the router keeps them.
const char kScopeSpace[] = "space";
const char kScopeWorkspace[] = "workspace";
const char kScopeHost[] = "host";

//--------------------------------------------------------------------------------------------------
// The label of a host in the lists of this section: its display name when it has one, else its
// computer name, else the id the router knows it by.
QString hostLabel(const RouterHost& host)
{
    if (!host.display_name.isEmpty())
        return host.display_name;

    if (!host.computer_name.isEmpty())
        return host.computer_name;

    return hostIdToString(host.host_id);
}

//--------------------------------------------------------------------------------------------------
// The icon of a profile by its kind: the users for credentials, the settings for host_config.
QIcon profileIcon(const QString& kind)
{
    return QIcon(kind == QLatin1String(kKindCredentials) ? QStringLiteral(":/img/user-account.svg")
                                                         : QStringLiteral(":/img/gear.svg"));
}

//--------------------------------------------------------------------------------------------------
// The user names of a credentials profile record - its payload as RouterProfileParams reads it.
QStringList profileUserNames(const QJsonObject& profile)
{
    QStringList names;
    for (const QJsonValue& user : RouterProfileParams::usersOfProfile(profile.value("payload")))
        names.append(user.toObject().value("name").toString());
    return names;
}

//--------------------------------------------------------------------------------------------------
// The user names of a credentials payload value, in the order stored.
QStringList payloadUserNames(const QJsonValue& payload)
{
    QStringList names;
    for (const QJsonValue& user : RouterProfileParams::usersOfProfile(payload))
        names.append(user.toObject().value("name").toString());
    return names;
}

//--------------------------------------------------------------------------------------------------
// The disabled users of a credentials payload value - the ones the confirmation marks. (The
// router refuses such a profile today, so this is normally empty; it carries the data the
// confirmation would show if that decision changes.)
QStringList payloadDisabledUserNames(const QJsonValue& payload)
{
    QStringList names;
    for (const QJsonValue& user : RouterProfileParams::usersOfProfile(payload))
    {
        const QJsonObject entry = user.toObject();
        if (!(entry.value("flags").toInteger() & 1))
            names.append(entry.value("name").toString());
    }
    return names;
}

} // namespace

//--------------------------------------------------------------------------------------------------
RouterProfilesWidget::RouterProfilesWidget(QWidget* parent)
    : ContentWidget(Type::ROUTER_PROFILES, parent),
      ui(std::make_unique<Ui::RouterProfilesWidget>())
{
    LOG(INFO) << "Ctor";
    ui->setupUi(this);

    ui->tree_profiles->setContextMenuPolicy(Qt::NoContextMenu);
    ui->tree_assignments->setContextMenuPolicy(Qt::CustomContextMenu);
    ui->tree_apply->setContextMenuPolicy(Qt::NoContextMenu);

    // The assignments tree: all three columns are manually resizable and start out equal
    // (see showEvent) - a saved header state, when there is one, restores the user's widths
    // instead and only the modes are forced back to Interactive.
    QHeaderView* assignments_header = ui->tree_assignments->header();
    assignments_header->setSectionResizeMode(0, QHeaderView::Interactive);
    assignments_header->setSectionResizeMode(1, QHeaderView::Interactive);
    assignments_header->setSectionResizeMode(2, QHeaderView::Interactive);

    // The section opens narrower than it used to: the profiles list keeps a modest share and
    // the assignments/applications side gets the rest.
    setMinimumWidth(640);
    ui->splitter->setSizes({ 280, 720 });
    ui->splitter->setStretchFactor(0, 1);
    ui->splitter->setStretchFactor(1, 3);

    apply_timer_ = new QTimer(this);
    apply_timer_->setInterval(7000);
    connect(apply_timer_, &QTimer::timeout, this, &RouterProfilesWidget::onApplyTimerTick);

    connect(ui->tree_profiles, &QTreeWidget::currentItemChanged,
            this, &RouterProfilesWidget::onProfileCurrentChanged);
    connect(ui->button_new_profile, &QPushButton::clicked, this, &RouterProfilesWidget::onNewProfile);
    connect(ui->button_edit_profile, &QPushButton::clicked,
            this, &RouterProfilesWidget::onEditProfile);
    connect(ui->button_delete_profile, &QPushButton::clicked,
            this, &RouterProfilesWidget::onDeleteProfile);
    connect(ui->button_snapshot, &QPushButton::clicked, this, &RouterProfilesWidget::onSnapshotPressed);

    connect(ui->tree_assignments, &QTreeWidget::currentItemChanged,
            this, &RouterProfilesWidget::onAssignmentCurrentChanged);
    connect(ui->tree_assignments, &QWidget::customContextMenuRequested,
            this, &RouterProfilesWidget::onAssignmentContextMenu);
    connect(ui->button_exclude, &QPushButton::clicked, this, &RouterProfilesWidget::onExcludePressed);

    ui->list_unassigned->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui->list_assigned->setSelectionMode(QAbstractItemView::ExtendedSelection);
    connect(ui->button_transfer_right, &QToolButton::clicked, this,
            &RouterProfilesWidget::onTransferRightPressed);
    connect(ui->button_transfer_left, &QToolButton::clicked, this,
            &RouterProfilesWidget::onTransferLeftPressed);
    connect(ui->list_unassigned, &QListWidget::itemSelectionChanged, this,
            &RouterProfilesWidget::onTransferSelectionChanged);
    connect(ui->list_assigned, &QListWidget::itemSelectionChanged, this,
            &RouterProfilesWidget::onTransferSelectionChanged);

    connect(ui->button_refresh, &QPushButton::clicked, this, &RouterProfilesWidget::onRefreshPressed);
    connect(ui->button_apply, &QPushButton::clicked, this, &RouterProfilesWidget::onApplyPressed);
    connect(ui->button_discard, &QPushButton::clicked,
            this, &RouterProfilesWidget::onDiscardPressed);

    updateDraftButtons();
}

//--------------------------------------------------------------------------------------------------
RouterProfilesWidget::~RouterProfilesWidget()
{
    LOG(INFO) << "Dtor";
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::showRouter()
{
    shown_ = true;
    fetchProfileList();
    fetchTreeData();
}

//--------------------------------------------------------------------------------------------------
QVariantMap RouterProfilesWidget::saveState()
{
    QVariantMap state;
    state.insert(kSplitterKey, ui->splitter->saveState());
    state.insert(kRightSplitterKey, ui->splitter_right->saveState());
    state.insert(kColumnsKey, ui->tree_profiles->header()->saveState());
    state.insert(kAssignmentsColumnsKey, ui->tree_assignments->header()->saveState());
    state.insert(kApplyColumnsKey, ui->tree_apply->header()->saveState());
    return state;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::restoreState(const QVariantMap& state)
{
    const QByteArray splitter_state = state.value(kSplitterKey).toByteArray();
    if (!splitter_state.isEmpty())
        ui->splitter->restoreState(splitter_state);

    const QByteArray right_splitter_state = state.value(kRightSplitterKey).toByteArray();
    if (!right_splitter_state.isEmpty())
        ui->splitter_right->restoreState(right_splitter_state);

    const QByteArray columns_state = state.value(kColumnsKey).toByteArray();
    if (!columns_state.isEmpty())
        ui->tree_profiles->header()->restoreState(columns_state);

    const QByteArray assignments_columns_state =
        state.value(kAssignmentsColumnsKey).toByteArray();
    if (!assignments_columns_state.isEmpty())
    {
        assignments_columns_restored_ = true;

        QHeaderView* header = ui->tree_assignments->header();
        header->restoreState(assignments_columns_state);

        // The saved widths stay, the modes do not: every column must remain manually
        // resizable even when the state was saved by a build with other modes.
        header->setSectionResizeMode(0, QHeaderView::Interactive);
        header->setSectionResizeMode(1, QHeaderView::Interactive);
        header->setSectionResizeMode(2, QHeaderView::Interactive);
    }

    const QByteArray apply_columns_state = state.value(kApplyColumnsKey).toByteArray();
    if (!apply_columns_state.isEmpty())
        ui->tree_apply->header()->restoreState(apply_columns_state);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::reload()
{
    fetchProfileList();
    fetchTreeData();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::fetchProfileList()
{
    RouterSession* session = RouterController::session();
    if (!session)
        return;

    const int generation = ++profiles_generation_;
    profile_list_in_flight_ = true;

    session->listProfiles({ this, [this, generation](const proto::router::ProfileResult& result)
    {
        if (generation != profiles_generation_)
            return;

        profile_list_in_flight_ = false;

        if (result.error_code() != proto::router::kErrorOk)
        {
            LOG(ERROR) << "Unable to get the host profiles:" << result.error_code();
            ui->label_profiles_empty->setText(tr("Unable to load host profiles."));
            ui->label_profiles_empty->setVisible(profiles_.isEmpty());
            return;
        }

        const QJsonObject root =
            QJsonDocument::fromJson(QString::fromStdString(result.result()).toUtf8()).object();

        profiles_ = RouterProfileParams::profilesOf(root.value("profiles"));
        assignments_ = RouterProfileParams::assignmentsOf(root);
        apply_ = RouterProfileParams::applyStatesOf(root);

        ui->label_profiles_empty->setText(tr("No host profiles yet."));
        rebuildProfilesList();
        rebuildAssignments();
        rebuildApply();
    } });
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::fetchTreeData()
{
    RouterSession* session = RouterController::session();
    if (!session)
        return;

    const int generation = ++tree_generation_;

    workspaces_.clear();
    groups_.clear();
    hosts_.clear();
    rebuildAssignments();

    session->listWorkspaces(RouterSession::CachePolicy::RELOAD, 0,
        { this, [this, generation](const RouterWorkspaceList& list)
    {
        if (generation != tree_generation_)
            return;

        if (list.error_code != proto::router::kErrorOk)
        {
            LOG(ERROR) << "Unable to get the list of the workspaces:" << list.error_code;
            return;
        }

        workspaces_ = list.workspaces;
        rebuildAssignments();

        // The folders of every workspace, one fetch per workspace - the same fan-out the sidebar
        // tree uses, so the two never read the router differently.
        const auto next_workspace = std::make_shared<std::function<void(size_t)>>(
            [this, generation](size_t index) { /* replaced below */ });
        // The chain holds only a weak reference to its own holder: a strong one is a cycle
        // that never drops, one leaked block per fetchTreeData. While an answer is on its way
        // the strong reference lives in the callback waiting for it, so the chain cannot die
        // mid-run and dies by itself when the tree has been read.
        const std::weak_ptr<std::function<void(size_t)>> weak_next = next_workspace;
        *next_workspace = [this, generation, weak_next](size_t index)
        {
            if (generation != tree_generation_)
                return;

            if (index >= static_cast<size_t>(workspaces_.size()))
            {
                fetchHostsPage(generation, 0);
                return;
            }

            RouterSession* session = RouterController::session();
            if (!session)
                return;

            const qint64 workspace_id = workspaces_.at(static_cast<int>(index)).entry_id;

            // What keeps the chain alive while this answer is on its way.
            const std::shared_ptr<std::function<void(size_t)>> keep_alive = weak_next.lock();

            session->listGroups(RouterSession::CachePolicy::RELOAD, workspace_id,
                { this, [this, generation, index, keep_alive](const RouterGroupList& result)
            {
                if (generation != tree_generation_)
                    return;

                if (result.error_code != proto::router::kErrorOk)
                {
                    LOG(ERROR) << "Unable to get the list of the groups:" << result.error_code;
                }
                else
                {
                    groups_.append(result.groups);
                }

                rebuildAssignments();

                if (keep_alive)
                    (*keep_alive)(index + 1);
            } });
        };
        (*next_workspace)(0);
    } });
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::fetchHostsPage(int generation, qint64 offset)
{
    RouterSession* session = RouterController::session();
    if (!session)
        return;

    // The hosts are read in pages of the size the router accepts; the section works with the
    // whole list, so the pages are walked until the list is complete.
    qint64 page_size = session->hostPageLimit() > 0 ? session->hostPageLimit() : 100;
    page_size = qMin(page_size, static_cast<qint64>(proto::router::kMaxHostPageSize));
    if (page_size <= 0)
        page_size = 100;

    proto::router::HostListRequest request;
    request.set_mode(proto::router::HostListRequest::MODE_ALL);
    request.set_offset(offset);
    request.set_count(page_size);

    session->listHosts(RouterSession::CachePolicy::RELOAD, std::move(request),
        { this, [this, generation, offset](const RouterHostList& list)
    {
        if (generation != tree_generation_)
            return;

        if (list.error_code != proto::router::kErrorOk)
        {
            LOG(ERROR) << "Unable to get the list of the hosts:" << list.error_code;
            return;
        }

        hosts_.append(list.hosts);
        rebuildAssignments();

        const qint64 received = list.hosts.size();
        if (received > 0 && offset + received < list.total_count)
            fetchHostsPage(generation, offset + received);
    } });
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::sendProfileCommand(
    const char* command_name,
    const QJsonObject& params,
    const std::function<void(const QJsonObject&)>& on_ok,
    const QString& failure_title,
    const std::function<void()>& on_failed)
{
    RouterSession* session = RouterController::session();
    if (!session)
    {
        MsgBox::warning(this, tr("No session to the router."));
        if (on_failed)
            on_failed();
        return;
    }

    session->profileCommand(
        command_name,
        QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact)).toStdString(),
        { this, [this, on_ok, on_failed, failure_title](const proto::router::ProfileResult& result)
    {
        if (result.error_code() != proto::router::kErrorOk)
        {
            const QString code = QString::fromStdString(result.error_code());
            const QString text = RouterProfileParams::profileErrorText(
                code, QString::fromStdString(result.result()));
            MsgBox::warning(this, text.isEmpty() ? failure_title.arg(code) : text);

            // The run stops here: the entry that failed and everything after it stay staged.
            // The caller is told so it can let go of the run instead of leaving the buttons
            // disabled forever.
            if (on_failed)
                on_failed();

            return;
        }

        if (on_ok)
        {
            const QJsonObject root = QJsonDocument::fromJson(
                                         QString::fromStdString(result.result()).toUtf8())
                                         .object();
            on_ok(root);
        }

        fetchProfileList();
    } });
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::rebuildProfilesList()
{
    const QSignalBlocker blocker(ui->tree_profiles);
    ui->tree_profiles->clear();

    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();

        auto* item = new QTreeWidgetItem(ui->tree_profiles);
        item->setIcon(0, profileIcon(profile.value("kind").toString()));
        item->setText(0, profile.value("name").toString());
        if (draft_.hasDelete(profile.value("id").toString()))
        {
            // Staged for deletion but not sent yet: say so in the list, greyed out.
            item->setText(0, item->text(0) + tr(" (to delete)"));
            item->setForeground(0, QBrush(QColor(QStringLiteral("#9e9e9e"))));
            item->setForeground(1, QBrush(QColor(QStringLiteral("#9e9e9e"))));
        }
        item->setText(1, QStringLiteral("v%1").arg(profile.value("version").toInteger()));
        item->setData(0, Qt::UserRole, profile.value("id"));

        const qint64 updated_at = profile.value("updated_at").toInteger();
        const QString when = updated_at > 0
                                 ? QDateTime::fromSecsSinceEpoch(updated_at, Qt::LocalTime)
                                       .toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                                 : QStringLiteral("—");
        const QString kind_text =
            profile.value("kind").toString() == QLatin1String(kKindCredentials)
                ? tr("Credentials")
                : tr("Host settings");
        item->setToolTip(0, tr("by %1\n%2\n%3")
                                .arg(profile.value("updated_by").toString(), when, kind_text));
        item->setToolTip(1, item->toolTip(0));
    }

    ui->tree_profiles->sortItems(0, Qt::AscendingOrder);
    ui->label_profiles_empty->setVisible(profiles_.isEmpty());

    // Keep the profile that was selected, or select the first one - the assignments column is
    // about the selected profile, and an empty selection says nothing.
    QTreeWidgetItem* restore = nullptr;
    for (int i = 0; i < ui->tree_profiles->topLevelItemCount(); ++i)
    {
        QTreeWidgetItem* item = ui->tree_profiles->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toString() == selected_profile_id_)
        {
            restore = item;
            break;
        }
    }
    if (!restore && ui->tree_profiles->topLevelItemCount() > 0)
        restore = ui->tree_profiles->topLevelItem(0);

    if (restore)
        ui->tree_profiles->setCurrentItem(restore);

    // The current-item signal is blocked above while the tree is rebuilt, so the selection the
    // assignments column works with is synced here instead of in the handler.
    selected_profile_id_ = restore ? restore->data(0, Qt::UserRole).toString() : QString();

    const bool has_profile = restore != nullptr;
    ui->button_edit_profile->setEnabled(has_profile);
    ui->button_delete_profile->setEnabled(has_profile);
}

//--------------------------------------------------------------------------------------------------
// The name of a workspace, empty when the id is not one this section knows.
QString workspaceNameOf(const QList<RouterWorkspace>& workspaces, qint64 workspace_id)
{
    for (const RouterWorkspace& workspace : workspaces)
    {
        if (workspace.entry_id == workspace_id)
            return workspace.name;
    }

    return QString();
}

// The path of a folder for its label: the parent folders above it up to the root, so two
// folders of one name in different places stay apart. The workspace is not part of it - who
// needs it adds it, the way the transfer lists do.
QString folderPathOf(const QHash<qint64, RouterGroup>& group_by_id, qint64 group_id)
{
    QStringList parts;

    for (int depth = 0; group_id > 0 && depth < 64; ++depth)
    {
        const auto it = group_by_id.constFind(group_id);
        if (it == group_by_id.constEnd())
            break;

        parts.prepend(it->name);
        group_id = it->parent_id;
    }

    return parts.join(QLatin1String(" / "));
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::rebuildAssignments()
{
    const QSignalBlocker blocker(ui->tree_assignments);
    rebuilding_assignments_ = true;

    ui->tree_assignments->clear();

    const QString profile_id = selectedProfileId();

    // The tree shows the loaded assignments overlaid with the draft: what is checked here is
    // what Apply will send, not only what the router already holds.
    const QJsonArray effective = effectiveAssignments();

    QHash<qint64, QTreeWidgetItem*> workspace_items;
    QHash<qint64, QTreeWidgetItem*> group_items;

    const auto workspace_item_for = [this, &workspace_items, &effective,
                                     profile_id](qint64 workspace_id)
    {
        auto* item = workspace_items.value(workspace_id);
        if (item)
            return item;

        item = new QTreeWidgetItem(ui->tree_assignments);

        QString name;
        for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        {
            if (workspace.entry_id == workspace_id)
            {
                name = workspace.name;
                break;
            }
        }

        item->setIcon(0, QIcon(QStringLiteral(":/img/workspace.svg")));
        item->setText(0, name.isEmpty() ? tr("No workspace") : name);
        item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
        item->setData(0, Qt::UserRole,
                      QJsonObject{ { "node", "workspace" },
                                   { "workspace_id", workspace_id } });

        // The two columns name the defaults of the workspace by kind.
        const auto workspace_column = [this, &effective, workspace_id](const char* kind_name)
        {
            const RouterProfileParams::AssignmentNames names =
                RouterProfileParams::assignmentNamesForPlace(
                    effective, profiles_, QLatin1String(kScopeWorkspace),
                    QString::number(workspace_id), QLatin1String(kind_name));
            return names.assigned.isEmpty() ? QStringLiteral("—") : names.assigned.join(", ");
        };
        item->setText(1, workspace_column(kKindCredentials));
        item->setText(2, workspace_column(kKindHostConfig));
        item->setToolTip(1, item->text(1));
        item->setToolTip(2, item->text(2));

        workspace_items.insert(workspace_id, item);
        return item;
    };

    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        workspace_item_for(workspace.entry_id);

    // The folders under their workspace first, then nested by parent - a folder the user reads
    // is the folder it sits in, and the default of a folder reaches the folders inside it.
    for (const RouterGroup& group : std::as_const(groups_))
    {
        QTreeWidgetItem* root = workspace_item_for(group.workspace_id);

        auto* item = new QTreeWidgetItem(root);
        item->setIcon(0, QIcon(QStringLiteral(":/img/folder.svg")));
        item->setText(0, group.name);
        item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
        item->setData(0, Qt::UserRole,
                      QJsonObject{ { "node", "group" },
                                   { "workspace_id", group.workspace_id },
                                   { "group_id", group.entry_id } });
        group_items.insert(group.entry_id, item);
    }

    for (const RouterGroup& group : std::as_const(groups_))
    {
        QTreeWidgetItem* item = group_items.value(group.entry_id);
        QTreeWidgetItem* parent_item = group_items.value(group.parent_id);
        if (item && parent_item)
        {
            item->parent()->removeChild(item);
            parent_item->addChild(item);
        }
    }

    for (auto* item : group_items)
    {
        const QJsonObject node = item->data(0, Qt::UserRole).toJsonObject();
        const qint64 group_id = node.value("group_id").toInteger();
        const qint64 workspace_id = node.value("workspace_id").toInteger();

        // The two profile columns name what this folder takes: its own defaults first, then the
        // defaults of the folders above it and of its workspace - what its hosts would take if
        // none of them carried an assignment of their own, which is what the host column shows
        // next to it.
        const auto folder_column = [this, &effective, group_id,
                                    workspace_id](const char* kind_name)
        {
            const QList<RouterProfileParams::EffectiveProfile> in_effect =
                RouterProfileParams::effectiveProfiles(
                    effective, profiles_, QLatin1String(kScopeSpace), QString::number(group_id),
                    RouterProfileParams::spaceChainForFolder(groups_, group_id),
                    QStringList{ QString::number(workspace_id) }, QLatin1String(kind_name));

            return profileColumn(in_effect, QStringList());
        };

        const ProfileColumn credentials = folder_column(kKindCredentials);
        const ProfileColumn settings = folder_column(kKindHostConfig);

        item->setText(1, credentials.text);
        item->setText(2, settings.text);
        item->setToolTip(1, credentials.tooltip);
        item->setToolTip(2, settings.tooltip);
    }

    // The hosts under every folder they sit in. A host of several folders appears under each of
    // them: the assignment belongs to the host, not to the place it is shown at.
    for (const RouterHost& host : std::as_const(hosts_))
    {
        const QString host_id = hostIdToString(host.host_id);

        const auto add_host_item = [&](QTreeWidgetItem* parent, qint64 workspace_id,
                                       qint64 group_id, bool workspace_root)
        {
            auto* item = new QTreeWidgetItem(parent);
            item->setIcon(0, QIcon(host.online ? QStringLiteral(":/img/computer-online.svg")
                                               : QStringLiteral(":/img/computer-offline.svg")));
            item->setText(0, hostLabel(host));
            item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
            item->setData(0, Qt::UserRole,
                          QJsonObject{ { "node", "host" },
                                       { "host_id", host_id },
                                       { "workspace_id", workspace_id },
                                       { "group_id", group_id } });

            const RouterProfileParams::AssignmentKind kind =
                RouterProfileParams::assignmentKind(effective, profile_id,
                                                    QLatin1String(kScopeHost), host_id);

            // The two profile columns name what this host takes, by kind: its own assignments
            // first, then what it inherits up the chain of folders and from its workspace, in
            // the order the router resolves them. A profile the host is excluded from is not
            // taken and not listed - only the mark of the exclusion is, in the column of its
            // kind, as it always was.
            const auto host_column = [this, &effective, &host, &host_id](const char* kind_name)
            {
                const QList<RouterProfileParams::EffectiveProfile> in_effect =
                    RouterProfileParams::effectiveProfiles(
                        effective, profiles_, QLatin1String(kScopeHost), host_id,
                        RouterProfileParams::spaceChainForHost(groups_, host),
                        RouterProfileParams::workspaceChainForHost(host),
                        QLatin1String(kind_name));

                const RouterProfileParams::AssignmentNames names =
                    RouterProfileParams::assignmentNamesForPlace(
                        effective, profiles_, QLatin1String(kScopeHost), host_id,
                        QLatin1String(kind_name));

                return profileColumn(in_effect, names.excluded);
            };

            const ProfileColumn credentials = host_column(kKindCredentials);
            const ProfileColumn settings = host_column(kKindHostConfig);

            item->setText(1, credentials.text);
            item->setText(2, settings.text);
            item->setToolTip(1, credentials.tooltip);
            item->setToolTip(2, settings.tooltip);

            if (kind == RouterProfileParams::AssignmentKind::EXCLUDED)
            {
                const QBrush brush(QColor(QStringLiteral("#9e9e9e")));
                item->setForeground(0, brush);
                item->setForeground(1, brush);
                item->setForeground(2, brush);
            }

            if (workspace_root)
            {
                item->setToolTip(0, tr("This host sits in the root of its workspace: the "
                                       "default profiles of the workspace reach it."));
            }
        };

        if (host.memberships.isEmpty())
        {
            add_host_item(workspace_item_for(host.workspace_id), host.workspace_id, 0, true);
        }
        else
        {
            for (const QPair<qint64, qint64>& membership : host.memberships)
            {
                const qint64 workspace_id = membership.first;
                const qint64 group_id = membership.second;

                QTreeWidgetItem* parent = group_items.value(group_id);
                if (!parent)
                    parent = workspace_item_for(workspace_id);

                add_host_item(parent, workspace_id, group_id, group_id == 0);
            }
        }
    }

    ui->tree_assignments->expandAll();
    rebuilding_assignments_ = false;

    rebuildTransferLists();
    updateAssignmentButtons();
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::sourcePhrase(
    const RouterProfileParams::EffectiveProfile& entry) const
{
    QHash<qint64, RouterGroup> group_by_id;
    for (const RouterGroup& group : groups_)
        group_by_id.insert(group.entry_id, group);

    if (entry.source_scope == QLatin1String(kScopeSpace))
    {
        const auto it = group_by_id.constFind(entry.source_id.toLongLong());
        if (it == group_by_id.constEnd())
            return tr("from folder \"%1\"").arg(entry.source_id);

        // The whole path, not only the name: two workspaces can hold folders of one name, and
        // the tooltip has to say which of them the profile comes over from.
        QString path = folderPathOf(group_by_id, it->entry_id);

        const QString workspace = workspaceNameOf(workspaces_, it->workspace_id);
        if (!workspace.isEmpty())
            path = workspace + QLatin1String(" / ") + path;

        return tr("from folder \"%1\"").arg(path);
    }

    const QString name = workspaceNameOf(workspaces_, entry.source_id.toLongLong());
    return tr("from workspace \"%1\"").arg(name.isEmpty() ? entry.source_id : name);
}

//--------------------------------------------------------------------------------------------------
RouterProfilesWidget::ProfileColumn RouterProfilesWidget::profileColumn(
    const QList<RouterProfileParams::EffectiveProfile>& in_effect, const QStringList& excluded) const
{
    QStringList texts;
    QStringList tips;

    for (const RouterProfileParams::EffectiveProfile& entry : in_effect)
    {
        // The mark is a single character on purpose: the three columns take a fixed share of
        // the viewport, and a "(from ...)" suffix on every inherited name would push the rest
        // of them out of the column. What the mark stands for is spelled out in the tooltip.
        const QString name =
            entry.own ? entry.profile_name : QStringLiteral("*") + entry.profile_name;

        texts.append(name);
        tips.append(entry.own || entry.source_id.isEmpty()
                        ? name
                        : name + QLatin1String(" — ") + sourcePhrase(entry));
    }

    if (!excluded.isEmpty())
    {
        texts.append(tr("Excluded"));
        tips.append(tr("Excluded"));
    }

    ProfileColumn column;
    column.text = texts.isEmpty() ? QStringLiteral("—") : texts.join(QStringLiteral(", "));
    column.tooltip = tips.isEmpty() ? column.text : tips.join(QStringLiteral("\n"));
    return column;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::rebuildApply()
{
    const QSignalBlocker blocker(ui->tree_apply);
    ui->tree_apply->clear();

    QHash<QString, QString> host_labels;
    for (const RouterHost& host : std::as_const(hosts_))
        host_labels.insert(hostIdToString(host.host_id), hostLabel(host));

    QHash<QString, QString> profile_names;
    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();
        profile_names.insert(profile.value("id").toString(),
                             profile.value("name").toString());
    }

    for (const QJsonValue& value : apply_)
    {
        const QJsonObject row = value.toObject();
        const QString host_id = row.value("host_id").toString();
        const QString profile_id = row.value("profile_id").toString();
        const QString state = row.value("state").toString();
        const QString detail = row.value("detail").toString();

        auto* item = new QTreeWidgetItem(ui->tree_apply);
        const auto known = host_labels.constFind(host_id);
        item->setText(0, known != host_labels.constEnd()
                             ? QStringLiteral("%1 (%2)").arg(*known, host_id)
                             : host_id);
        item->setText(1, profile_names.value(profile_id, profile_id));
        item->setText(3, QStringLiteral("v%1").arg(row.value("version").toInteger()));

        const qint64 last_attempt = row.value("last_attempt").toInteger();
        item->setText(4, last_attempt > 0
                             ? QDateTime::fromSecsSinceEpoch(last_attempt, Qt::LocalTime)
                                   .toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                             : QStringLiteral("—"));

        item->setText(5, detail);

        if (state == QLatin1String("applied"))
        {
            item->setIcon(2, QIcon(QStringLiteral(":/img/done.svg")));
            item->setText(2, tr("Applied"));
            item->setForeground(2, QBrush(QColor(QStringLiteral("#2e7d32"))));
        }
        else if (state == QLatin1String("error"))
        {
            item->setIcon(2, QIcon(QStringLiteral(":/img/cancel.svg")));
            item->setText(2, tr("Error"));
            item->setForeground(2, QBrush(QColor(QStringLiteral("#c62828"))));
        }
        else if (state == QLatin1String("unapply"))
        {
            // The profile stopped applying to this host and its users are owed removal - a
            // state of its own, not a pending application.
            item->setText(2, tr("Unapply"));
            item->setForeground(2, QBrush(QColor(QStringLiteral("#ef6c00"))));
        }
        else
        {
            // "pending" - and anything else the journal may grow - is waiting to be sent.
            item->setText(2, tr("Pending"));
            item->setForeground(2, QBrush(QColor(QStringLiteral("#b58900"))));
        }

        if (!detail.isEmpty())
        {
            item->setToolTip(2, detail);
            item->setToolTip(5, detail);
        }
        item->setToolTip(0, host_id);
        item->setToolTip(1, profile_id);
    }
}

//--------------------------------------------------------------------------------------------------
QJsonObject RouterProfilesWidget::selectedProfile() const
{
    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();
        if (profile.value("id").toString() == selected_profile_id_)
            return profile;
    }

    return QJsonObject();
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::selectedProfileId() const
{
    return selected_profile_id_;
}

//--------------------------------------------------------------------------------------------------
QJsonObject RouterProfilesWidget::nodeData(const QTreeWidgetItem* item) const
{
    if (!item)
        return QJsonObject();

    return item->data(0, Qt::UserRole).toJsonObject();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::updateAssignmentButtons()
{
    const QJsonObject node = nodeData(ui->tree_assignments->currentItem());
    const bool has_profile = !selected_profile_id_.isEmpty();

    ui->button_exclude->setEnabled(has_profile && node.value("node").toString() ==
                                                  QLatin1String("host"));
}

//--------------------------------------------------------------------------------------------------
// The two transfer lists under the tree: every place of the section (workspaces, folders,
// hosts) stands on the side its assignment to the selected profile is on - assigned places on
// the right, the rest on the left. An excluded host stands on the left, marked so: moving it
// right assigns it explicitly, which replaces the exclusion, like the tree actions did.
void RouterProfilesWidget::rebuildTransferLists()
{
    const QSignalBlocker unassigned_blocker(ui->list_unassigned);
    const QSignalBlocker assigned_blocker(ui->list_assigned);

    ui->list_unassigned->clear();
    ui->list_assigned->clear();

    if (selected_profile_id_.isEmpty())
    {
        updateTransferButtons();
        return;
    }

    const QJsonArray effective = effectiveAssignments();

    const auto add_place = [this, &effective](const QJsonObject& node, const QString& label,
                                              bool assigned)
    {
        auto* item = new QListWidgetItem(label,
                                         assigned ? ui->list_assigned : ui->list_unassigned);
        item->setData(Qt::UserRole, node);
    };

    const auto assigned_kind = [this, &effective](const char* scope, const QString& scope_id)
    {
        return RouterProfileParams::assignmentKind(effective, selected_profile_id_,
                                                  QLatin1String(scope), scope_id);
    };

    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
    {
        const RouterProfileParams::AssignmentKind kind = assigned_kind(
            kScopeWorkspace, QString::number(workspace.entry_id));

        add_place(QJsonObject{ { "node", "workspace" },
                               { "workspace_id", workspace.entry_id } },
                  workspace.name, kind == RouterProfileParams::AssignmentKind::WORKSPACE);
    }

    // The path of a folder for its label: the workspace and the parent folders above it, so
    // two folders of one name in different places stay apart.
    QHash<qint64, RouterGroup> group_by_id;
    for (const RouterGroup& group : std::as_const(groups_))
        group_by_id.insert(group.entry_id, group);

    for (const RouterGroup& group : std::as_const(groups_))
    {
        const RouterProfileParams::AssignmentKind kind =
            assigned_kind(kScopeSpace, QString::number(group.entry_id));

        QString label = folderPathOf(group_by_id, group.entry_id);

        for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        {
            if (workspace.entry_id == group.workspace_id)
                label = workspace.name + QLatin1String(" / ") + label;
        }

        add_place(QJsonObject{ { "node", "group" },
                               { "workspace_id", group.workspace_id },
                               { "group_id", group.entry_id } },
                  label, kind == RouterProfileParams::AssignmentKind::SPACE);
    }

    for (const RouterHost& host : std::as_const(hosts_))
    {
        const QString host_id = hostIdToString(host.host_id);
        const RouterProfileParams::AssignmentKind kind = assigned_kind(kScopeHost, host_id);

        QString label = hostLabel(host);
        QString context;

        if (!host.memberships.isEmpty())
        {
            const QPair<qint64, qint64>& membership = host.memberships.first();

            for (const RouterWorkspace& workspace : std::as_const(workspaces_))
            {
                if (workspace.entry_id == membership.first)
                    context = workspace.name;
            }

            if (membership.second > 0)
            {
                const QString path = folderPathOf(group_by_id, membership.second);
                if (!path.isEmpty())
                    context = context.isEmpty() ? path
                                                : context + QLatin1String(" / ") + path;
            }
        }
        else
        {
            for (const RouterWorkspace& workspace : std::as_const(workspaces_))
            {
                if (workspace.entry_id == host.workspace_id)
                    context = workspace.name;
            }
        }

        if (!context.isEmpty())
            label += QStringLiteral(" — ") + context;

        if (kind == RouterProfileParams::AssignmentKind::EXCLUDED)
            label += tr(" (excluded)");

        const QPair<qint64, qint64> membership =
            host.memberships.isEmpty() ? QPair<qint64, qint64>(host.workspace_id, 0)
                                       : host.memberships.first();

        add_place(QJsonObject{ { "node", "host" },
                               { "host_id", host_id },
                               { "workspace_id", membership.first },
                               { "group_id", membership.second } },
                  label, kind == RouterProfileParams::AssignmentKind::HOST);
    }

    updateTransferButtons();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::updateTransferButtons()
{
    ui->button_transfer_right->setEnabled(!selected_profile_id_.isEmpty() &&
                                          !ui->list_unassigned->selectedItems().isEmpty());
    ui->button_transfer_left->setEnabled(!selected_profile_id_.isEmpty() &&
                                         !ui->list_assigned->selectedItems().isEmpty());
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::assignNode(const QJsonObject& node, bool is_default, bool excluded)
{
    if (selected_profile_id_.isEmpty())
        return;

    const QJsonObject profile = selectedProfile();
    const QString node_kind = node.value("node").toString();
    const bool is_group = node_kind == QLatin1String("group");
    const bool is_workspace = node_kind == QLatin1String("workspace");

    RouterProfileDraft::Entry entry;
    entry.operation = RouterProfileDraft::Operation::ASSIGN;
    entry.profile_id = selected_profile_id_;
    entry.profile_name = profile.value("name").toString();
    entry.profile_kind = profile.value("kind").toString();
    entry.scope = QLatin1String(is_group        ? kScopeSpace
                                : is_workspace ? kScopeWorkspace
                                               : kScopeHost);
    entry.scope_id = is_group        ? QString::number(node.value("group_id").toInteger())
                     : is_workspace ? QString::number(node.value("workspace_id").toInteger())
                                    : node.value("host_id").toString();
    entry.is_default = is_default;
    entry.excluded = excluded;
    entry.users = profileUserNames(profile);
    entry.disabled_users = payloadDisabledUserNames(profile.value("payload"));

    if (is_group)
    {
        for (const RouterGroup& group : std::as_const(groups_))
        {
            if (group.entry_id == node.value("group_id").toInteger())
                entry.target_label = group.name;
        }
    }
    else if (is_workspace)
    {
        for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        {
            if (workspace.entry_id == node.value("workspace_id").toInteger())
                entry.target_label = workspace.name;
        }
    }
    else
    {
        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == entry.scope_id)
                entry.target_label = hostLabel(host);
        }
    }
    if (entry.target_label.isEmpty())
        entry.target_label = entry.scope_id;

    draft_.stage(entry);

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::unassignNode(const QJsonObject& node)
{
    if (selected_profile_id_.isEmpty())
        return;

    const QJsonObject profile = selectedProfile();
    const QString node_kind = node.value("node").toString();
    const bool is_group = node_kind == QLatin1String("group");
    const bool is_workspace = node_kind == QLatin1String("workspace");

    RouterProfileDraft::Entry entry;
    entry.operation = RouterProfileDraft::Operation::UNASSIGN;
    entry.profile_id = selected_profile_id_;
    entry.profile_name = profile.value("name").toString();
    entry.profile_kind = profile.value("kind").toString();
    entry.scope = QLatin1String(is_group        ? kScopeSpace
                                : is_workspace ? kScopeWorkspace
                                               : kScopeHost);
    entry.scope_id = is_group        ? QString::number(node.value("group_id").toInteger())
                     : is_workspace ? QString::number(node.value("workspace_id").toInteger())
                                    : node.value("host_id").toString();
    entry.users = profileUserNames(profile);
    entry.disabled_users = payloadDisabledUserNames(profile.value("payload"));

    if (is_group)
    {
        for (const RouterGroup& group : std::as_const(groups_))
        {
            if (group.entry_id == node.value("group_id").toInteger())
                entry.target_label = group.name;
        }
    }
    else if (is_workspace)
    {
        for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        {
            if (workspace.entry_id == node.value("workspace_id").toInteger())
                entry.target_label = workspace.name;
        }
    }
    else
    {
        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == entry.scope_id)
                entry.target_label = hostLabel(host);
        }
    }
    if (entry.target_label.isEmpty())
        entry.target_label = entry.scope_id;

    draft_.stage(entry);

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onProfileCurrentChanged(QTreeWidgetItem* current,
                                                   QTreeWidgetItem* /* previous */)
{
    selected_profile_id_ = current ? current->data(0, Qt::UserRole).toString() : QString();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onNewProfile()
{
    AutoQPointer<RouterProfileEditDialog> dialog(new RouterProfileEditDialog(
        true, QLatin1String(kKindCredentials), QString(), QJsonArray(), this, profiles_));
    if (dialog->exec() != QDialog::Accepted)
        return;

    QJsonObject params;
    params.insert("kind", dialog->profileKind());
    params.insert("name", dialog->profileName());
    params.insert("payload", dialog->profilePayload());

    RouterProfileDraft::Entry entry;
    entry.operation = RouterProfileDraft::Operation::ADD;
    entry.profile_name = dialog->profileName();
    entry.profile_kind = dialog->profileKind();
    entry.params = params;
    if (entry.profile_kind == QLatin1String(kKindCredentials))
    {
        entry.users = payloadUserNames(dialog->profilePayload());
        entry.disabled_users = payloadDisabledUserNames(dialog->profilePayload());
    }

    draft_.stage(entry);
    updateDraftButtons();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onEditProfile()
{
    const QJsonObject profile = selectedProfile();
    if (profile.isEmpty())
        return;

    // A profile already edited in this draft opens from its staged text, not the router's -
    // the second edit continues the first instead of restarting from the loaded state.
    const RouterProfileDraft::Entry* staged = draft_.findModify(profile.value("id").toString());
    const QString initial_name =
        staged ? staged->params.value("name").toString() : profile.value("name").toString();
    const QJsonValue initial_payload = staged ? staged->params.value("payload")
                                              : profile.value("payload");

    AutoQPointer<RouterProfileEditDialog> dialog(new RouterProfileEditDialog(
        false, profile.value("kind").toString(), initial_name, initial_payload, this, profiles_,
        profile.value("id").toString()));
    if (dialog->exec() != QDialog::Accepted)
        return;

    RouterProfileDraft::Entry entry;
    entry.operation = RouterProfileDraft::Operation::MODIFY;
    entry.profile_id = profile.value("id").toString();
    entry.profile_name = dialog->profileName();
    entry.profile_kind = profile.value("kind").toString();
    entry.base_version = profile.value("version").toInteger();
    entry.params = RouterProfileParams::modifyParams(
        entry.profile_id, entry.base_version, dialog->profileName(), dialog->profilePayload());
    entry.previous_users = payloadUserNames(initial_payload);
    entry.previous_payload = initial_payload.toObject();

    if (entry.profile_kind == QLatin1String(kKindCredentials))
    {
        entry.users = payloadUserNames(dialog->profilePayload());
        entry.disabled_users = payloadDisabledUserNames(dialog->profilePayload());
    }
    else
    {
        entry.users = profileUserNames(profile);
    }

    draft_.stage(entry);
    updateDraftButtons();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onDeleteProfile()
{
    const QJsonObject profile = selectedProfile();
    if (profile.isEmpty())
        return;

    // No question here: the deletion is staged, and the Apply confirmation lists it with the
    // warning that its assignments go. Discard takes it back.
    RouterProfileDraft::Entry entry;
    entry.operation = RouterProfileDraft::Operation::REMOVE;
    entry.profile_id = profile.value("id").toString();
    entry.profile_name = profile.value("name").toString();
    entry.profile_kind = profile.value("kind").toString();
    entry.users = profileUserNames(profile);
    entry.disabled_users = payloadDisabledUserNames(profile.value("payload"));

    draft_.stage(entry);

    updateDraftButtons();
    rebuildProfilesList();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onSnapshotPressed()
{
    if (hosts_.isEmpty())
    {
        MsgBox::warning(this, tr("No host is known to the router yet."));
        return;
    }

    RouterSession* session = RouterController::session();
    if (!session)
    {
        MsgBox::warning(this, tr("No session to the router."));
        return;
    }

    QStringList labels;
    for (const RouterHost& host : std::as_const(hosts_))
        labels.append(hostLabel(host));

    // The row and not the text: two hosts can carry the same label, and the static getItem()
    // hands back only the string the user picked - matching that string back would take the
    // first of the two and save the users of the wrong host. The same dialog, driven by hand,
    // lets the row be read straight off the combo box.
    QInputDialog dialog(this);
    dialog.setInputMode(QInputDialog::TextInput);
    dialog.setWindowTitle(tr("Save current host users as profile"));
    dialog.setLabelText(tr("Host:"));
    dialog.setComboBoxItems(labels);
    dialog.setComboBoxEditable(false);

    if (dialog.exec() != QDialog::Accepted)
        return;

    const QComboBox* combo = dialog.findChild<QComboBox*>();
    const int index = combo ? combo->currentIndex() : labels.indexOf(dialog.textValue());
    if (index < 0 || index >= hosts_.size())
        return;

    const RouterHost host = hosts_.at(index);
    const QString label = hostLabel(host);

    session->setHostConfig(host.host_id, proto::router::kCommandHostGetUsers, "{}",
        { this, [this, host, label](const proto::router::HostResult& result)
    {
        if (result.error_code() != proto::router::kErrorOk)
        {
            MsgBox::warning(this, tr("The host did not answer: %1")
                .arg(QString::fromStdString(result.error_code())));
            return;
        }

        const QJsonDocument doc =
            QJsonDocument::fromJson(QString::fromStdString(result.result()).toUtf8());

        const QJsonArray users =
            RouterProfileParams::usersFromHostUsers(QJsonValue(doc.array()));
        if (users.isEmpty())
        {
            // An old host does not report the salt and verifier of its users, and without them
            // there is nothing a credentials profile could be built from.
            MsgBox::warning(this, tr("The host did not report its users with their credentials. "
                                     "A snapshot needs a host that reports them."));
            return;
        }

        const QString default_name = !host.display_name.isEmpty() ? host.display_name
                                                                  : label;

        bool name_ok = false;
        const QString name = QInputDialog::getText(
            this, tr("Save current host users as profile"), tr("Profile name:"),
            QLineEdit::Normal, default_name, &name_ok);
        if (!name_ok)
            return;

        const QString trimmed_name = name.trimmed();
        if (trimmed_name.isEmpty())
        {
            MsgBox::warning(this, tr("The profile name can not be empty."));
            return;
        }

        QJsonObject params;
        params.insert("kind", QLatin1String(kKindCredentials));
        params.insert("name", trimmed_name);
        params.insert("payload", users);

        // The snapshot and its assignment to this host are staged like everything else in the
        // section: the assignment carries no profile id yet (the creation in the same draft
        // assigns it at send time, by name).
        QStringList snapshot_users;
        QStringList snapshot_disabled;
        for (const QJsonValue& value : users)
        {
            snapshot_users.append(value.toObject().value("name").toString());
            if (!(value.toObject().value("flags").toInteger() & 1))
                snapshot_disabled.append(value.toObject().value("name").toString());
        }

        RouterProfileDraft::Entry add_entry;
        add_entry.operation = RouterProfileDraft::Operation::ADD;
        add_entry.profile_name = trimmed_name;
        add_entry.profile_kind = QLatin1String(kKindCredentials);
        add_entry.params = params;
        add_entry.users = snapshot_users;
        add_entry.disabled_users = snapshot_disabled;
        draft_.stage(add_entry);

        RouterProfileDraft::Entry assign_entry;
        assign_entry.operation = RouterProfileDraft::Operation::ASSIGN;
        assign_entry.profile_name = trimmed_name;
        assign_entry.profile_kind = QLatin1String(kKindCredentials);
        assign_entry.scope = QLatin1String(kScopeHost);
        assign_entry.scope_id = hostIdToString(host.host_id);
        assign_entry.target_label = label;
        assign_entry.users = snapshot_users;
        assign_entry.disabled_users = snapshot_disabled;
        draft_.stage(assign_entry);

        updateDraftButtons();

        MsgBox::information(this,
            tr("The profile is in the draft. Press Apply to save it on the router."));
    } });
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onAssignmentCurrentChanged(QTreeWidgetItem* /* current */,
                                                      QTreeWidgetItem* /* previous */)
{
    updateAssignmentButtons();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onTransferSelectionChanged()
{
    updateTransferButtons();
}

//--------------------------------------------------------------------------------------------------
// The nodes of the selected items of a transfer list, taken before any staging rebuilds the
// lists (and with them the items) from under the loop.
static QList<QJsonObject> selectedNodes(QListWidget* list)
{
    QList<QJsonObject> nodes;

    for (const QListWidgetItem* item : list->selectedItems())
        nodes.append(item->data(Qt::UserRole).toJsonObject());

    return nodes;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onTransferRightPressed()
{
    // A folder and a workspace are both defaults: moving either right assigns the selected
    // profile as its default, moving a host right assigns it explicitly.
    for (const QJsonObject& node : selectedNodes(ui->list_unassigned))
    {
        const QString node_kind = node.value("node").toString();

        if (node_kind == QLatin1String("group") || node_kind == QLatin1String("workspace"))
            assignNode(node, true, false);
        else if (node_kind == QLatin1String("host"))
            assignNode(node, false, false);
    }
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onTransferLeftPressed()
{
    for (const QJsonObject& node : selectedNodes(ui->list_assigned))
        unassignNode(node);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onExcludePressed()
{
    const QJsonObject node = nodeData(ui->tree_assignments->currentItem());
    if (node.value("node").toString() != QLatin1String("host"))
        return;

    const RouterHost* host = nullptr;
    for (const RouterHost& candidate : std::as_const(hosts_))
    {
        if (hostIdToString(candidate.host_id) == node.value("host_id").toString())
        {
            host = &candidate;
            break;
        }
    }

    // One row per profile and host on the router: excluding the host replaces an explicit
    // assignment of the same profile, and the two can never stand together.
    if (MsgBox::question(this,
            tr("Exclude %1 from the selected host profile? An excluded host is also not "
               "assigned explicitly - the two can not stand together.")
                .arg(host ? hostLabel(*host) : node.value("host_id").toString())) != MsgBox::Yes)
    {
        return;
    }

    assignNode(node, false, true);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onAssignmentContextMenu(const QPoint& pos)
{
    QTreeWidgetItem* item = ui->tree_assignments->itemAt(pos);
    if (!item)
        return;

    ui->tree_assignments->setCurrentItem(item);

    const QJsonObject node = nodeData(item);

    // Assigning and removing live in the transfer lists under the tree now; the menu keeps the
    // two actions they can not express - excluding a host, and putting a host back to whatever
    // inherits the selected profile.
    if (selected_profile_id_.isEmpty() || node.value("node").toString() != QLatin1String("host"))
        return;

    AutoQPointer<QMenu> menu(new QMenu(this));

    QAction* action_reset = menu->addAction(tr("Reset to inherited"));
    action_reset->setEnabled(canResetToInherited(node));

    QAction* action_exclude = menu->addAction(tr("Exclude host"));

    const QAction* chosen = menu->exec(ui->tree_assignments->viewport()->mapToGlobal(pos));
    if (chosen == action_exclude)
        onExcludePressed();
    else if (chosen == action_reset)
        onResetToInheritedPressed();
}

//--------------------------------------------------------------------------------------------------
bool RouterProfilesWidget::canResetToInherited(const QJsonObject& node) const
{
    if (selected_profile_id_.isEmpty() || node.value("node").toString() != QLatin1String("host"))
        return false;

    // Only a host that carries an explicit assignment of the selected profile has anything to
    // reset, and only the state the tree shows counts: an assignment already staged for
    // removal is not one, and an exclusion is a row of its own that this action does not take
    // off (that is what "Exclude host" is for).
    return RouterProfileParams::assignmentKind(effectiveAssignments(), selected_profile_id_,
                                               QLatin1String(kScopeHost),
                                               node.value("host_id").toString()) ==
           RouterProfileParams::AssignmentKind::HOST;
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::resetToInheritedText(const QString& host_id) const
{
    const RouterHost* host = nullptr;
    for (const RouterHost& candidate : std::as_const(hosts_))
    {
        if (hostIdToString(candidate.host_id) == host_id)
        {
            host = &candidate;
            break;
        }
    }

    const QString host_label = host ? hostLabel(*host) : host_id;
    const QJsonObject profile = selectedProfile();
    const QString profile_name = profile.value("name").toString();

    // What the host gets for this profile once the explicit assignment is gone: the same
    // resolution the columns show, but over the assignments without that one row - so the
    // question and the tree after the staging can not disagree about where the profile comes
    // over from. A profile the host would simply keep taking from a folder above is named
    // there; one it would stop taking altogether is not.
    QJsonArray without = effectiveAssignments();
    for (int i = without.size() - 1; i >= 0; --i)
    {
        const QJsonObject row = without.at(i).toObject();
        if (row.value("profile_id").toString() == selected_profile_id_ &&
            row.value("scope").toString() == QLatin1String(kScopeHost) &&
            row.value("scope_id").toString() == host_id && !row.value("excluded").toBool())
        {
            without.removeAt(i);
        }
    }

    QString source;
    if (host)
    {
        const QList<RouterProfileParams::EffectiveProfile> in_effect =
            RouterProfileParams::effectiveProfiles(
                without, profiles_, QLatin1String(kScopeHost), host_id,
                RouterProfileParams::spaceChainForHost(groups_, *host),
                RouterProfileParams::workspaceChainForHost(*host),
                profile.value("kind").toString());

        for (const RouterProfileParams::EffectiveProfile& entry : in_effect)
        {
            if (entry.profile_id == selected_profile_id_)
            {
                source = sourcePhrase(entry);
                break;
            }
        }
    }

    QString text;
    if (source.isEmpty())
    {
        text = tr("Reset %1 to the profile it inherits?\n"
                  "After the reset the host will stop getting the profile \"%2\".")
                   .arg(host_label, profile_name);
    }
    else
    {
        text = tr("Reset %1 to the profile it inherits?\n"
                  "After the reset the host will get the profile \"%2\" (%3).")
                   .arg(host_label, profile_name, source);
    }

    // The router keeps at most one row per profile and host, so an exclusion and an explicit
    // assignment can not stand together - but the loaded row can still be the exclusion while
    // the draft already replaced it with an assignment. The reset takes the assignment off and
    // leaves the exclusion where it is; the two facts are both worth saying.
    bool excluded = false;
    for (const QJsonValue& value : assignments_)
    {
        const QJsonObject assignment = value.toObject();
        if (assignment.value("profile_id").toString() == selected_profile_id_ &&
            assignment.value("scope").toString() == QLatin1String(kScopeHost) &&
            assignment.value("scope_id").toString() == host_id &&
            assignment.value("excluded").toBool())
        {
            excluded = true;
            break;
        }
    }

    if (excluded)
        text += tr("\nThe host is excluded from this profile; the exclusion stays.");

    return text;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onResetToInheritedPressed()
{
    const QJsonObject node = nodeData(ui->tree_assignments->currentItem());
    if (!canResetToInherited(node))
        return;

    if (MsgBox::question(this, resetToInheritedText(node.value("host_id").toString())) !=
        MsgBox::Yes)
    {
        return;
    }

    stageResetToInherited(node);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::stageResetToInherited(const QJsonObject& node)
{
    // The record the transfer to the left stages, by name: Apply and the router see one and the
    // same thing under two names, and a test pins the two to each other.
    unassignNode(node);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onRefreshPressed()
{
    fetchProfileList();
    fetchTreeData();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onApplyTimerTick()
{
    // One fetch at a time: a tick that lands while the previous list is still on its way is
    // skipped, the next one picks the state up.
    if (!shown_ || profile_list_in_flight_)
        return;

    fetchProfileList();
}

//--------------------------------------------------------------------------------------------------
QJsonArray RouterProfilesWidget::effectiveAssignments() const
{
    QJsonArray result = assignments_;

    const auto erase_row = [&result](const QString& profile_id, const QString& scope,
                                     const QString& scope_id)
    {
        for (int i = result.size() - 1; i >= 0; --i)
        {
            const QJsonObject row = result.at(i).toObject();
            if (row.value("profile_id").toString() == profile_id &&
                row.value("scope").toString() == scope &&
                row.value("scope_id").toString() == scope_id)
            {
                result.removeAt(i);
            }
        }
    };

    for (const RouterProfileDraft::Entry& entry : draft_.entries())
    {
        switch (entry.operation)
        {
            case RouterProfileDraft::Operation::ASSIGN:
            {
                if (entry.profile_id.isEmpty())
                    break; // a profile created in this draft - not on the router yet

                erase_row(entry.profile_id, entry.scope, entry.scope_id);
                result.append(QJsonObject{ { "profile_id", entry.profile_id },
                                           { "scope", entry.scope },
                                           { "scope_id", entry.scope_id },
                                           { "is_default", entry.is_default },
                                           { "excluded", entry.excluded } });
                break;
            }
            case RouterProfileDraft::Operation::UNASSIGN:
            {
                erase_row(entry.profile_id, entry.scope, entry.scope_id);
                break;
            }
            case RouterProfileDraft::Operation::REMOVE:
            {
                for (int i = result.size() - 1; i >= 0; --i)
                {
                    if (result.at(i).toObject().value("profile_id").toString() ==
                        entry.profile_id)
                    {
                        result.removeAt(i);
                    }
                }
                break;
            }
            case RouterProfileDraft::Operation::ADD:
            case RouterProfileDraft::Operation::MODIFY:
            {
                break;
            }
        }
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
RouterProfileDraft::DescribeContext RouterProfilesWidget::buildDescribeContext() const
{
    RouterProfileDraft::DescribeContext context;

    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();
        const QString id = profile.value("id").toString();
        context.profile_names.insert(id, profile.value("name").toString());
        context.profile_kinds.insert(id, profile.value("kind").toString());
        context.profile_users.insert(id, profileUserNames(profile));
    }

    QHash<qint64, qint64> group_parent;
    for (const RouterGroup& group : std::as_const(groups_))
    {
        group_parent.insert(group.entry_id, group.parent_id);
        context.scope_labels.insert(QStringLiteral("space:%1").arg(group.entry_id), group.name);
    }

    // The chain of folders of one host: every membership's group and its parents.
    const auto chain_of = [&group_parent](const RouterHost& host)
    {
        QSet<qint64> chain;
        for (const QPair<qint64, qint64>& membership : host.memberships)
        {
            qint64 group_id = membership.second;
            for (int depth = 0; group_id > 0 && depth < 64; ++depth)
            {
                chain.insert(group_id);
                group_id = group_parent.value(group_id, 0);
            }
        }
        return chain;
    };

    for (const RouterGroup& group : std::as_const(groups_))
    {
        QStringList labels;
        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (chain_of(host).contains(group.entry_id))
                labels.append(hostLabel(host));
        }
        context.scope_hosts.insert(QStringLiteral("space:%1").arg(group.entry_id), labels);
    }

    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
    {
        const QString key = QStringLiteral("workspace:%1").arg(workspace.entry_id);
        context.scope_labels.insert(key, workspace.name);

        QStringList labels;
        for (const RouterHost& host : std::as_const(hosts_))
        {
            bool member = host.memberships.isEmpty() && host.workspace_id == workspace.entry_id;

            for (const QPair<qint64, qint64>& membership : host.memberships)
                member = member || membership.first == workspace.entry_id;

            if (member)
                labels.append(hostLabel(host));
        }

        context.scope_hosts.insert(key, labels);
    }

    for (const RouterHost& host : std::as_const(hosts_))
    {
        const QString key = QStringLiteral("host:%1").arg(hostIdToString(host.host_id));
        context.scope_labels.insert(key, hostLabel(host));
        context.scope_hosts.insert(key, { hostLabel(host) });
    }

    // The hosts every profile reaches today: its explicit hosts and the hosts of its default
    // folders, minus the hosts that excluded it.
    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();
        const QString profile_id = profile.value("id").toString();

        QSet<QString> labels;
        QSet<QString> excluded_hosts;

        for (const QJsonValue& row_value : assignments_)
        {
            const QJsonObject row = row_value.toObject();
            if (row.value("profile_id").toString() != profile_id)
                continue;

            const QString key = row.value("scope").toString() + QLatin1Char(':') +
                                row.value("scope_id").toString();

            if (row.value("scope").toString() == QLatin1String(kScopeHost) &&
                row.value("excluded").toBool())
            {
                excluded_hosts.insert(key);
                continue;
            }

            if (row.value("scope").toString() == QLatin1String(kScopeSpace) &&
                !row.value("is_default").toBool())
            {
                continue;
            }

            for (const QString& label : context.scope_hosts.value(key))
                labels.insert(label);
        }

        QStringList reached;
        for (const RouterHost& host : std::as_const(hosts_))
        {
            const QString key = QStringLiteral("host:%1").arg(hostIdToString(host.host_id));
            if (labels.contains(hostLabel(host)) && !excluded_hosts.contains(key))
                reached.append(hostLabel(host));
        }

        context.profile_hosts.insert(profile_id, reached);
    }

    return context;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::updateDraftButtons()
{
    const int count = draft_.size();

    // A run in flight owns the draft: it sends the entries it snapshotted and takes them out
    // of the draft as the router answers. Both buttons stay off for as long as it stands, so
    // a second Apply cannot take a second snapshot of the same entries and a Discard cannot
    // empty the draft underneath a run that is still sending it.
    const bool usable = count > 0 && !draft_run_in_flight_;

    ui->button_apply->setEnabled(usable);
    ui->button_apply->setText(count > 0 ? tr("Apply (%1)").arg(count) : tr("Apply"));
    ui->button_discard->setEnabled(usable);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::endDraftRun()
{
    draft_run_in_flight_ = false;
    updateDraftButtons();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onApplyPressed()
{
    if (draft_.isEmpty())
        return;

    AutoQPointer<RouterProfileApplyDialog> dialog(new RouterProfileApplyDialog(
        draft_.orderedEntries(), buildDescribeContext(), this));
    if (dialog->exec() != QDialog::Accepted)
        return;

    sendDraftEntries();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onDiscardPressed()
{
    if (draft_.isEmpty())
        return;

    if (MsgBox::question(this, tr("Discard all staged changes?")) != MsgBox::Yes)
        return;

    draft_.clear();
    updateDraftButtons();
    rebuildProfilesList();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::sendDraftEntries()
{
    const auto entries = std::make_shared<QList<RouterProfileDraft::Entry>>(
        draft_.orderedEntries());
    if (entries->isEmpty())
        return;

    // The run owns the draft until it stops: Apply and Discard go off with the flag and come
    // back with endDraftRun, which every path of the run calls - the last entry, a refusal,
    // a lost connection.
    draft_run_in_flight_ = true;
    updateDraftButtons();

    // The ids the router assigned to profiles created by this run, by name - an assignment of
    // such a profile carries no id of its own until its creation has answered.
    const auto created_ids = std::make_shared<QHash<QString, QString>>();

    const auto send_next = std::make_shared<std::function<void(size_t)>>();
    // The chain holds only a weak reference to its own holder: a strong one is a cycle that
    // never drops, one leaked block per Apply. While an answer is on its way the strong
    // reference lives in the callback waiting for it, so the chain cannot die mid-run and
    // dies by itself when the run is over.
    const std::weak_ptr<std::function<void(size_t)>> weak_next = send_next;
    *send_next = [this, entries, created_ids, weak_next](size_t index)
    {
        if (index >= static_cast<size_t>(entries->size()))
        {
            endDraftRun();
            fetchProfileList();
            return;
        }

        const RouterProfileDraft::Entry entry = entries->at(static_cast<int>(index));

        QString resolved_id = entry.profile_id;
        if (resolved_id.isEmpty())
            resolved_id = created_ids->value(entry.profile_name);

        const char* command_name = nullptr;
        QString failure_title;
        switch (entry.operation)
        {
            case RouterProfileDraft::Operation::ADD:
            {
                command_name = proto::router::kCommandProfileAdd;
                failure_title = tr("Failed to save the host profile: %1");
                break;
            }
            case RouterProfileDraft::Operation::MODIFY:
            {
                command_name = proto::router::kCommandProfileModify;
                failure_title = tr("Failed to save the host profile: %1");
                break;
            }
            case RouterProfileDraft::Operation::REMOVE:
            {
                command_name = proto::router::kCommandProfileDelete;
                failure_title = tr("Failed to delete the host profile: %1");
                break;
            }
            case RouterProfileDraft::Operation::ASSIGN:
            {
                command_name = proto::router::kCommandProfileAssign;
                failure_title = tr("Failed to assign the host profile: %1");
                break;
            }
            case RouterProfileDraft::Operation::UNASSIGN:
            {
                command_name = proto::router::kCommandProfileUnassign;
                failure_title = tr("Failed to remove the assignment: %1");
                break;
            }
        }

        // What keeps the chain alive while this answer is on its way.
        const std::shared_ptr<std::function<void(size_t)>> keep_alive = weak_next.lock();

        // A failure inside sendProfileCommand is shown there and the run stops: the entry that
        // failed and everything after it stay in the draft, the sent ones are already out.
        sendProfileCommand(command_name, RouterProfileDraft::paramsOf(entry, resolved_id),
            [this, keep_alive, entries, created_ids, index, entry](const QJsonObject& root)
        {
            if (entry.operation == RouterProfileDraft::Operation::ADD)
                (*created_ids)[entry.profile_name] = root.value("profile_id").toString();

            draft_.removeBySeq(entry.seq);
            updateDraftButtons();

            if (keep_alive)
                (*keep_alive)(index + 1);
        },
            failure_title,
            [this] { endDraftRun(); });
    };

    (*send_next)(0);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::showEvent(QShowEvent* event)
{
    ContentWidget::showEvent(event);

    // No saved header state: the three columns start out equal. Done here, on the first show,
    // because only now does the viewport have its real width; a restored state is left alone.
    if (!assignments_columns_restored_ && !assignments_columns_sized_)
    {
        assignments_columns_sized_ = true;

        QHeaderView* header = ui->tree_assignments->header();
        const int width = ui->tree_assignments->viewport()->width() / 3;
        if (width > 0)
        {
            for (int section = 0; section < 3; ++section)
                header->resizeSection(section, width);
        }
    }

    // The journal refreshes itself while the section is open, the way the updates section
    // polls its progress - and only then: a hidden section asks the router for nothing.
    apply_timer_->start();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::hideEvent(QHideEvent* event)
{
    shown_ = false;
    apply_timer_->stop();

    // A run in flight takes the entries of the draft one by one out of it, from the snapshot it
    // took at the start: clearing the draft here would drop the entries not sent yet while the
    // run still sends them - the user would see an empty draft that goes on applying. The draft
    // empties itself as the run finishes, so the question is asked only when no run is going.
    if (!draft_run_in_flight_ && !draft_.isEmpty() &&
        MsgBox::question(this, tr("Discard unsaved profile changes?")) == MsgBox::Yes)
    {
        draft_.clear();
        updateDraftButtons();
        rebuildProfilesList();
        rebuildAssignments();
    }

    QWidget::hideEvent(event);
}
