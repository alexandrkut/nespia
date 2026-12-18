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

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_HOSTS_WIDGET_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_HOSTS_WIDGET_H

#include <QHash>
#include <QPoint>

#include <memory>

#include "client/config.h"
#include "client/page_model.h"
#include "client/desktop/management/content_widget.h"
#include "client/desktop/management/host_list_model.h"
#include "client/router/router_types.h"

namespace Ui {
class RouterHostsWidget;
} // namespace Ui

class QTimer;

namespace proto::router {
class HostFilter;
} // namespace proto::router

class RouterHostsWidget final : public ContentWidget
{
    Q_OBJECT

public:
    explicit RouterHostsWidget(QWidget* parent = nullptr);
    ~RouterHostsWidget() final;

    void showRouter();
    void setMimeType(const QString& mime_type);

    // Applies a new page size from the settings: resets to the first page, drops the cached
    // pages of the old size and refetches.
    void setHostsPageSize(qint64 page_size);
    bool hasSelectedHost() const;
    HostId selectedHostId() const;
    HostConfig selectedHostConfig() const;
    QList<RouterHost> selectedHosts() const;
    QList<RouterHost> selectedOnlineHosts() const;

    void copyCurrentHostRow();
    void copyCurrentHostColumn(int column);

    // ContentWidget implementation.
    QVariantMap saveState() final;
    void restoreState(const QVariantMap& state) final;
    bool canReload() const final { return true; }
    void reload() final;
    bool canSave() const final { return true; }
    void save() final;

public slots:
    void onModifyHost();
    void onHostUpdateConfig();
    void onHostUsers();
    void onHostFullConfig();
    void onHostsAddUser();
    void onHostsRemoveUser();
    void onHostsUpdateConfig();
    void onHostsFullConfig();

signals:
    void sig_currentChanged();
    void sig_contextMenu(const QPoint& global_pos, int column);
    void sig_activated();

protected:
    // QObject implementation.
    bool eventFilter(QObject* watched, QEvent* event) final;

private slots:
    void onHostListReceived(const RouterHostList& list);
    void onWorkspaceListReceived(const RouterWorkspaceList& list);
    void onHostContextMenu(const QPoint& pos);
    void onHeaderContextMenu(const QPoint& pos);
    void onHostsPageChanged(int index);
    void onHostsPrevClicked();
    void onHostsNextClicked();
    void onHostsSortChanged();
    void onFilterChanged();
    void onFilterReset();

private:
    void fetchHosts();
    void fetchWorkspaces();
    void updateWorkspaceFilter();
    proto::router::HostFilter hostFilter() const;
    void clearFilter();
    void updateHostsPagination();
    void updateCountLabel();
    void startDrag();
    QString workspaceNameById(qint64 workspace_id) const;
    void saveHostsToFile();

    std::unique_ptr<Ui::RouterHostsWidget> ui;
    QString mime_type_;
    QPoint start_pos_;
    QTimer* filter_timer_ = nullptr;

    // Maps workspace entry_id -> name, kept in sync via onWorkspaceListReceived. Used to populate
    // the workspace column without a dedicated workspaces view. The names here are the clean
    // ones: the filter sorts by them and the file export writes them.
    QHash<qint64, QString> workspace_names_;

    // The same map with the landing mark ("*" before the name) - what the workspace column of
    // the host list and the filter combo show. Display only: the filter still selects by id.
    QHash<qint64, QString> workspace_display_names_;

    HostListModel* model_ = nullptr;
    PageModel hosts_page_;
    bool shown_ = false;

    // A bulk flow is going: its profile and telemetry fetches spin nested event loops that are
    // not modal, so the window stays live while one runs and a second entry into a flow would
    // start a second one over the same selection. Held by ScopedFlowFlag for the whole flow.
    bool bulk_flow_in_flight_ = false;

    Q_DISABLE_COPY_MOVE(RouterHostsWidget)
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_HOSTS_WIDGET_H
