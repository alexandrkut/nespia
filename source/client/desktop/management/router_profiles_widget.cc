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
#include <QDialog>
#include <QDialogButtonBox>
#include <QHash>
#include <QHeaderView>
#include <QHideEvent>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSize>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <algorithm>
#include <utility>

#include "base/auto_qpointer.h"
#include "base/logging.h"
#include "base/peer/host_id.h"
#include "client/desktop/management/router_profile_apply_dialog.h"
#include "client/desktop/management/router_profile_edit_dialog.h"
#include "client/desktop/management/router_profile_params.h"
#include "client/desktop/management/ui_router_profiles_widget.h"
#include "client/router/router_controller.h"
#include "client/storage/settings_store.h"
#include "common/desktop/dialog_button_box.h"
#include "common/desktop/msg_box.h"
#include "proto/router_admin.h"
#include "proto/router_constants.h"

namespace {

const char kColumnsKey[] = "columns";
const char kAssignmentsColumnsKey[] = "assignments_columns";
const char kApplyColumnsKey[] = "apply_columns";
// The state of the section splitter used to live under "splitter". A state saved by an older
// build holds two sizes for what are three children now; restoring it would not fail, but the
// third child (the arrows column) would come out collapsed. The key moved, so such states are
// ignored once and the section opens with its defaults.
const char kSplitterKey[] = "splitter3";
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
// The host as the dialogs and the messages of this section name it: the label it is known by
// with its id in brackets after it - "Work (1032)" - so a question, an error or a draft line
// never leaves the user to tell two similarly named hosts apart, the way the Host column of
// the journal reads. A host without a name reads as its id alone, without empty brackets; the
// tree columns and the journal keep the plain hostLabel.
QString hostMention(const RouterHost& host)
{
    const QString name = hostLabel(host);
    const QString id = hostIdToString(host.host_id);

    // A host the router gives no id to: the label stands as it is, the brackets would be empty.
    if (id.isEmpty())
        return name;

    // A host without a name: hostLabel already reads as the id - no brackets around it.
    if (name == id)
        return id;

    return name + QStringLiteral(" (") + id + QLatin1Char(')');
}

//--------------------------------------------------------------------------------------------------
// The words the state commands take, read as the states the tree counts them by: 0 - auto (the
// host made no choice of its own), 1 - enabled, 2 - disabled. Anything that is not a word the
// commands know reads as auto, which is what an empty state means everywhere else too.
qint64 stateValueOf(const QString& state)
{
    if (state == QLatin1String("enabled"))
        return 1;

    if (state == QLatin1String("disabled"))
        return 2;

    return 0;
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

//--------------------------------------------------------------------------------------------------
// The states of the journal, the one the worst of them paints a mixed row with: the order of
// concern the priority runs in - an error first, then what is still waiting to be sent, then
// what is owed removal, and an application that went through last. A state the journal does not
// know is read as a pending one, in the text, in the color, and here.
int applyStatePriority(const QString& state)
{
    if (state == QLatin1String("error"))
        return 0;
    if (state == QLatin1String("pending"))
        return 1;
    if (state == QLatin1String("unapply"))
        return 2;
    if (state == QLatin1String("applied"))
        return 3;

    // A state the journal does not know reads as a pending one, the way the text and the color
    // read it - not as an application that went through.
    return 1;
}

//--------------------------------------------------------------------------------------------------
// The localized name of a state of the journal. The strings are the ones the rows of the table
// have always used; a state the journal does not know reads as a pending one.
QString applyStateText(const QString& state)
{
    if (state == QLatin1String("applied"))
        return RouterProfilesWidget::tr("Applied");
    if (state == QLatin1String("error"))
        return RouterProfilesWidget::tr("Error");
    if (state == QLatin1String("unapply"))
        return RouterProfilesWidget::tr("Unapply");
    return RouterProfilesWidget::tr("Pending");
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

    // The profiles list opens with enough room for a profile name; the version column takes
    // the rest of the panel. A saved header state, when there is one, restores the user's
    // widths instead (see restoreState).
    ui->tree_profiles->header()->resizeSection(0, 220);

    // The assignments tree: all three columns are manually resizable and start out with the
    // host column twice as wide as either profile column (see showEvent) - a saved header
    // state, when there is one, restores the user's widths instead and only the modes are
    // forced back to Interactive.
    QHeaderView* assignments_header = ui->tree_assignments->header();
    assignments_header->setSectionResizeMode(0, QHeaderView::Interactive);
    assignments_header->setSectionResizeMode(1, QHeaderView::Interactive);
    assignments_header->setSectionResizeMode(2, QHeaderView::Interactive);

    // The apply-status table: all six columns are manually resizable and start out equal
    // (see showEvent), and none of them stretches - the tree's default stretch of the last
    // section would override the mode of the Details column otherwise.
    QHeaderView* apply_header = ui->tree_apply->header();
    apply_header->setStretchLastSection(false);
    for (int section = 0; section < ui->tree_apply->columnCount(); ++section)
        apply_header->setSectionResizeMode(section, QHeaderView::Interactive);

    // The section opens narrower than it used to: the profiles list keeps a modest share and
    // the assignments/applications side gets the rest. The middle column holds the staging
    // arrows - 40 px wide each, so the column is sized for them with a margin to spare.
    setMinimumWidth(640);
    ui->panel_profiles->setMaximumWidth(340);
    ui->splitter->setSizes({ 300, 52, 720 });
    ui->splitter->setStretchFactor(0, 1);
    ui->splitter->setStretchFactor(2, 3);

    // The arrows are buttons, not icons on a bare panel: big enough to hit, with a light frame
    // and the hand cursor, styled on these two alone.
    const QString arrow_style = QStringLiteral(
        "QToolButton#button_transfer_right, QToolButton#button_transfer_left {"
        " border: 1px solid #bdbdbd; border-radius: 5px; background: palette(button); }"
        " QToolButton#button_transfer_right:hover, QToolButton#button_transfer_left:hover {"
        " border-color: #757575; }"
        " QToolButton#button_transfer_right:pressed, QToolButton#button_transfer_left:pressed {"
        " background: palette(midlight); }");
    for (QToolButton* arrow : { ui->button_transfer_right, ui->button_transfer_left })
    {
        arrow->setFixedSize(40, 40);
        arrow->setIconSize(QSize(24, 24));
        arrow->setCursor(Qt::PointingHandCursor);
        arrow->setStyleSheet(arrow_style);
    }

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

    // The assignments tree takes a multi-selection: the arrows stage for every selected place,
    // the toggles and the two buttons act on every selected host or folder.
    ui->tree_assignments->setSelectionMode(QAbstractItemView::ExtendedSelection);
    connect(ui->tree_assignments, &QTreeWidget::currentItemChanged,
            this, &RouterProfilesWidget::onAssignmentCurrentChanged);
    connect(ui->tree_assignments->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &RouterProfilesWidget::updateAssignmentButtons);
    connect(ui->tree_assignments, &QWidget::customContextMenuRequested,
            this, &RouterProfilesWidget::onAssignmentContextMenu);
    connect(ui->button_enable_inheritance, &QPushButton::clicked,
            this, &RouterProfilesWidget::onEnableInheritancePressed);
    connect(ui->button_disable_inheritance, &QPushButton::clicked,
            this, &RouterProfilesWidget::onDisableInheritancePressed);
    connect(ui->button_reset_inherited, &QPushButton::clicked,
            this, &RouterProfilesWidget::onResetToInheritedPressed);
    connect(ui->button_global_reset, &QPushButton::clicked,
            this, &RouterProfilesWidget::onGlobalResetPressed);
    connect(ui->button_force_apply, &QPushButton::clicked,
            this, &RouterProfilesWidget::onForceApplyPressed);

    // A double click on a profile opens it for editing - the same path as the Edit button. The
    // signal only carries a real item; the guard keeps a click on the empty part of the list
    // (which carries no item either) from ever reaching the dialog.
    connect(ui->tree_profiles, &QTreeWidget::itemDoubleClicked, this,
            &RouterProfilesWidget::onProfileDoubleClicked);

    connect(ui->button_transfer_right, &QToolButton::clicked, this,
            &RouterProfilesWidget::onTransferRightPressed);
    connect(ui->button_transfer_left, &QToolButton::clicked, this,
            &RouterProfilesWidget::onTransferLeftPressed);

    connect(ui->button_refresh, &QPushButton::clicked, this, &RouterProfilesWidget::onRefreshPressed);
    connect(ui->tree_apply, &QTreeWidget::itemDoubleClicked,
            this, &RouterProfilesWidget::onApplyItemDoubleClicked);
    connect(ui->button_remove_apply, &QPushButton::clicked, this,
            &RouterProfilesWidget::onRemoveApplyPressed);
    connect(ui->button_apply, &QPushButton::clicked, this, &RouterProfilesWidget::onApplyPressed);
    connect(ui->button_discard, &QPushButton::clicked,
            this, &RouterProfilesWidget::onDiscardPressed);

    // The button of the journal follows the selection of its table: the row the user picked
    // carries the host the command would act on, and the rebuild of the table takes the
    // selection with it.
    connect(ui->tree_apply, &QTreeWidget::itemSelectionChanged, this,
            &RouterProfilesWidget::updateApplyButtons);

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
    {
        apply_columns_restored_ = true;

        QHeaderView* header = ui->tree_apply->header();
        header->restoreState(apply_columns_state);

        // The saved widths stay, the modes do not: every column must remain manually
        // resizable even when the state was saved by a build with other modes, and none of
        // the columns stretches.
        header->setStretchLastSection(false);
        for (int section = 0; section < ui->tree_apply->columnCount(); ++section)
            header->setSectionResizeMode(section, QHeaderView::Interactive);
    }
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
void RouterProfilesWidget::pinScrollForFetch()
{
    // The scroll position the chain of rebuilds of fetchTreeData keeps: the first one runs
    // over the emptied data and clamps the position to the top, and the ones after it would
    // restore that clamp - the tree would jump to the start on every refresh and Apply. The
    // pin stands until the last page of hosts arrives (fetchHostsPage) or an error stops the
    // chain. A fetch while the pin is active keeps it: the tree is mid-chain, emptied and
    // clamped, and reading the slider then would pin the clamp over the position the user
    // was at - the position the running chain restores is the right one.
    if (pinned_scroll_ < 0)
        pinned_scroll_ = ui->tree_assignments->verticalScrollBar()->value();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::fetchTreeData()
{
    RouterSession* session = RouterController::session();
    if (!session)
    {
        // The chain that holds the pin cannot run on without a session, and a pin must not
        // outlive the chain that set it: it goes, the way the dead ends of the chain below
        // drop it.
        pinned_scroll_ = -1;
        return;
    }

    const int generation = ++tree_generation_;

    pinScrollForFetch();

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
            pinned_scroll_ = -1;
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
            {
                pinned_scroll_ = -1;
                return;
            }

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
                {
                    (*keep_alive)(index + 1);
                }
                else
                {
                    // The chain died with its holder: nothing continues it, the pin must not
                    // outlive it.
                    pinned_scroll_ = -1;
                }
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
    {
        pinned_scroll_ = -1;
        return;
    }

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
            pinned_scroll_ = -1;
            return;
        }

        hosts_.append(list.hosts);
        rebuildAssignments();

        const qint64 received = list.hosts.size();
        if (received > 0 && offset + received < list.total_count)
        {
            fetchHostsPage(generation, offset + received);
            return;
        }

        // The last page: the list of hosts is complete and the journal can name them. It was
        // drawn while hosts_ was still filling - the profile fetch draws it first and the
        // pages come after - so without this the table would keep the bare ids until the next
        // tick of apply_timer_, seven seconds later, for no reason. The timer stays as it is:
        // it is there for the journal, not for the names.
        rebuildApply();

        // The chain is done: the pin has served the rebuilds above it and lets go, the next
        // rebuild reads the scrollbar again.
        pinned_scroll_ = -1;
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
// needs it adds it.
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
// A tree cell: the inheritance mask in front of the profiles of the column. A column that holds
// nothing - the dash an empty one carries - shows the mask alone: a dash behind the mask would
// read as a profile of its own, and the mask already says there is nothing to name. An empty
// mask - a chain the tree can not read - leaves the text as it is, without a leading space.
QString maskedCell(const QString& mask, const QString& text)
{
    if (text.isEmpty() || text == QStringLiteral("—"))
        return mask;

    if (mask.isEmpty())
        return text;

    return mask + QLatin1Char(' ') + text;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::rebuildAssignments()
{
    const QSignalBlocker blocker(ui->tree_assignments);
    rebuilding_assignments_ = true;

    // The places the tree had selected before the rebuild: staging rebuilds the tree out from
    // under the user, and without re-selecting the same places the current item would be gone
    // and a multi-selection would collapse to nothing after every staged change - the arrows
    // and the toggles would go dark after the first click.
    const QList<QJsonObject> selected_nodes = selectedAssignmentNodes();
    const QJsonObject current_node = nodeData(ui->tree_assignments->currentItem());

    // Where the tree was scrolled to, read before the first thing that moves it: clearing the
    // rows below takes the scrollbar back to the top. It is put back at the very end of this
    // function, after everything else that can move it - see there for why that order. While a
    // fetchTreeData chain pins its position the pin stands in for the reading: the first
    // rebuild of the chain runs over the emptied data, the scrollbar has no range to hold the
    // position, and the ones after it would restore the clamp of that first one.
    const int scroll_position = pinned_scroll_ >= 0
                                    ? pinned_scroll_
                                    : ui->tree_assignments->verticalScrollBar()->value();

    ui->tree_assignments->clear();

    const QString profile_id = selectedProfileId();

    // The tree shows the loaded assignments overlaid with the draft: what is checked here is
    // what Apply will send, not only what the router already holds.
    const QJsonArray effective = effectiveAssignments();

    // The folders by id, built once: the columns of every node and the source phrases of every
    // inherited profile read the tree of folders over and over, and rebuilding the map per
    // read turned the rebuild quadratic in the number of folders. The same map backs the
    // folder chains - the parent of a folder is one lookup away from it.
    QHash<qint64, RouterGroup> group_by_id;
    group_by_id.reserve(groups_.size());
    for (const RouterGroup& group : std::as_const(groups_))
        group_by_id.insert(group.entry_id, group);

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
        bool landing = false;
        for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        {
            if (workspace.entry_id == workspace_id)
            {
                name = workspace.name;
                landing = workspace.landing != 0;
                break;
            }
        }

        // The landing space carries "*" as its display mark - the router runs new hosts into it
        // and it is otherwise indistinguishable by name; display only, the node keeps the
        // workspace id in its data.
        QString display_name = name;
        if (landing)
            display_name = QStringLiteral("*") + display_name;

        item->setIcon(0, QIcon(QStringLiteral(":/img/workspace.svg")));
        item->setText(0, display_name.isEmpty() ? tr("No workspace") : display_name);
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

    // The landing space comes first in the tree, the rest keep the order the router reports
    // them in (by name): the landing is where every newly approved host lands, and the tree the
    // user reads top-down starts at the space new hosts arrive in. workspaces_ arrives sorted
    // by the clean name, so a landing named last would otherwise stand last - the two passes
    // create its node first whatever the name order is.
    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
    {
        if (workspace.landing != 0)
            workspace_item_for(workspace.entry_id);
    }
    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
    {
        if (workspace.landing == 0)
            workspace_item_for(workspace.entry_id);
    }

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

        // A folder that stopped passing the defaults on says so in its label: the folders
        // above it and the workspace stop here, while its own default profiles keep coming
        // down to its hosts. A flag staged in the draft counts - the mark stands where Apply
        // will put it.
        if (effectiveInheritanceState(item->data(0, Qt::UserRole).toJsonObject()) == 2)
        {
            item->setText(0, item->text(0) + tr(" (no inheritance)"));
            item->setToolTip(0, tr("The hosts of this folder take no default profiles from "
                                   "the folders above it and from the workspace; the default "
                                   "profiles of the folder itself keep coming."));
        }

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

    // The flags the draft stages for the folders, read once for every folder and host: a
    // staged flag takes the place of the stored one of the same folder, and the masks and the
    // resolution of the columns read them. The draft does not change while the tree is being
    // rebuilt, so one reading serves the whole tree.
    const QHash<qint64, qint64> staged_group_flags = stagedGroupFlags();

    for (auto* item : group_items)
    {
        const QJsonObject node = item->data(0, Qt::UserRole).toJsonObject();
        const qint64 group_id = node.value("group_id").toInteger();
        const qint64 workspace_id = node.value("workspace_id").toInteger();

        // The two profile columns name what this folder takes: its own defaults first, then the
        // defaults of the folders above it and of its workspace - what its hosts would take if
        // none of them carried an assignment of their own and the folder passed them on. A
        // folder with the inheritance off still shows its own defaults: they are what it keeps
        // passing to its hosts (the cut is above it), and only the part it would have
        // inherited is gone. An enabled folder under a disabled folder above it reads the cut
        // the way its hosts do: the workspace and the folders over the cut are gone from its
        // row too, the folder itself and the folders below the cut keep flowing.
        //
        // The places whose defaults a host in auto at this place would not take - the refusal
        // set the resolution works out for it, built off a stand-in host carrying the one
        // membership of the folder, so the rule stays in the one place that works it out. The
        // folder made no choice of its own here: the stand-in host carries none, and the
        // folder's own state has already taken the disabled branch away.
        RouterHost folder_host;
        folder_host.memberships.append(QPair<qint64, qint64>(workspace_id, group_id));
        const QSet<QString> no_defaults = RouterProfileParams::refusedDefaultPlaces(
            groups_, folder_host, {}, staged_group_flags);

        const auto folder_column = [this, &effective, &node, &group_by_id, group_id,
                                    workspace_id, &no_defaults](const char* kind_name)
        {
            if (effectiveInheritanceState(node) == 2)
            {
                // The folder's own defaults only: they are its assignments, not something it
                // inherited. Nothing of the folders above or of the workspace - that part
                // stops here, and the mask in front of the list shows the cut.
                const QList<RouterProfileParams::EffectiveProfile> own =
                    RouterProfileParams::effectiveProfiles(
                        effective, profiles_, QLatin1String(kScopeSpace),
                        QString::number(group_id), QStringList(), QStringList(),
                        QLatin1String(kind_name));

                ProfileColumn column = profileColumn(own, group_by_id);
                column.tooltip = tr("Assigned to the folder; not passed to the hosts above "
                                    "- the inheritance is turned off.");
                return column;
            }

            const QList<RouterProfileParams::EffectiveProfile> in_effect =
                RouterProfileParams::effectiveProfiles(
                    effective, profiles_, QLatin1String(kScopeSpace), QString::number(group_id),
                    RouterProfileParams::spaceChainForFolder(group_by_id, group_id),
                    QStringList{ QString::number(workspace_id) }, QLatin1String(kind_name),
                    no_defaults);

            return profileColumn(in_effect, group_by_id);
        };

        const QString mask = inheritanceMaskForGroup(node, group_by_id, staged_group_flags);

        const ProfileColumn credentials = folder_column(kKindCredentials);
        const ProfileColumn settings = folder_column(kKindHostConfig);

        item->setText(1, maskedCell(mask, credentials.text));
        item->setText(2, maskedCell(mask, settings.text));
        item->setToolTip(1, credentials.tooltip);
        item->setToolTip(2, settings.tooltip);
    }

    // The hosts under every folder they sit in. A host of several folders appears under each of
    // them: the assignment belongs to the host, not to the place it is shown at.
    for (const RouterHost& host : std::as_const(hosts_))
    {
        const QString host_id = hostIdToString(host.host_id);

        // The places whose defaults this host does not take, once per host: the decision the
        // resolution needs, read off the records the router reported - plus the flags this
        // section has staged, so a flag staged but not yet applied already reads the way the
        // tree will show it after Apply.
        const QSet<QString> no_defaults =
            RouterProfileParams::refusedDefaultPlaces(groups_, host, stagedHostFlags(host),
                                                      staged_group_flags);

        // The chains the resolution walks for this host, built once: every appearance of it
        // under its memberships and both of its columns read the same pair, and building them
        // per read cost the rebuild a factor of the memberships and of the kinds.
        const QStringList space_chain =
            RouterProfileParams::spaceChainForHost(group_by_id, host);
        const QStringList workspace_chain = RouterProfileParams::workspaceChainForHost(host);

        const auto add_host_item = [&](QTreeWidgetItem* parent, qint64 workspace_id,
                                       qint64 group_id, bool workspace_root)
        {
            auto* item = new QTreeWidgetItem(parent);
            item->setIcon(0, QIcon(host.online ? QStringLiteral(":/img/computer-online.svg")
                                               : QStringLiteral(":/img/computer-offline.svg")));
            item->setText(0, hostLabel(host));
            item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
            const QJsonObject node{ { "node", "host" },
                                    { "host_id", host_id },
                                    { "workspace_id", workspace_id },
                                    { "group_id", group_id } };
            item->setData(0, Qt::UserRole, node);

            const RouterProfileParams::AssignmentKind kind =
                RouterProfileParams::assignmentKind(effective, profile_id,
                                                    QLatin1String(kScopeHost), host_id);
            Q_UNUSED(kind);

            // The two profile columns name what this host takes, by kind: its own assignments
            // first, then what it inherits up the chain of folders and from its workspace, in
            // the order the router resolves them. After them come the frozen ones - the applied
            // rows of the journal the resolution no longer lists: the inheritance was turned
            // off under them and they stay on the host without updates. They are named like the
            // other inherited profiles, without a mark of their own, and the tooltip says that
            // they are frozen. The journal is the state the router holds, so a frozen profile
            // is shown before Apply too - it is applied already - and does not vanish after
            // it. A row is frozen only while its profile is still reachable as a default when
            // the flags are ignored: a default the draft takes away (the staged UNASSIGN of an
            // assignment) is not frozen - after Apply the router removes it, the column must not
            // promise it stays.
            const auto host_column = [this, &effective, &host_id, &host, &no_defaults,
                                      &space_chain, &workspace_chain,
                                      &group_by_id](const char* kind_name)
            {
                const QList<RouterProfileParams::EffectiveProfile> in_effect =
                    RouterProfileParams::effectiveProfiles(
                        effective, profiles_, QLatin1String(kScopeHost), host_id,
                        space_chain, workspace_chain,
                        QLatin1String(kind_name), no_defaults);

                ProfileColumn column = profileColumn(in_effect, group_by_id);

                QSet<QString> shown;
                for (const RouterProfileParams::EffectiveProfile& entry : in_effect)
                    shown.insert(entry.profile_id);

                // The profiles the host still reaches as a default when the inheritance flags
                // are ignored - the router's reachable_without_flags rule (resolveAll with an
                // empty no_defaults), mirrored over the current assignments, the draft
                // included. The flag is what the freeze looks past, nothing else is added or
                // taken away: a default a disabled folder cuts above the host stays reachable
                // and stays frozen, a default the draft unassigned is not reachable any more.
                QSet<QString> reachable;
                for (const RouterProfileParams::EffectiveProfile& entry :
                     RouterProfileParams::effectiveProfiles(
                         effective, profiles_, QLatin1String(kScopeHost), host_id,
                         space_chain, workspace_chain, QLatin1String(kind_name)))
                {
                    reachable.insert(entry.profile_id);
                }

                QStringList frozen_texts;
                QStringList frozen_tips;

                for (const QJsonValue& value : std::as_const(apply_))
                {
                    const QJsonObject row = value.toObject();
                    if (row.value("host_id").toString() != host_id)
                        continue;
                    if (row.value("state").toString() != QLatin1String("applied"))
                        continue;

                    const QString profile_id = row.value("profile_id").toString();
                    if (shown.contains(profile_id))
                        continue;

                    // Not reachable over the current assignments any more - the draft took it
                    // away, the router will take it off after Apply: not frozen, not shown.
                    if (!reachable.contains(profile_id))
                        continue;

                    // The kind filter: only the profiles of this column's kind, read off the
                    // profile records - a journal row carries no kind of its own. A profile the
                    // records no longer hold is not named.
                    QString profile_name;
                    bool kind_matches = false;
                    for (const QJsonValue& profile_value : std::as_const(profiles_))
                    {
                        const QJsonObject profile = profile_value.toObject();
                        if (profile.value("id").toString() != profile_id)
                            continue;
                        kind_matches =
                            profile.value("kind").toString() == QLatin1String(kind_name);
                        if (kind_matches)
                            profile_name = profile.value("name").toString();
                        break;
                    }

                    if (!kind_matches)
                        continue;

                    shown.insert(profile_id);

                    // A profile the host still carries from the defaults it used to take stays
                    // named as the frozen profile it is - no inherited mark any more, the
                    // tooltip distinguishes the frozen state from the one still updated.
                    frozen_texts.append(profile_name);
                    frozen_tips.append(profile_name + QLatin1String(" - ") +
                                       tr("Applied; the inheritance is turned off - the profile "
                                          "stays on the host without updates."));
                }

                if (!frozen_texts.isEmpty())
                {
                    const QString frozen = frozen_texts.join(QStringLiteral(", "));
                    const QString frozen_tips_text = frozen_tips.join(QStringLiteral("\n"));

                    if (in_effect.isEmpty())
                    {
                        column.text = frozen;
                        column.tooltip = frozen_tips_text;
                    }
                    else
                    {
                        column.text = column.text + QStringLiteral(", ") + frozen;
                        column.tooltip = column.tooltip + QLatin1String("\n") + frozen_tips_text;
                    }
                }

                return column;
            };

            const ProfileColumn credentials = host_column(kKindCredentials);
            const ProfileColumn settings = host_column(kKindHostConfig);

            // The inheritance mask at the start of both columns: one sign per level that
            // still supplies the host with defaults - the workspace and every folder of the
            // chain the row is drawn in, or the workspace alone at the root of one. The mask
            // is the same in both columns; the lists behind it stay exactly as the columns
            // built them. An empty list loses its dash under the mask - the mask says the
            // column is empty just as well, and the dash would only take up room.
            const QString mask = inheritanceMaskForHost(node, group_by_id, workspace_chain,
                                                        staged_group_flags);

            item->setText(1, maskedCell(mask, credentials.text));
            item->setText(2, maskedCell(mask, settings.text));
            item->setToolTip(1, credentials.tooltip);
            item->setToolTip(2, settings.tooltip);

            // The mark stands on the place that made the choice itself: the host carries it
            // only while its own refusal is what stops the defaults. A host under a folder
            // with the inheritance off keeps inheriting the defaults of that folder - the cut
            // is above the folder - so it carries no mark of its own. The legacy personal "on"
            // carries no mark of its own any more - it reads as auto, the default inheritance,
            // and there is nothing to explain.
            bool marked = false;

            if (inheritanceRefusedForNode(node))
            {
                item->setText(0, item->text(0) + tr(" (no inheritance)"));
                item->setToolTip(0, tr("Inheritance is turned off for this host at this place: "
                                       "it takes no default profiles here at all, "
                                       "the ones of the folder it sits in included; the "
                                       "profiles assigned to it by name stay."));
                marked = true;
            }

            if (workspace_root && !marked)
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

    // The selected places are selected again: the tree holds them under the same node data,
    // wherever the rebuilt rows put them. The current-changed signal stays blocked here - the
    // button states are refreshed by hand below.
    if (!current_node.isEmpty())
    {
        if (QTreeWidgetItem* current = assignmentItemOf(current_node))
            ui->tree_assignments->setCurrentItem(current);
    }

    // The whole selection, not only the current item: a multi-selection of hosts and folders
    // has to survive the rebuild - the arrows and the toggles work on all of it.
    for (const QJsonObject& node : selected_nodes)
    {
        if (QTreeWidgetItem* item = assignmentItemOf(node))
            item->setSelected(true);
    }

    rebuilding_assignments_ = false;

    updateAssignmentButtons();

    // And the scroll position back, last of everything: expandAll() above changes the height
    // the scrollbar governs and setCurrentItem() scrolls the current row into view, so a
    // restore any earlier would be undone by them - the selection restore is the last of the
    // two that touches the view, and nothing after it does. The rows are the same rows, so the
    // range is the same range and the position fits exactly as it stood.
    ui->tree_assignments->verticalScrollBar()->setValue(scroll_position);
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::sourcePhrase(
    const RouterProfileParams::EffectiveProfile& entry,
    const QHash<qint64, RouterGroup>& group_by_id) const
{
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
    const QList<RouterProfileParams::EffectiveProfile>& in_effect,
    const QHash<qint64, RouterGroup>& group_by_id) const
{
    QStringList texts;
    QStringList tips;

    for (const RouterProfileParams::EffectiveProfile& entry : in_effect)
    {
        // The names carry no mark of their own: the inheritance is said by the mask in front
        // of the list, and the tooltip names the place an inherited profile comes over from.
        const QString& name = entry.profile_name;

        texts.append(name);
        tips.append(entry.own || entry.source_id.isEmpty()
                        ? name
                        : name + QLatin1String(" — ") + sourcePhrase(entry, group_by_id));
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

    // Where the journal was scrolled to. The rebuild runs on every tick of the journal timer
    // and after every profile fetch, and clearing the rows takes the scrollbar back to the
    // top - the position is remembered here and put back at the very end, once the rows are
    // all there for the scrollbar to take the range it had.
    const int scroll_position = ui->tree_apply->verticalScrollBar()->value();

    ui->tree_apply->clear();

    QHash<QString, QString> host_labels;
    for (const RouterHost& host : std::as_const(hosts_))
        host_labels.insert(hostIdToString(host.host_id), hostMention(host));

    QHash<QString, QString> profile_names;
    for (const QJsonValue& value : std::as_const(profiles_))
    {
        const QJsonObject profile = value.toObject();
        profile_names.insert(profile.value("id").toString(),
                             profile.value("name").toString());
    }

    // One row per host: the journal rows are gathered by the host they belong to. The rows of a
    // host are ordered newest attempt first, then by the name of the profile - and the very same
    // order every column reads them in, so the values of the columns line up under each other.
    // A row with no attempt yet carries 0, the smallest value there is, so it lands at the end
    // of its host's list on its own. This is a copy - apply_ stays exactly what the router sent,
    // and the next fetch replaces it anyway; nothing else reads it in this order.
    QHash<QString, QList<QJsonObject>> rows_of_host;
    for (const QJsonValue& value : std::as_const(apply_))
        rows_of_host[value.toObject().value("host_id").toString()].append(value.toObject());

    for (auto it = rows_of_host.begin(); it != rows_of_host.end(); ++it)
    {
        QList<QJsonObject>& rows = it.value();
        std::stable_sort(rows.begin(), rows.end(),
                         [&profile_names](const QJsonObject& left, const QJsonObject& right)
                         {
                             const qint64 left_attempt = left.value("last_attempt").toInteger();
                             const qint64 right_attempt = right.value("last_attempt").toInteger();
                             if (left_attempt != right_attempt)
                                 return left_attempt > right_attempt;

                             const QString left_id = left.value("profile_id").toString();
                             const QString right_id = right.value("profile_id").toString();
                             return profile_names.value(left_id, left_id) <
                                    profile_names.value(right_id, right_id);
                         });
    }

    // The hosts in the order of the table: the newest attempt of the host on top - the journal
    // is read as a timeline, and the router lists the rows in the order it keeps them, not in
    // the order they were attempted - and the hosts that share their newest attempt in the order
    // of their ids, so the table is the same table every time it is drawn.
    const auto newestAttempt = [](const QList<QJsonObject>& rows)
    {
        qint64 newest = 0;
        for (const QJsonObject& row : rows)
            newest = std::max(newest, row.value("last_attempt").toInteger());
        return newest;
    };

    auto owesWork = [](const QList<QJsonObject>& rows)
    {
        for (const QJsonObject& row : rows)
        {
            if (row.value("state").toString() != QLatin1String("applied"))
                return true;
        }
        return false;
    };

    QStringList host_ids = rows_of_host.keys();
    std::stable_sort(host_ids.begin(), host_ids.end(),
                     [&rows_of_host, &newestAttempt](const QString& left, const QString& right)
                     {
                         const qint64 left_newest = newestAttempt(rows_of_host.value(left));
                         const qint64 right_newest = newestAttempt(rows_of_host.value(right));
                         if (left_newest != right_newest)
                             return left_newest > right_newest;
                         return left < right;
                     });

    // How many hosts the table shows at once. A host that still has work queued - a row that is
    // not an application that went through - is shown wherever it stands, the limit or past it:
    // the queue is what the journal is about, and a host owing a removal or carrying an error
    // must not hide behind the limit. The hosts that owe nothing and stand past the limit are
    // left out of the table altogether.
    const qint64 limit = SettingsStore().applyJournalLimit();

    // The separator the joined columns share, one separator in all of them.
    const QString separator = QStringLiteral("; ");

    int shown = 0;
    for (int index = 0; index < host_ids.size(); ++index)
    {
        const QString& host_id = host_ids.at(index);
        const QList<QJsonObject>& rows = rows_of_host.value(host_id);

        const bool queued = owesWork(rows);
        if (!queued && shown >= limit)
            continue;
        ++shown;

        QStringList names;
        QStringList profile_ids;
        QStringList states;
        QStringList versions;
        QStringList attempts;
        QStringList details;
        QStringList status_tips;
        QStringList detail_tips;
        QJsonArray row_array;

        QSet<QString> state_set;

        for (const QJsonObject& row : std::as_const(rows))
        {
            row_array.append(row);
            const QString profile_id = row.value("profile_id").toString();
            const QString profile_name = profile_names.value(profile_id, profile_id);
            const QString state = row.value("state").toString();
            const QString detail = row.value("detail").toString();
            const qint64 version = row.value("version").toInteger();
            const qint64 last_attempt = row.value("last_attempt").toInteger();

            const QString state_text = applyStateText(state);
            const QString attempt_text = last_attempt > 0
                                             ? QDateTime::fromSecsSinceEpoch(
                                                   last_attempt, Qt::LocalTime)
                                                   .toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                                             : QStringLiteral("—");

            names.append(profile_name);
            profile_ids.append(profile_id);
            states.append(state_text);
            versions.append(QStringLiteral("v%1").arg(version));
            attempts.append(attempt_text);
            state_set.insert(state);

            // The line of the status tooltip: the profile, its state, its version, its attempt -
            // and the detail, when there is one to say.
            QString status_tip = QStringLiteral("%1 — %2, v%3, %4")
                                     .arg(profile_name, state_text,
                                          QString::number(version), attempt_text);
            if (!detail.isEmpty())
                status_tip += QStringLiteral(", %1").arg(detail);
            status_tips.append(status_tip);

            if (!detail.isEmpty())
            {
                details.append(detail);
                detail_tips.append(QStringLiteral("%1: %2").arg(profile_name, detail));
            }
        }

        auto* item = new QTreeWidgetItem(ui->tree_apply);
        const auto known = host_labels.constFind(host_id);
        item->setText(0, known != host_labels.constEnd() ? *known : host_id);
        item->setText(1, names.join(separator));
        item->setText(2, states.join(separator));
        item->setText(3, versions.join(separator));
        item->setText(4, attempts.join(separator));
        item->setText(5, details.join(separator));

        // The icon of a single state - applied, error - survives a host of one state; a host of
        // mixed states gets no icon, there is no icon for a mix, and the color takes the worst
        // state the host has.
        int worst = 3;
        for (const QString& state : std::as_const(state_set))
            worst = std::min(worst, applyStatePriority(state));

        if (state_set.size() == 1)
        {
            const QString state = *state_set.constBegin();
            if (state == QLatin1String("applied"))
                item->setIcon(2, QIcon(QStringLiteral(":/img/done.svg")));
            else if (state == QLatin1String("error"))
                item->setIcon(2, QIcon(QStringLiteral(":/img/cancel.svg")));
        }

        static const QColor kStateColors[] = {
            QColor(QStringLiteral("#c62828")),   // error
            QColor(QStringLiteral("#b58900")),   // pending - and anything unknown
            QColor(QStringLiteral("#ef6c00")),   // unapply
            QColor(QStringLiteral("#2e7d32")),   // applied
        };
        item->setForeground(2, QBrush(kStateColors[worst]));

        item->setData(0, Qt::UserRole, host_id);
        item->setData(0, Qt::UserRole + 1,
                      QJsonDocument(row_array).toJson(QJsonDocument::Compact));
        item->setToolTip(0, host_id);
        item->setToolTip(1, profile_ids.join(QStringLiteral("\n")));
        item->setToolTip(2, status_tips.join(QStringLiteral("\n")));
        if (!detail_tips.isEmpty())
            item->setToolTip(5, detail_tips.join(QStringLiteral("\n")));
    }

    // And the position back, last of everything: the rows are the same rows, so the range is
    // the same range and the position fits exactly as it stood.
    ui->tree_apply->verticalScrollBar()->setValue(scroll_position);

    // The rebuild took the selection with it; the button of the journal follows the selection.
    updateApplyButtons();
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
QList<QJsonObject> RouterProfilesWidget::selectedAssignmentNodes() const
{
    QList<QJsonObject> result;

    for (QTreeWidgetItem* item : ui->tree_assignments->selectedItems())
        result.append(nodeData(item));

    // The current item stands in when nothing is selected: a tree that was just rebuilt has a
    // current place but no selection yet, and the buttons should not go dark for that.
    if (result.isEmpty())
    {
        const QJsonObject current = nodeData(ui->tree_assignments->currentItem());
        if (!current.isEmpty())
            result.append(current);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
// 0 - auto, 2 - disabled, the states the tree counts them by. A host answers with the state
// the router keeps: 2 stays the personal refusal, everything else - the legacy "enabled" (1)
// included - reads as auto: the personal "on" is no longer a state of its own, the default
// inheritance is what every state but the refusal gives. A folder answers with its own state:
// enabled (1) or disabled (2), it has no auto of its own.
qint64 RouterProfilesWidget::storedInheritanceState(const QJsonObject& node) const
{
    const QString node_kind = node.value("node").toString();

    if (node_kind == QLatin1String("host"))
    {
        const qint64 workspace_id = node.value("workspace_id").toInteger();

        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == node.value("host_id").toString())
                return host.workspace_inheritance.value(workspace_id, 0) == 2 ? 2 : 0;
        }

        return 0;
    }

    if (node_kind == QLatin1String("group"))
    {
        for (const RouterGroup& group : std::as_const(groups_))
        {
            if (group.entry_id == node.value("group_id").toInteger())
                return group.inheritance == 2 ? 2 : 1;
        }

        return 1;
    }

    return 0;
}

//--------------------------------------------------------------------------------------------------
bool RouterProfilesWidget::inheritanceRefusedForNode(const QJsonObject& node) const
{
    // The refusal the mark stands for is the one the place made itself: a folder with the
    // inheritance off, a host that turned it off for itself - the staged flag in place of the
    // stored one, so the mark is where Apply will put it. A host under a disabled folder keeps
    // inheriting the defaults of that folder (the cut is above the folder), so the refusal a
    // folder gives gives the host no mark of its own.
    return effectiveInheritanceState(node) == 2;
}

//--------------------------------------------------------------------------------------------------
QHash<qint64, qint64> RouterProfilesWidget::stagedHostFlags(const RouterHost& host) const
{
    QHash<qint64, qint64> flags;
    const QString host_id = hostIdToString(host.host_id);

    for (const RouterProfileDraft::Entry& entry : draft_.entries())
    {
        if (entry.operation == RouterProfileDraft::Operation::SET_INHERITANCE &&
            entry.scope == QLatin1String(kScopeHost) && entry.scope_id == host_id)
        {
            flags.insert(entry.workspace_id, stateValueOf(entry.inheritance_state));
        }
    }

    return flags;
}

//--------------------------------------------------------------------------------------------------
QHash<qint64, qint64> RouterProfilesWidget::stagedGroupFlags() const
{
    QHash<qint64, qint64> flags;

    for (const RouterProfileDraft::Entry& entry : draft_.entries())
    {
        if (entry.operation == RouterProfileDraft::Operation::SET_INHERITANCE &&
            entry.scope == QLatin1String(kScopeSpace))
        {
            flags.insert(entry.scope_id.toLongLong(),
                         stateValueOf(entry.inheritance_state));
        }
    }

    return flags;
}

//--------------------------------------------------------------------------------------------------
int RouterProfilesWidget::inheritanceCutForChain(
    const QStringList& folder_chain, const QHash<qint64, RouterGroup>& group_by_id,
    const QHash<qint64, qint64>& staged_group_flags) const
{
    // The nearest folder of the chain that turned the inheritance off - the cut the resolution
    // makes. The chain runs from the place up to the root (spaceChainForFolder), so the first
    // disabled folder in it is the nearest one. A flag staged in the draft takes the place of
    // the stored one of the same folder, the way the resolution reads it; a folder the router
    // no longer holds reads as enabled, the way it reads there.
    for (int i = 0; i < folder_chain.size(); ++i)
    {
        const qint64 id = folder_chain.at(i).toLongLong();

        const auto staged = staged_group_flags.constFind(id);
        const bool disabled =
            staged != staged_group_flags.constEnd()
                ? staged.value() == 2
                : group_by_id.value(id).inheritance == 2;

        if (disabled)
            return i;
    }

    return -1;
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::inheritanceMaskForChain(const QStringList& folder_chain, int cut,
                                                      bool workspace_cut) const
{
    // The signs, from the workspace down to the folder of the row: the workspace passes only
    // while nothing cuts it - a cut above, or a workspace that supplies no defaults at all; a
    // folder passes its own defaults down when it is the cut or stands below it. With no
    // disabled folder at all every level passes. The chain runs nearest-first; the mask reads
    // from the root down to the place of the row, so the folder signs go on in reverse order
    // of the chain.
    QString mask;
    mask.reserve(folder_chain.size() + 1);
    mask += workspace_cut ? QLatin1Char('-') : QLatin1Char('*');

    for (int i = folder_chain.size() - 1; i >= 0; --i)
        mask += cut < 0 || i <= cut ? QLatin1Char('*') : QLatin1Char('-');

    return mask;
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::inheritanceMaskForHost(const QJsonObject& node,
                                                     const QHash<qint64, RouterGroup>& group_by_id,
                                                     const QStringList& workspace_chain,
                                                     const QHash<qint64, qint64>& staged_group_flags) const
{
    const qint64 workspace_id = node.value("workspace_id").toInteger();
    const qint64 group_id = node.value("group_id").toInteger();

    // The host's own state for this workspace - the staged flag in place of the stored one,
    // the same reading the row's mark takes: a refusal the draft stages already reads the
    // way Apply will leave it.
    const bool host_refused = effectiveInheritanceState(node) == 2;

    // The folders between the place of the row and the root of the workspace, the nearest
    // first: one sign per folder, the workspace sign in front of them all - the mask grows
    // with the depth of the place the row is drawn in.
    const QStringList folder_chain =
        RouterProfileParams::spaceChainForFolder(group_by_id, group_id);

    if (group_id == 0)
    {
        // The workspace alone supplies defaults to the host at the root of it: a single sign.
        // The host turned the inheritance of the workspace off - nothing reaches it. The host
        // belongs to no workspace at all - the workspace chain the resolution walks is empty,
        // the level is not inherited either, and the sign reads as the cut it is.
        return host_refused || !workspace_chain.contains(QString::number(workspace_id))
                   ? QStringLiteral("-")
                   : QStringLiteral("*");
    }

    // The host turned the inheritance of this place off itself: every level is cut with it -
    // the workspace and every folder of the chain, one sign each, no defaults reach it.
    if (host_refused)
        return QString(1 + folder_chain.size(), QLatin1Char('-'));

    // The nearest folder of the chain that turned the inheritance off - the cut the resolution
    // makes. The folder itself keeps passing its own defaults down whatever stands above it,
    // and so does everything below it; the cut stops the levels over it and the workspace.
    const int cut = inheritanceCutForChain(folder_chain, group_by_id, staged_group_flags);

    return inheritanceMaskForChain(folder_chain, cut, cut >= 0);
}

//--------------------------------------------------------------------------------------------------
QString RouterProfilesWidget::inheritanceMaskForGroup(
    const QJsonObject& node, const QHash<qint64, RouterGroup>& group_by_id,
    const QHash<qint64, qint64>& staged_group_flags) const
{
    const qint64 workspace_id = node.value("workspace_id").toInteger();
    const qint64 group_id = node.value("group_id").toInteger();

    // The workspace and the folders from the root down to this folder, one sign each: the
    // folder itself always passes its own defaults down (a disabled folder cuts only the levels
    // above it), so the cut is the nearest disabled folder of the chain and the folder itself
    // carries a star - the same reading a host under this folder gets.
    const QStringList folder_chain =
        RouterProfileParams::spaceChainForFolder(group_by_id, group_id);
    if (folder_chain.isEmpty())
        return QString();

    const int cut = inheritanceCutForChain(folder_chain, group_by_id, staged_group_flags);

    // The workspace level supplies defaults only while the workspace the folder belongs to is
    // real: a folder whose workspace is gone from the tree - or whose record carries no
    // workspace at all - takes nothing from it, and the level reads as the cut it is, the way
    // a host in the same situation reads.
    bool workspace_found = false;
    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
    {
        if (workspace.entry_id == workspace_id)
        {
            workspace_found = true;
            break;
        }
    }

    return inheritanceMaskForChain(folder_chain, cut, cut >= 0 || !workspace_found);
}

//--------------------------------------------------------------------------------------------------
qint64 RouterProfilesWidget::stagedInheritanceState(const QJsonObject& node) const
{
    const QString kind = node.value("node").toString();

    for (const RouterProfileDraft::Entry& entry : draft_.entries())
    {
        if (entry.operation != RouterProfileDraft::Operation::SET_INHERITANCE)
            continue;

        const bool matches =
            kind == QLatin1String("host")
                ? entry.scope == QLatin1String(kScopeHost) &&
                      entry.scope_id == node.value("host_id").toString() &&
                      entry.workspace_id == node.value("workspace_id").toInteger()
                : kind == QLatin1String("group") &&
                      entry.scope == QLatin1String(kScopeSpace) &&
                      entry.scope_id == QString::number(node.value("group_id").toInteger());

        if (matches)
            return stateValueOf(entry.inheritance_state);
    }

    return -1;
}

//--------------------------------------------------------------------------------------------------
qint64 RouterProfilesWidget::effectiveInheritanceState(const QJsonObject& node) const
{
    const qint64 staged = stagedInheritanceState(node);
    return staged >= 0 ? staged : storedInheritanceState(node);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::updateAssignmentButtons()
{
    const QList<QJsonObject> nodes = selectedAssignmentNodes();
    const bool has_profile = !selected_profile_id_.isEmpty();

    // The staging arrows work on every selected place of the tree: a profile and the places,
    // no more - the direction is the user's choice, and staging one over the other is merged
    // by the draft.
    ui->button_transfer_right->setEnabled(has_profile && !nodes.isEmpty());
    ui->button_transfer_left->setEnabled(has_profile && !nodes.isEmpty());

    // The inheritance buttons work without a profile: they stage the flag of every selected
    // host and folder, each in the workspace of its own node, and Apply sends them like
    // everything else. Each direction is live whenever the selection holds a place that can
    // still make it - a place is turned on (Enable) while it carries the refusal, turned off
    // (Disable) while it does not: a host in auto or the legacy "enabled" - both read as the
    // default inheritance - can only be turned off, and so can an enabled folder. The state
    // read here is the one the tree shows: the staged flag when the draft holds one for the
    // place, the stored one otherwise, so a Disable staged a moment ago takes the Enable
    // button with it right away. A workspace has no flag of its own: it is reached through
    // its groups and hosts, and gives nothing to either direction.
    bool can_enable = false;
    bool can_disable = false;

    const QSet<QString> hosts_with_explicit = [&]
    {
        QSet<QString> ids;
        for (const QJsonValue& value : effectiveAssignments())
        {
            const QJsonObject row = value.toObject();
            if (row.value("scope").toString() == QLatin1String(kScopeHost))
                ids.insert(row.value("scope_id").toString());
        }
        return ids;
    }();

    for (const QJsonObject& node : nodes)
    {
        const QString kind = node.value("node").toString();
        if (kind != QLatin1String("host") && kind != QLatin1String("group"))
            continue;

        const qint64 state = effectiveInheritanceState(node);
        if (state == 2)
            can_enable = true;
        if (state != 2)
            can_disable = true;
    }

    // The global reset is worth offering while the spec gives it something to do: a place of
    // the scope that is disabled - stored or staged - or an explicit assignment of one of the
    // hosts it touches to take away. A host everything auto about, with nothing explicit,
    // gives the reset nothing: its folders already decide for it.
    bool can_global = false;

    const GlobalResetScope scope = globalResetScope(nodes);
    if (scope.has_disabled)
    {
        can_global = true;
    }
    else
    {
        for (const QString& host_id : scope.host_ids)
        {
            if (hosts_with_explicit.contains(host_id))
            {
                can_global = true;
                break;
            }
        }
    }

    // The reset button works on the hosts of the selection that carry an explicit assignment
    // of the selected profile right now, draft included: the rest has nothing to reset.
    bool can_reset = false;
    for (const QJsonObject& node : nodes)
    {
        if (canResetToInherited(node))
        {
            can_reset = true;
            break;
        }
    }

    ui->button_enable_inheritance->setEnabled(can_enable);
    ui->button_disable_inheritance->setEnabled(can_disable);
    ui->button_reset_inherited->setEnabled(can_reset);
    ui->button_global_reset->setEnabled(can_global);

    // The force apply works on the hosts of the selection alone - a folder or a workspace
    // gives it nothing - and stays out of the way of a run that is still sending.
    ui->button_force_apply->setEnabled(!force_apply_in_flight_ &&
                                       !forceApplyHosts(nodes).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The button of the apply journal follows the selection of its table: it works on the one host
// row the user picked - the row carries the host id in its data - and only when the clear has
// something to take: the rows the clear removes of a host the router knows (the work it never
// received, see applyHasWorkToRemove), any row of one it does not. It stays out of the way of a
// clear that is still sending, the way the draft run keeps Apply and Discard out of the way of
// itself. The rebuild of the table takes the selection with it, so the journal rebuild calls this
// as well.
void RouterProfilesWidget::updateApplyButtons()
{
    bool enabled = !clear_apply_in_flight_ &&
                   ui->tree_apply->selectedItems().size() == 1;

    if (enabled)
    {
        const QString host_id =
            ui->tree_apply->selectedItems().constFirst()->data(0, Qt::UserRole).toString();
        enabled = applyHasWorkToRemove(host_id);
    }

    ui->button_remove_apply->setEnabled(enabled);
}

//--------------------------------------------------------------------------------------------------
// Whether |host_id| is one of the hosts the section lists. The journal names a host the router
// does not know by its bare id - the same question this answers decides what the clear of it
// reaches and what its confirmation names.
bool RouterProfilesWidget::hostIsKnown(const QString& host_id) const
{
    for (const RouterHost& host : std::as_const(hosts_))
    {
        if (hostIdToString(host.host_id) == host_id)
            return true;
    }

    return false;
}

//--------------------------------------------------------------------------------------------------
// Whether the clear of |host_id| has something to take: the rows the clear actually removes - of
// a host the router knows the work it never received (a row that is not applied and whose flag
// says the host does not carry the profile), of a host it does not know every row, the host
// being gone. A row the flag says the host carries stays with the host - an applied one, and a
// newer-version row queued while it still has the old profile - so it owes nothing here. A host
// whose rows are all kept is done: there is nothing to remove.
bool RouterProfilesWidget::applyHasWorkToRemove(const QString& host_id) const
{
    const bool known = hostIsKnown(host_id);

    for (const QJsonValue& value : std::as_const(apply_))
    {
        const QJsonObject row = value.toObject();
        if (row.value("host_id").toString() != host_id)
            continue;

        if (!known)
            return true;

        if (row.value("state").toString() != QLatin1String("applied") &&
            !row.value("host_has_profile").toBool())
        {
            return true;
        }
    }

    return false;
}

//--------------------------------------------------------------------------------------------------
// The item of the assignments tree whose node data is |node|, or nullptr. The rebuild re-finds
// the selected place with it: the node data is what identifies a place, the rebuilt rows may
// sit wherever the refreshed state puts them.
QTreeWidgetItem* RouterProfilesWidget::assignmentItemOf(const QJsonObject& node) const
{
    const std::function<QTreeWidgetItem*(QTreeWidgetItem*)> visit =
        [this, &visit, &node](QTreeWidgetItem* item) -> QTreeWidgetItem*
    {
        if (nodeData(item) == node)
            return item;

        for (int i = 0; i < item->childCount(); ++i)
        {
            if (QTreeWidgetItem* found = visit(item->child(i)))
                return found;
        }

        return nullptr;
    };

    for (int i = 0; i < ui->tree_assignments->topLevelItemCount(); ++i)
    {
        if (QTreeWidgetItem* found = visit(ui->tree_assignments->topLevelItem(i)))
            return found;
    }

    return nullptr;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::stageAssignment(const QJsonObject& node, bool is_default)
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
                entry.target_label = hostMention(host);
        }
    }
    if (entry.target_label.isEmpty())
        entry.target_label = entry.scope_id;

    draft_.stage(entry);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::assignNode(const QJsonObject& node, bool is_default)
{
    stageAssignment(node, is_default);

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::stageUnassignment(const QJsonObject& node)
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
                entry.target_label = hostMention(host);
        }
    }
    if (entry.target_label.isEmpty())
        entry.target_label = entry.scope_id;

    draft_.stage(entry);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::unassignNode(const QJsonObject& node)
{
    stageUnassignment(node);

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
// A double click on a profile opens it for editing - the same path as the Edit button. The
// signal only ever carries a real item; the guard keeps a double click on the empty part of
// the list, which carries none, from ever reaching the dialog. The selection is moved to the
// item that was clicked first, so the dialog edits what was double-clicked and not whatever
// happened to be current.
void RouterProfilesWidget::onProfileDoubleClicked(QTreeWidgetItem* item, int /* column */)
{
    if (!item)
        return;

    if (ui->tree_profiles->currentItem() != item)
        ui->tree_profiles->setCurrentItem(item);

    onEditProfile();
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
        labels.append(hostMention(host));

    // The row and not the text: the text is a label - with the ids the labels tell the hosts
    // apart, but matching a string back can still pick the wrong host when the list changed
    // under the open dialog - and the static getItem() hands back only the string the user
    // picked. The same dialog, driven by hand, lets the row be read straight off the combo box.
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

        // The name is unique on the router whatever the kind - the snapshot takes a profile of
        // its own like any other, and a name another profile already holds is refused here
        // before anything is staged, with the message the storage's refusal carries anyway.
        const QString conflicting = RouterProfileParams::conflictingProfileNameForProfileName(
            profiles_, trimmed_name, QString());
        if (!conflicting.isEmpty())
        {
            MsgBox::warning(this, RouterProfileParams::profileErrorText(
                proto::router::kErrorAlreadyExists));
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
        assign_entry.target_label = hostMention(host);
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
void RouterProfilesWidget::onTransferRightPressed()
{
    // A folder and a workspace are both defaults: the right arrow assigns the selected
    // profile as their default, a host is assigned explicitly - what the transfer lists used
    // to stage for the places they held. Every selected place is staged, one after another,
    // and the tree is rebuilt once at the end.
    const QList<QJsonObject> nodes = selectedAssignmentNodes();
    if (nodes.isEmpty())
        return;

    for (const QJsonObject& node : nodes)
    {
        const QString node_kind = node.value("node").toString();

        if (node_kind == QLatin1String("group") || node_kind == QLatin1String("workspace"))
            stageAssignment(node, true);
        else if (node_kind == QLatin1String("host"))
            stageAssignment(node, false);
    }

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onTransferLeftPressed()
{
    const QList<QJsonObject> nodes = selectedAssignmentNodes();
    if (nodes.isEmpty())
        return;

    for (const QJsonObject& node : nodes)
        stageUnassignment(node);

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
// The places a flag can be staged for: the hosts and the folders of the selection, each in
// the workspace of its own node. A node of a workspace in the selection gives nothing: it has
// no flag of its own, and spreading its state over everything inside it would hide a mass
// change behind one click.
QList<QJsonObject> RouterProfilesWidget::inheritancePlaces() const
{
    QList<QJsonObject> places;

    for (const QJsonObject& node : selectedAssignmentNodes())
    {
        const QString kind = node.value("node").toString();
        if (kind == QLatin1String("host") || kind == QLatin1String("group"))
            places.append(node);
    }

    return places;
}

//--------------------------------------------------------------------------------------------------
// The flag of the inheritance staged for one place: a host for the workspace of its node, a
// folder for its own workspace, the state by word - "enabled", "disabled" or "auto" (the last
// one a host only, its personal choice taken back) - the shape the draft stages them in and
// the params the router's state commands take.
RouterProfileDraft::Entry RouterProfilesWidget::inheritanceEntryForNode(
    const QJsonObject& node, const QString& state) const
{
    RouterProfileDraft::Entry entry;
    entry.operation = RouterProfileDraft::Operation::SET_INHERITANCE;
    entry.inheritance_state = state;

    if (node.value("node").toString() == QLatin1String("host"))
    {
        entry.scope = QLatin1String(kScopeHost);
        entry.scope_id = node.value("host_id").toString();
        entry.workspace_id = node.value("workspace_id").toInteger();

        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == entry.scope_id)
                entry.target_label = hostMention(host);
        }
    }
    else
    {
        const qint64 group_id = node.value("group_id").toInteger();

        entry.scope = QLatin1String(kScopeSpace);
        entry.scope_id = QString::number(group_id);

        for (const RouterGroup& group : std::as_const(groups_))
        {
            if (group.entry_id == group_id)
            {
                entry.target_label = group.name;
                entry.workspace_id = group.workspace_id;
            }
        }
    }

    if (entry.target_label.isEmpty())
        entry.target_label = entry.scope_id;

    return entry;
}

//--------------------------------------------------------------------------------------------------
QList<RouterProfileDraft::Entry> RouterProfilesWidget::inheritanceEntriesForNodes(
    const QList<QJsonObject>& nodes, const QString& state) const
{
    QList<RouterProfileDraft::Entry> entries;

    for (const QJsonObject& node : nodes)
    {
        const QString kind = node.value("node").toString();
        if (kind == QLatin1String("host") || kind == QLatin1String("group"))
            entries.append(inheritanceEntryForNode(node, state));
    }

    return entries;
}

//--------------------------------------------------------------------------------------------------
// The toggle of the inheritance stages the flags and asks the word it always asked: turning it
// off says what the hosts and the folders stop getting, turning it on says nothing - it only
// gives back what was taken away. The flags leave with Apply now, like every other change of
// the section. Both panel buttons and the item of the context menu come through here.
void RouterProfilesWidget::onEnableInheritancePressed()
{
    toggleInheritanceForSelection(true);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onDisableInheritancePressed()
{
    toggleInheritanceForSelection(false);
}

//--------------------------------------------------------------------------------------------------
// The folder as every confirmation of this section names it: with the workspace it stands in,
// because the name alone tells two folders of different workspaces apart only by luck. The
// workspaces of nested folders are the same workspace at every level, so one name fits all.
QString RouterProfilesWidget::folderLabel(const RouterGroup& group) const
{
    for (const RouterWorkspace& workspace : std::as_const(workspaces_))
    {
        if (workspace.entry_id == group.workspace_id)
            return group.name + QStringLiteral(" (") + workspace.name + QLatin1Char(')');
    }

    return group.name;
}

//--------------------------------------------------------------------------------------------------
// The flags of |places| into the draft - one entry per place, the state by word - and the
// tree rebuilt from the draft right after, so the marks and the buttons show what Apply will
// leave behind. The state the router already holds takes an earlier staging of the same place
// back instead of adding a command that changes nothing. |state| is "enabled", "disabled" or
// "auto" - the last one is what Enable stages for a host, the personal choice taken back,
// and a folder has no such state: only its enabled and disabled exist, so an auto of a folder
// is not staged at all.
void RouterProfilesWidget::stageInheritanceForSelection(const QList<QJsonObject>& places,
                                                        const QString& state)
{
    const qint64 target = stateValueOf(state);

    for (const QJsonObject& node : places)
    {
        const QString kind = node.value("node").toString();
        if (kind != QLatin1String("host") && kind != QLatin1String("group"))
            continue;

        if (state == QLatin1String("auto") && kind != QLatin1String("host"))
            continue;

        const RouterProfileDraft::Entry entry = inheritanceEntryForNode(node, state);
        if (storedInheritanceState(node) == target)
            draft_.removeStagedFlag(entry);
        else
            draft_.stage(entry);
    }

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
// The question turning the inheritance off asks: the folders are named with the workspace they
// stand in, the hosts keep the labels they have always had. Turning it on asks nothing.
QString RouterProfilesWidget::disableInheritanceQuestion(
    const QList<QJsonObject>& places) const
{
    QStringList host_labels;
    QStringList group_labels;

    for (const QJsonObject& node : places)
    {
        if (node.value("node").toString() == QLatin1String("group"))
        {
            for (const RouterGroup& group : std::as_const(groups_))
            {
                if (group.entry_id == node.value("group_id").toInteger())
                    group_labels.append(folderLabel(group));
            }

            continue;
        }

        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == node.value("host_id").toString())
                host_labels.append(hostMention(host));
        }
    }

    if (!group_labels.isEmpty() && host_labels.isEmpty())
    {
        return tr("Disable inheritance for the folder %1?\n"
                  "The hosts of it will stop getting the default profiles of the folders "
                  "above it and of the workspace; the default profiles of the folder itself "
                  "keep coming; the profiles assigned to them by name stay; the profiles "
                  "already applied stay on the hosts without updates.")
            .arg(group_labels.join(QStringLiteral(", ")));
    }

    if (host_labels.size() == 1 && group_labels.isEmpty())
    {
        return tr("Disable inheritance for %1?\n"
                  "The host will stop getting the default profiles of the "
                  "workspace of the selected place and of its folders; the "
                  "profiles assigned to it by name stay; the profiles "
                  "already applied stay on the host without updates.")
            .arg(host_labels.constFirst());
    }

    return tr("Disable inheritance for %1?\n"
              "The hosts will stop getting the default profiles of their workspaces and "
              "folders entirely; the folders will keep their own default profiles and stop "
              "passing the ones above them on; the profiles assigned to them by name stay; "
              "the profiles already applied stay on the hosts without updates.")
        .arg((host_labels + group_labels).join(QStringLiteral(", ")));
}

//--------------------------------------------------------------------------------------------------
// The toggle of the inheritance stages the flags of the selection in the draft - they leave
// with Apply now, like every other change of this section - and asks the word it always
// asked: turning it off says what the hosts and the folders stop getting, turning it on says
// nothing, it only gives back what was taken away. Both panel buttons and the item of the
// context menu come through here.
void RouterProfilesWidget::toggleInheritanceForSelection(bool enable)
{
    const QList<QJsonObject> places = inheritancePlaces();
    if (places.isEmpty())
        return;

    if (!enable && MsgBox::question(this, disableInheritanceQuestion(places)) != MsgBox::Yes)
        return;

    // The two kinds of place take the word of their own state on the way up: a host goes to
    // "auto" - the personal choice is taken back, the folders and the workspace decide again,
    // and the legacy "enabled" reads as auto anyway - while a folder has no auto of its own,
    // "enabled" is the state it turns back on with. Disable is the same word for both.
    QList<QJsonObject> hosts;
    QList<QJsonObject> folders;
    for (const QJsonObject& node : places)
    {
        if (node.value("node").toString() == QLatin1String("group"))
            folders.append(node);
        else
            hosts.append(node);
    }

    if (!hosts.isEmpty())
        stageInheritanceForSelection(hosts, enable ? QStringLiteral("auto")
                                                   : QStringLiteral("disabled"));

    if (!folders.isEmpty())
        stageInheritanceForSelection(folders, enable ? QStringLiteral("enabled")
                                                     : QStringLiteral("disabled"));
}

//--------------------------------------------------------------------------------------------------
// What the global reset of |nodes| touches: the flags it turns on (as the entries the draft
// stages them in), the hosts they reach, and the words the confirmation is built from. A host
// reaches every workspace of it, a folder the hosts of its subtree in the workspace of the
// folder, a workspace every group and every host of it - a selection of several kinds merges
// into one scope, each place counted once.
RouterProfilesWidget::GlobalResetScope RouterProfilesWidget::globalResetScope(
    const QList<QJsonObject>& nodes) const
{
    GlobalResetScope scope;
    QSet<QString> flagged; // the flags already turned on for this selection

    // The workspaces a host is flagged in: its memberships, the flags it already carries and
    // its scalar workspace - the set the reset of a host turns, walked the way it always was.
    const auto workspaces_of = [](const RouterHost& host)
    {
        QSet<qint64> workspaces;
        for (const QPair<qint64, qint64>& membership : host.memberships)
            workspaces.insert(membership.first);
        for (auto it = host.workspace_inheritance.constBegin();
             it != host.workspace_inheritance.constEnd(); ++it)
        {
            workspaces.insert(it.key());
        }
        if (host.workspace_id > 0)
            workspaces.insert(host.workspace_id);
        return workspaces;
    };

    // The folder and every folder below it: the subtree a reset of a folder reaches.
    const auto subtree_of = [this](qint64 root_id)
    {
        QSet<qint64> ids;
        ids.insert(root_id);

        for (bool grew = true; grew;)
        {
            grew = false;
            for (const RouterGroup& group : std::as_const(groups_))
            {
                if (!ids.contains(group.entry_id) && ids.contains(group.parent_id))
                {
                    ids.insert(group.entry_id);
                    grew = true;
                }
            }
        }

        return ids;
    };

    const auto find_host = [this](const QString& host_id) -> const RouterHost*
    {
        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == host_id)
                return &host;
        }
        return nullptr;
    };

    // One host of the scope: named for the question and collected for the removals whether or
    // not its flag has to change, and staged only when it does. The state read is the one the
    // tree shows - the staged flag in the place of the stored one - because the reset answers
    // for what Apply will leave: a disabled staged a moment ago is a disabled place the reset
    // turns on, and a place stored disabled but staged otherwise follows the stage.
    const auto add_host = [&](const RouterHost& host, qint64 workspace_id)
    {
        const QString host_id = hostIdToString(host.host_id);

        if (!scope.host_ids.contains(host_id))
        {
            scope.host_ids.append(host_id);
            scope.host_labels.append(hostMention(host));
        }

        const QString key = host_id + QLatin1Char('/') + QString::number(workspace_id);
        if (flagged.contains(key))
            return;

        const QHash<qint64, qint64> staged = stagedHostFlags(host);
        const qint64 state = staged.contains(workspace_id)
                                 ? staged.value(workspace_id)
                                 : host.workspace_inheritance.value(workspace_id, 0);

        if (state == 2)
            scope.has_disabled = true;

        // Only a disabled place owes a flag. Auto is the very state the reset would stage, and
        // staging it over auto stages nothing - the draft would carry an entry that changes
        // nothing and the confirmation would name a host the reset does not touch. The legacy
        // "enabled" (1) reads as auto now - the default inheritance, nothing to turn on - so a
        // host carrying it is skipped like one already in auto.
        if (state != 2)
            return;

        flagged.insert(key);

        RouterProfileDraft::Entry entry;
        entry.operation = RouterProfileDraft::Operation::SET_INHERITANCE;
        entry.scope = QLatin1String(kScopeHost);
        entry.scope_id = host_id;
        entry.workspace_id = workspace_id;
        entry.inheritance_state = QStringLiteral("auto");
        entry.target_label = hostMention(host);
        scope.flags.append(entry);
    };

    // The staged flags of the folders, read once: a folder is stored enabled or disabled -
    // the tree reads anything else as enabled - and a staged flag stands in the place of the
    // stored one, the way the reset answers for what Apply will leave.
    const QHash<qint64, qint64> staged_groups = stagedGroupFlags();

    // One folder of the scope: a folder is stored enabled or disabled - the tree reads
    // anything else as enabled (storedInheritanceState) - so only a disabled one has a flag
    // to turn.
    const auto add_group = [&](const RouterGroup& group)
    {
        const QString key = QStringLiteral("g/") + QString::number(group.entry_id);
        if (flagged.contains(key))
            return;

        const qint64 state = staged_groups.contains(group.entry_id)
                                 ? staged_groups.value(group.entry_id)
                                 : (group.inheritance == 2 ? 2 : 1);

        if (state == 2)
            scope.has_disabled = true;

        if (state != 2)
            return;

        flagged.insert(key);

        RouterProfileDraft::Entry entry;
        entry.operation = RouterProfileDraft::Operation::SET_INHERITANCE;
        entry.scope = QLatin1String(kScopeSpace);
        entry.scope_id = QString::number(group.entry_id);
        entry.workspace_id = group.workspace_id;
        entry.inheritance_state = QStringLiteral("enabled");
        entry.target_label = group.name;
        scope.flags.append(entry);

        const QString label = folderLabel(group);
        if (!scope.group_labels.contains(label))
            scope.group_labels.append(label);
    };

    const auto place_of = [&](const QString& name)
    {
        if (!scope.place.isEmpty())
            scope.place += QStringLiteral(", ");
        scope.place += name;
    };

    for (const QJsonObject& node : nodes)
    {
        const QString kind = node.value("node").toString();

        if (kind == QLatin1String("host"))
        {
            const RouterHost* host = find_host(node.value("host_id").toString());
            if (!host)
                continue;

            place_of(hostMention(*host));

            // Every workspace of the host: the reset turns all of them, as it always did.
            for (const qint64 workspace_id : workspaces_of(*host))
                add_host(*host, workspace_id);

            continue;
        }

        if (kind == QLatin1String("group"))
        {
            scope.reaches_groups = true;
            const qint64 group_id = node.value("group_id").toInteger();

            for (const RouterGroup& group : std::as_const(groups_))
            {
                if (group.entry_id == group_id)
                {
                    place_of(folderLabel(group));
                    add_group(group);
                    break;
                }
            }

            // The hosts of the subtree - the folder and every folder below it - each flagged
            // in the workspace of its own membership, which is the workspace of the folder.
            const QSet<qint64> subtree = subtree_of(group_id);
            for (const RouterHost& host : std::as_const(hosts_))
            {
                for (const QPair<qint64, qint64>& membership : host.memberships)
                {
                    if (subtree.contains(membership.second))
                    {
                        add_host(host, membership.first);
                        break;
                    }
                }
            }

            continue;
        }

        if (kind != QLatin1String("workspace"))
            continue;

        scope.reaches_groups = true;
        const qint64 workspace_id = node.value("workspace_id").toInteger();

        for (const RouterWorkspace& workspace : std::as_const(workspaces_))
        {
            if (workspace.entry_id == workspace_id)
            {
                place_of(workspace.name);
                break;
            }
        }

        for (const RouterGroup& group : std::as_const(groups_))
        {
            if (group.workspace_id == workspace_id)
                add_group(group);
        }

        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (workspaces_of(host).contains(workspace_id))
                add_host(host, workspace_id);
        }
    }

    return scope;
}

//--------------------------------------------------------------------------------------------------
// Everything the global reset of the selection touches, collected in one place: the flags it
// turns on, the explicit assignments of its hosts it takes away, and the profiles those
// removals are about. Collected before the question is asked, so the question and the
// staging read exactly the same thing.
RouterProfilesWidget::GlobalResetPlan RouterProfilesWidget::globalResetPlan(
    const QList<QJsonObject>& nodes) const
{
    GlobalResetPlan plan;
    plan.scope = globalResetScope(nodes);

    // Every profile the hosts of the scope carry by name right now, draft included.
    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();
        plan.profiles.insert(profile.value("id").toString(), profile);
    }

    for (const QJsonValue& value : effectiveAssignments())
    {
        const QJsonObject row = value.toObject();
        if (row.value("scope").toString() != QLatin1String(kScopeHost))
            continue;

        if (plan.scope.host_ids.contains(row.value("scope_id").toString()))
        {
            plan.removals.append(
                { row.value("scope_id").toString(), row.value("profile_id").toString() });
        }
    }

    for (const QPair<QString, QString>& removal : std::as_const(plan.removals))
    {
        const QString name =
            plan.profiles.value(removal.second).value("name").toString(removal.second);
        if (!plan.profile_names.contains(name))
            plan.profile_names.append(name);
    }
    plan.profile_names.sort();

    return plan;
}

//--------------------------------------------------------------------------------------------------
// The question the reset asks, scaled to what it touches: a selection of hosts keeps the
// wording it has always had, a folder or a workspace names the groups and the hosts it
// reaches - the folders with the workspace they stand in - and every list of names is cut
// short with a count of the rest, so a reset of a whole workspace still reads as one
// sentence.
QString RouterProfilesWidget::globalResetQuestion(const GlobalResetPlan& plan) const
{
    // A question has to stay readable when the reset reaches hundreds of places: the first
    // few names and a count of the rest.
    const auto shortened = [](const QStringList& names)
    {
        constexpr int kLimit = 5;
        if (names.size() <= kLimit)
            return names.join(QStringLiteral(", "));

        return tr("%1 and %2 more")
            .arg(names.mid(0, kLimit).join(QStringLiteral(", ")))
            .arg(names.size() - kLimit);
    };

    const GlobalResetScope& scope = plan.scope;

    // A selection of folders or a workspace reaches the groups as well, and the question says
    // so; a selection of hosts alone keeps the wording it has always had.
    if (!scope.reaches_groups)
    {
        if (plan.profile_names.isEmpty())
        {
            return tr("Enable inheritance for %1 in all of its workspaces?").arg(scope.place);
        }

        return tr("Enable inheritance for %1 in all of its workspaces and remove the "
                  "profiles %2 from it?")
            .arg(scope.place, shortened(plan.profile_names));
    }

    QString question =
        tr("Enable inheritance in %1 (groups: %2; hosts: %3)?")
            .arg(scope.place,
                 scope.group_labels.isEmpty() ? QStringLiteral("—")
                                              : shortened(scope.group_labels),
                 scope.host_labels.isEmpty() ? QStringLiteral("—")
                                             : shortened(scope.host_labels));

    if (!plan.profile_names.isEmpty())
    {
        question += QStringLiteral("\n") +
                    tr("Remove the profiles %1 from them?").arg(shortened(plan.profile_names));
    }

    return question;
}

//--------------------------------------------------------------------------------------------------
// The flags and the removals of |plan| into the draft: one Apply sends both, which is the
// point of it - a flag and the removal of the profiles it stops protecting go out together
// or not at all. The flags are staged first, and the draft sends them before the assignments
// (see rankOf), so the journal reads with the decision before what follows from it.
void RouterProfilesWidget::stageGlobalReset(const GlobalResetPlan& plan)
{
    for (const RouterProfileDraft::Entry& entry : plan.scope.flags)
        draft_.stage(entry);

    // The removals, one entry per host and profile, in the very shape the left arrow stages.
    QHash<QString, QString> host_labels;
    for (const RouterHost& host : std::as_const(hosts_))
        host_labels.insert(hostIdToString(host.host_id), hostMention(host));

    for (const QPair<QString, QString>& removal : plan.removals)
    {
        const QJsonObject profile = plan.profiles.value(removal.second);

        RouterProfileDraft::Entry entry;
        entry.operation = RouterProfileDraft::Operation::UNASSIGN;
        entry.profile_id = removal.second;
        entry.profile_name = profile.value("name").toString();
        entry.profile_kind = profile.value("kind").toString();
        entry.scope = QLatin1String(kScopeHost);
        entry.scope_id = removal.first;
        entry.target_label = host_labels.value(removal.first, removal.first);
        entry.users = profileUserNames(profile);
        entry.disabled_users = payloadDisabledUserNames(profile.value("payload"));
        draft_.stage(entry);
    }

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
// The global reset turns the inheritance on wherever the selection reaches - every workspace
// of a selected host, the subtree of a selected folder, every group and host of a selected
// workspace - and stages the removal of every profile those hosts carry by name. Everything
// goes into the draft now: one Apply sends the flags and the removals together, and the
// confirmation of the reset stays because it is what explains the scale of it. The flags only
// govern the defaults of the workspaces, an explicit assignment keeps applying however the
// flag stands, so the profiles named in the confirmation stay on the hosts until Apply sends
// their removal.
void RouterProfilesWidget::onGlobalResetPressed()
{
    const GlobalResetPlan plan = globalResetPlan(selectedAssignmentNodes());

    if (plan.scope.flags.isEmpty() && plan.removals.isEmpty())
        return;

    if (MsgBox::question(this, globalResetQuestion(plan)) != MsgBox::Yes)
        return;

    stageGlobalReset(plan);
}

//--------------------------------------------------------------------------------------------------
// The ids of the hosts of |nodes|, in the order of appearance and without repeats: a host of
// several places appears under each of them - the assignment belongs to the host, not to the
// place it is shown at - and the command goes per host, once.
QStringList RouterProfilesWidget::forceApplyHosts(const QList<QJsonObject>& nodes) const
{
    QStringList result;

    for (const QJsonObject& node : nodes)
    {
        if (node.value("node").toString() != QLatin1String("host"))
            continue;

        const QString host_id = node.value("host_id").toString();
        if (!host_id.isEmpty() && !result.contains(host_id))
            result.append(host_id);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
// The labels of |host_ids| as the section names them, the unknown ones as their id.
QStringList RouterProfilesWidget::hostLabelsOf(const QStringList& host_ids) const
{
    QStringList result;

    for (const QString& host_id : host_ids)
    {
        QString label = host_id;

        for (const RouterHost& host : std::as_const(hosts_))
        {
            if (hostIdToString(host.host_id) == host_id)
            {
                label = hostMention(host);
                break;
            }
        }

        result.append(label);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
// The question the force apply asks: the hosts it names with the labels the section uses, cut
// short with a count of the rest the way the question of the global reset is, and the word
// that the local changes on them are overwritten by the profiles - the application does not
// know about a change made on the host by hand, and this is what puts the profiles back.
QString RouterProfilesWidget::forceApplyQuestion(const QStringList& host_ids) const
{
    const QStringList labels = hostLabelsOf(host_ids);

    // A question has to stay readable when the selection holds hundreds of hosts: the first
    // few names and a count of the rest.
    constexpr int kLimit = 5;
    const QString named = labels.size() <= kLimit
                              ? labels.join(QStringLiteral(", "))
                              : tr("%1 and %2 more")
                                    .arg(labels.mid(0, kLimit).join(QStringLiteral(", ")))
                                    .arg(labels.size() - kLimit);

    return tr("Force apply the profiles to %1?\n"
              "The profiles are sent again and overwrite the hosts: any change made locally "
              "on them - users, settings - is replaced by what the profiles say they have.")
        .arg(named);
}

//--------------------------------------------------------------------------------------------------
// The button of the force apply: the hosts of the selection go out one command after another,
// after the question that says the local changes on them are overwritten. The hosts and the
// folders of the selection reach it through forceApplyHosts - a folder or a workspace gives
// the command nothing of its own.
void RouterProfilesWidget::onForceApplyPressed()
{
    const QStringList host_ids = forceApplyHosts(selectedAssignmentNodes());
    if (host_ids.isEmpty() || force_apply_in_flight_)
        return;

    if (MsgBox::question(this, forceApplyQuestion(host_ids)) != MsgBox::Yes)
        return;

    startForceApply(host_ids);
}

//--------------------------------------------------------------------------------------------------
// The run of the force apply commands: the hosts go out one after another, the failure of one
// is collected and shown in a single box at the end - a run of several hosts must not spam one
// box per host - and the section reads itself again when the last answer comes. The flag keeps
// the button out of the way of the run, the way the draft run keeps Apply and Discard out of
// the way of itself.
void RouterProfilesWidget::startForceApply(const QStringList& host_ids)
{
    force_apply_in_flight_ = true;
    updateAssignmentButtons();

    const auto ids = std::make_shared<QStringList>(host_ids);
    const auto failed_hosts = std::make_shared<QStringList>();

    const auto send_next = std::make_shared<std::function<void(size_t)>>();
    // The chain holds only a weak reference to its own holder: a strong one is a cycle that
    // never drops, one leaked block per run. While an answer is on its way the strong
    // reference lives in the callback waiting for it, so the chain cannot die mid-run and
    // dies by itself when the run is over.
    const std::weak_ptr<std::function<void(size_t)>> weak_next = send_next;
    *send_next = [this, ids, failed_hosts, weak_next](size_t index)
    {
        if (index >= static_cast<size_t>(ids->size()))
        {
            force_apply_in_flight_ = false;
            updateAssignmentButtons();

            if (!failed_hosts->isEmpty())
            {
                MsgBox::warning(this,
                                tr("Failed to force apply the profiles: %1")
                                    .arg(hostLabelsOf(*failed_hosts)
                                             .join(QStringLiteral(", "))));
            }

            // The queue of every host changed: the journal is read again, once, the way the
            // draft run reads the section after itself.
            fetchProfileList();
            return;
        }

        RouterSession* session = RouterController::session();
        if (!session)
        {
            // A lost session stops the run: the rest of the hosts keep nothing queued.
            force_apply_in_flight_ = false;
            updateAssignmentButtons();
            MsgBox::warning(this, tr("No session to the router."));
            return;
        }

        const QString host_id = ids->at(static_cast<int>(index));

        // What keeps the chain alive while this answer is on its way.
        const std::shared_ptr<std::function<void(size_t)>> keep_alive = weak_next.lock();

        const QJsonObject params{ { "host_id", host_id } };

        session->profileCommand(
            proto::router::kCommandProfileForceApply,
            QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact)).toStdString(),
            { this, [this, host_id, failed_hosts, keep_alive,
                     index](const proto::router::ProfileResult& result)
        {
            if (result.error_code() != proto::router::kErrorOk)
            {
                // The failure of one host does not stop the run and does not get a box of its
                // own: it is collected and shown once, at the end.
                failed_hosts->append(host_id);
            }

            if (keep_alive)
                (*keep_alive)(index + 1);
        } });
    };

    (*send_next)(0);
}

//--------------------------------------------------------------------------------------------------
// The question the clear apply asks: the host its records go with - the label the journal names
// it by - and the profiles the clear will touch. A host the router knows keeps the rows the flag
// says it carries - the applied ones, and the newer-version rows queued while it still has the
// old profile - so only the work it never received is named; every row of a host the router does
// not know goes, and every one of them is named.
QString RouterProfilesWidget::clearApplyQuestion(const QString& host_id) const
{
    const bool known = hostIsKnown(host_id);

    QStringList names;
    for (const QJsonValue& value : std::as_const(apply_))
    {
        const QJsonObject row = value.toObject();
        if (row.value("host_id").toString() != host_id)
            continue;

        // The rows the clear keeps of a known host: an applied one, and one the flag says the
        // host carries - the newer-version rows queued while it still has the old profile.
        if (known && (row.value("state").toString() == QLatin1String("applied") ||
                      row.value("host_has_profile").toBool()))
            continue;

        const QString profile_id = row.value("profile_id").toString();
        QString name = profile_id;
        for (const QJsonValue& value : std::as_const(profiles_))
        {
            const QJsonObject profile = value.toObject();
            if (profile.value("id").toString() == profile_id)
            {
                name = profile.value("name").toString();
                break;
            }
        }
        names.append(name);
    }

    const QStringList labels = hostLabelsOf(QStringList{ host_id });
    const QString profiles = names.join(QStringLiteral(", "));

    if (known)
    {
        return tr("Remove the queued apply records of host %1 (profiles: %2)?")
            .arg(labels.constFirst(), profiles);
    }

    return tr("Remove all apply records of host %1 (profiles: %2)?")
        .arg(labels.constFirst(), profiles);
}

//--------------------------------------------------------------------------------------------------
// The button of the journal: the apply records of the selected host go to the router behind the
// question that names the host and the profiles the clear will touch - the work it never
// received of a host the router knows, every row of one that is gone. What the host carries is
// left as it stands: nothing is reconciled and nothing is applied again, the way the command
// itself says. The journal is read again when the answer comes, the way sendProfileCommand reads
// it after every command, and the button stays off for as long as the command is on its way.
void RouterProfilesWidget::onRemoveApplyPressed()
{
    const QList<QTreeWidgetItem*> selected = ui->tree_apply->selectedItems();
    if (selected.size() != 1 || clear_apply_in_flight_)
        return;

    const QString host_id = selected.first()->data(0, Qt::UserRole).toString();
    if (host_id.isEmpty())
        return;

    if (MsgBox::question(this, clearApplyQuestion(host_id)) != MsgBox::Yes)
        return;

    clear_apply_in_flight_ = true;
    updateApplyButtons();

    sendProfileCommand(
        proto::router::kCommandProfileClearApply,
        QJsonObject{ { "host_id", host_id } },
        [this](const QJsonObject&)
        {
            clear_apply_in_flight_ = false;
            updateApplyButtons();
        },
        tr("Failed to remove the apply records: %1"),
        [this]
        {
            clear_apply_in_flight_ = false;
            updateApplyButtons();
        });
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onAssignmentContextMenu(const QPoint& pos)
{
    QTreeWidgetItem* item = ui->tree_assignments->itemAt(pos);
    if (!item)
        return;

    // A right click inside the selection keeps the selection: the menu acts on all of it. One
    // on a place outside of it selects that place alone - the behavior of the tree itself.
    if (!ui->tree_assignments->selectionModel()->isSelected(
            ui->tree_assignments->indexFromItem(item)))
    {
        ui->tree_assignments->setCurrentItem(item);
    }
    updateAssignmentButtons();

    // The whole set of the section's actions, on the selection under the mouse: assigning and
    // taking the selected profile back, resetting an explicit assignment to what the host
    // inherits, the flags of the inheritance, the global reset, and the draft controls. The
    // items keep the enabled state of the panel buttons they mirror, so the menu and the
    // buttons can not disagree about what the selection can take; a workspace has no flag of
    // its own, so only the actions that reach it stand for it.
    AutoQPointer<QMenu> menu(new QMenu(this));

    QAction* action_assign = menu->addAction(tr("Assign profile"));
    action_assign->setEnabled(ui->button_transfer_right->isEnabled());
    QAction* action_unassign = menu->addAction(tr("Remove assignment"));
    action_unassign->setEnabled(ui->button_transfer_left->isEnabled());
    QAction* action_reset = menu->addAction(tr("Reset to inherited"));
    action_reset->setEnabled(ui->button_reset_inherited->isEnabled());

    menu->addSeparator();
    QAction* action_enable = menu->addAction(tr("Enable inheritance"));
    action_enable->setEnabled(ui->button_enable_inheritance->isEnabled());
    QAction* action_disable = menu->addAction(tr("Disable inheritance"));
    action_disable->setEnabled(ui->button_disable_inheritance->isEnabled());
    QAction* action_global = menu->addAction(tr("Global profile reset"));
    action_global->setEnabled(ui->button_global_reset->isEnabled());

    menu->addSeparator();
    QAction* action_force = menu->addAction(tr("Force apply"));
    action_force->setEnabled(ui->button_force_apply->isEnabled());
    QAction* action_apply = menu->addAction(ui->button_apply->text());
    action_apply->setEnabled(ui->button_apply->isEnabled());
    QAction* action_discard = menu->addAction(ui->button_discard->text());
    action_discard->setEnabled(ui->button_discard->isEnabled());

    const QAction* chosen = menu->exec(ui->tree_assignments->viewport()->mapToGlobal(pos));
    if (chosen == nullptr)
        return;

    if (chosen == action_assign)
        onTransferRightPressed();
    else if (chosen == action_unassign)
        onTransferLeftPressed();
    else if (chosen == action_reset)
        onResetToInheritedPressed();
    else if (chosen == action_enable)
        onEnableInheritancePressed();
    else if (chosen == action_disable)
        onDisableInheritancePressed();
    else if (chosen == action_global)
        onGlobalResetPressed();
    else if (chosen == action_force)
        onForceApplyPressed();
    else if (chosen == action_apply)
        onApplyPressed();
    else if (chosen == action_discard)
        onDiscardPressed();
}

//--------------------------------------------------------------------------------------------------
bool RouterProfilesWidget::canResetToInherited(const QJsonObject& node) const
{
    if (selected_profile_id_.isEmpty() || node.value("node").toString() != QLatin1String("host"))
        return false;

    // Only a host that carries an explicit assignment of the selected profile has anything to
    // reset, and only the state the tree shows counts: an assignment already staged for
    // removal is not one.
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

    const QString host_label = host ? hostMention(*host) : host_id;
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
            row.value("scope_id").toString() == host_id)
        {
            without.removeAt(i);
        }
    }

    QString source;
    if (host)
    {
        // The folder-by-id map once: the chain and the source phrase below read it, and it is
        // the same map the tree rebuild works from.
        QHash<qint64, RouterGroup> group_by_id;
        group_by_id.reserve(groups_.size());
        for (const RouterGroup& group : std::as_const(groups_))
            group_by_id.insert(group.entry_id, group);

        const QList<RouterProfileParams::EffectiveProfile> in_effect =
            RouterProfileParams::effectiveProfiles(
                without, profiles_, QLatin1String(kScopeHost), host_id,
                RouterProfileParams::spaceChainForHost(group_by_id, *host),
                RouterProfileParams::workspaceChainForHost(*host),
                profile.value("kind").toString(),
                // The places this host refuses, with the flags this section has staged - the
                // same reading the host's column takes, so the question does not promise a
                // profile the tree will cut off once the staged flags are applied.
                RouterProfileParams::refusedDefaultPlaces(groups_, *host, stagedHostFlags(*host),
                                                          stagedGroupFlags()));

        for (const RouterProfileParams::EffectiveProfile& entry : in_effect)
        {
            if (entry.profile_id == selected_profile_id_)
            {
                source = sourcePhrase(entry, group_by_id);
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

    return text;
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onResetToInheritedPressed()
{
    // Every selected host that carries an explicit assignment of the selected profile is reset
    // in one go - the same record per host the left arrow stages, with the question per host
    // so the user sees where each of them falls back to. A host shown in several places is
    // one host with one assignment, so its row in the tree only supplies it once.
    QList<QJsonObject> resettable;
    QSet<QString> seen_host_ids;
    for (const QJsonObject& node : selectedAssignmentNodes())
    {
        if (!canResetToInherited(node))
            continue;

        const QString host_id = node.value("host_id").toString();
        if (seen_host_ids.contains(host_id))
            continue;

        seen_host_ids.insert(host_id);
        resettable.append(node);
    }

    if (resettable.isEmpty())
        return;

    // A question has to stay readable when the selection holds hundreds of hosts: the first
    // few groups carry the full question of where they fall back to, the rest is a count.
    constexpr int kLimit = 5;
    const int listed = std::min(static_cast<int>(resettable.size()), kLimit);
    QStringList questions;
    for (int i = 0; i < listed; ++i)
        questions.append(resetToInheritedText(resettable.at(i).value("host_id").toString()));

    if (resettable.size() > listed)
        questions.append(tr("Also resetting %n more host(s).", "",
                            static_cast<int>(resettable.size()) - listed));

    if (MsgBox::question(this, questions.join(QStringLiteral("\n\n"))) != MsgBox::Yes)
        return;

    for (const QJsonObject& node : resettable)
        stageUnassignment(node);

    updateDraftButtons();
    rebuildAssignments();
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::stageResetToInherited(const QJsonObject& node)
{
    // The record the left arrow stages, by name: Apply and the router see one and the
    // same thing under two names, and a test pins the two to each other.
    unassignNode(node);
}

//--------------------------------------------------------------------------------------------------
// The full text of the journal row of |item|: the host and, for every record of it, the profile,
// state, version, last attempt and the whole detail - what the row's columns hold, without the
// elision of the table. Double-clicking the row opens it in a window of its own.
QString RouterProfilesWidget::applyDetailsText(const QTreeWidgetItem* item) const
{
    if (!item)
        return QString();

    const QJsonArray rows = QJsonDocument::fromJson(
        item->data(0, Qt::UserRole + 1).toByteArray()).array();
    if (rows.isEmpty())
        return QString();

    const QTreeWidgetItem* header = ui->tree_apply->headerItem();
    QStringList blocks;
    for (const QJsonValue& value : rows)
    {
        const QJsonObject row = value.toObject();
        const QString profile_id = row.value("profile_id").toString();
        QString profile_name = profile_id;
        for (const QJsonValue& profile_value : std::as_const(profiles_))
        {
            const QJsonObject profile = profile_value.toObject();
            if (profile.value("id").toString() == profile_id)
            {
                profile_name = profile.value("name").toString();
                break;
            }
        }

        const QString state = row.value("state").toString();
        const qint64 version = row.value("version").toInteger();
        const qint64 last_attempt = row.value("last_attempt").toInteger();
        const QString attempt = last_attempt > 0
                                    ? QDateTime::fromSecsSinceEpoch(last_attempt, Qt::LocalTime)
                                          .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                                    : QStringLiteral("-");
        const QString detail = row.value("detail").toString();

        QStringList lines;
        lines.append(QStringLiteral("%1: %2").arg(header->text(1), profile_name));
        lines.append(QStringLiteral("%1: %2").arg(header->text(2), applyStateText(state)));
        lines.append(QStringLiteral("%1: v%2").arg(header->text(3), QString::number(version)));
        lines.append(QStringLiteral("%1: %2").arg(header->text(4), attempt));
        lines.append(QStringLiteral("%1: %2").arg(header->text(5),
                                                   detail.isEmpty() ? QStringLiteral("-") : detail));
        blocks.append(lines.join(QLatin1Char('\n')));
    }

    return QStringLiteral("%1: %2\n\n%3")
        .arg(header->text(0), item->text(0), blocks.join(QStringLiteral("\n\n")));
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::onApplyItemDoubleClicked(QTreeWidgetItem* item, int /* column */)
{
    const QString text = applyDetailsText(item);
    if (text.isEmpty())
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Apply state"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* view = new QPlainTextEdit(&dialog);
    view->setReadOnly(true);
    view->setPlainText(text);
    layout->addWidget(view);
    auto* button_box = new DialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(button_box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(button_box);
    dialog.resize(560, 360);
    dialog.exec();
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
                                           { "is_default", entry.is_default } });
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
            case RouterProfileDraft::Operation::SET_INHERITANCE:
            {
                // A flag of the inheritance changes no assignment: the columns of the tree
                // read it through the state of the place, not through this list.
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
                labels.append(hostMention(host));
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
                labels.append(hostMention(host));
        }

        context.scope_hosts.insert(key, labels);
    }

    for (const RouterHost& host : std::as_const(hosts_))
    {
        const QString key = QStringLiteral("host:%1").arg(hostIdToString(host.host_id));
        context.scope_labels.insert(key, hostMention(host));
        context.scope_hosts.insert(key, { hostMention(host) });
    }

    // The hosts every profile reaches today: its explicit hosts and the hosts of its default
    // folders.
    for (const QJsonValue& value : profiles_)
    {
        const QJsonObject profile = value.toObject();
        const QString profile_id = profile.value("id").toString();

        QSet<QString> labels;

        for (const QJsonValue& row_value : assignments_)
        {
            const QJsonObject row = row_value.toObject();
            if (row.value("profile_id").toString() != profile_id)
                continue;

            const QString key = row.value("scope").toString() + QLatin1Char(':') +
                                row.value("scope_id").toString();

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
            // The same labels the scope holds - the mentions, so the comparison reads the very
            // strings the summary shows and two hosts of one name stay apart.
            if (labels.contains(hostMention(host)))
                reached.append(hostMention(host));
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
            // The flags of the inheritance changed the records the tree draws from - the
            // marks and the columns read them - so the tree is read again too, not only the
            // list of profiles and assignments.
            fetchTreeData();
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
            case RouterProfileDraft::Operation::SET_INHERITANCE:
            {
                // The same state commands the toggle of the inheritance used to send on its
                // own: the host with the workspace of the flag, the folder with itself.
                command_name = entry.scope == QLatin1String(kScopeHost)
                                   ? proto::router::kCommandProfileSetHostInheritance
                                   : proto::router::kCommandProfileSetGroupInheritance;
                failure_title = tr("Failed to change the inheritance: %1");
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
            [this]
            {
                endDraftRun();

                // The flags that went out before the refusal are on the router now, and the
                // entries that stayed staged still show their overlay: the tree reads the
                // stored state back the same way it does at the end of a successful run.
                fetchTreeData();
            });
    };

    (*send_next)(0);
}

//--------------------------------------------------------------------------------------------------
void RouterProfilesWidget::showEvent(QShowEvent* event)
{
    ContentWidget::showEvent(event);

    // No saved header state: the host column starts out twice as wide as either profile
    // column - half of the viewport against a quarter for each profile column. Done here, on
    // the first show, because only now does the viewport have its real width; a restored state
    // is left alone.
    if (!assignments_columns_restored_ && !assignments_columns_sized_)
    {
        assignments_columns_sized_ = true;

        QHeaderView* header = ui->tree_assignments->header();
        const int viewport = ui->tree_assignments->viewport()->width();
        if (viewport > 0)
        {
            static const int kShares[] = { 50, 25, 25 };
            int used = 0;
            for (int section = 0; section < 2; ++section)
            {
                const int width = std::max(1, viewport * kShares[section] / 100);
                header->resizeSection(section, width);
                used += width;
            }
            header->resizeSection(2, std::max(1, viewport - used));
        }
    }

    // The apply-status table is not equal sixths: the host and the profile names take the most,
    // the version stays narrow, the rest goes to the attempt and details. All columns remain
    // manually resizable and a saved header state is left as the user had it.
    if (!apply_columns_restored_ && !apply_columns_sized_)
    {
        apply_columns_sized_ = true;

        QHeaderView* header = ui->tree_apply->header();
        const int sections = ui->tree_apply->columnCount();
        const int viewport = ui->tree_apply->viewport()->width();
        if (sections == 6 && viewport > 0)
        {
            // Shares of the viewport: host, host profile, status, version, attempt, details.
            static const int kShares[] = { 20, 20, 11, 6, 18, 25 };
            int used = 0;
            for (int section = 0; section < sections - 1; ++section)
            {
                const int width = std::max(1, viewport * kShares[section] / 100);
                header->resizeSection(section, width);
                used += width;
            }
            header->resizeSection(sections - 1, std::max(1, viewport - used));
        }
    }

    // The journal refreshes itself while the section is open, the way the updates section
    // polls its progress - and only then: a hidden section asks the router for nothing. The
    // flag comes back with the timer: hideEvent takes it down on every hide - another tab,
    // another item of the sidebar, a search - and showRouter() is only ever called from the
    // first click on the item, so without this the tick would read a hidden section forever
    // and the journal would stop refreshing itself until the section is reopened by hand.
    shown_ = true;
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
