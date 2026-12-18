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

#ifndef ROUTER_WORKERS_HOST_WORKER_H
#define ROUTER_WORKERS_HOST_WORKER_H

#include <QPointer>
#include <QString>

#include <functional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/scoped_qpointer.h"
#include "base/peer/host_id.h"
#include "base/threading/worker.h"
#include "proto/router_client.h"
#include "proto/router_host.h"
#include "proto/router_peer.h"
#include "router/profile_apply.h"
#include "router/storage/profile_storage.h"

class Host;
class TcpServer;
class QTimer;

class HostWorker final : public Worker
{
    Q_OBJECT

public:
    HostWorker();
    ~HostWorker() final;

    struct RemoveHostResult
    {
        std::string_view error_code;
        bool scheduled = false;
        bool online = false;
    };

    using TempHostListCallback = std::function<void(proto::router::TempHostList&&)>;
    using ResultCallback = std::function<void(bool)>;
    using RemoveHostCallback = std::function<void(RemoveHostResult&&)>;
    using ErrorCodeCallback = std::function<void(std::string_view)>;

    // Asynchronous request-response API. May be called from any thread: the request is processed
    // in the worker thread and |callback| runs in the caller thread. The callback is dropped if
    // |context| is destroyed before the response arrives.

    // Builds one page of the list of connected temporary hosts, ordered by temporary id. |portable|
    // picks the Quick Support hosts or the unapproved ones. A request without a valid page is answered
    // with "invalid_request".
    void requestTempHostList(bool portable, qint64 offset, qint64 count, QObject* context,
                             TempHostListCallback callback);

    // Disconnects the host |host_id|, or every connected host if |host_id| is kAllHostsId. The
    // callback receives false if |host_id| is not connected.
    void disconnectHost(HostId host_id, QObject* context, ResultCallback callback);

    // Schedules removal of |host_id| and, if the host is online, delivers the remove command
    // to it. A temporary host has nothing in the database and is only sent the command.
    void removeHost(HostId host_id, QObject* context, RemoveHostCallback callback);

    // Asks the online host |host_id| to check for updates. The callback receives false if
    // |host_id| is not connected.
    void updateHost(HostId host_id, QObject* context, ResultCallback callback);

    // Sends a configuration command (name + JSON params) to the online host |host_id| and
    // delivers its reply through |callback|. The callback receives "host_offline" if the host
    // is not connected, "timeout" if it does not answer within 15 seconds, or the error code
    // and the JSON result reported by the host.
    using HostConfigCallback = std::function<void(std::string_view error_code, const std::string& result)>;
    void setHostConfig(HostId host_id, const std::string& command_name, const std::string& params,
                       QObject* context, HostConfigCallback callback);

    // Called when a host answers a configuration command.
    void onHostConfigResult(Host* host, const std::string& command_name, const std::string& error_code,
                            const std::string& result);
    // Approves the temporary host |host_id|: persists its key and drops the temporary connection
    // so the host reconnects and receives its permanent id.
    void approveHost(HostId host_id, QObject* context, ErrorCodeCallback callback);

    // Delivers the connection offer to the host |host_id|.
    // Fire-and-forget: if the host has disconnected, the offer is dropped.
    void sendConnectionOffer(HostId host_id, const proto::router::ConnectionOffer& offer);

    // Sends the profiles queued for |host_id|, one after the other, through setHostConfig. May be
    // called from any thread: the work happens in the worker thread. A host that is not connected
    // gets nothing and its rows stay pending until it connects.
    // |allow_freeze| is passed to the reconcile that re-queues what the host owes: it stays on
    // for the ordinary actions (a profile command, a flag, an approval), and an edit that moved
    // the host turns it off - the host left its old place, so the defaults it had applied there
    // are taken off it instead of staying frozen.
    void applyProfiles(HostId host_id, bool allow_freeze = true);

public slots:
    // Sends the update command with |params| to the host |host_id|. If the host has disconnected,
    // the command is dropped.
    void onUpdateHost(HostId host_id, const QByteArray& params);

signals:
    // Emitted from the worker thread when host state changes; |flags| are ClientWorker NOTIFY_* bits.
    void sig_notify(quint32 flags);

    // Emitted when the host answers a configuration command sent through sendConfigCommand.
    void sig_hostConfigResult(Host* host, const std::string& command_name, const std::string& error_code,
                              const std::string& result);

protected:
    // Worker implementation.
    void onPrepare() final;
    void onStart() final;
    void onStop() final;
    void onTimer(TimePoint now) final;

private slots:
    void onNewHostConnection();
    void onHostFinished();
    void onHostIdAssigned(HostId host_id);

private:
    void removeHostSession(Host* host);
    Host* hostByHostId(HostId host_id);
    void publishHostState(HostId host_id);
    void flushOfflineHosts();
    void applyProfilesNow(HostId host_id, bool allow_freeze);
    proto::router::TempHostList doTempHostList(bool portable, qint64 offset, qint64 count) const;
    bool doDisconnectHost(HostId host_id);
    RemoveHostResult doRemoveHost(HostId host_id);
    bool doUpdateHost(HostId host_id);
    std::string_view doApproveHost(HostId host_id);

    ScopedQPointer<TcpServer> server_;
    std::vector<Host*> hosts_;

    // Pending configuration-command callbacks, keyed by host id. One command at a time per host.
    // The timer belongs to its command: it is stopped with the slot, and its generation tells a
    // stale timeout apart from the command it was armed for.
    struct PendingConfigCommand
    {
        QPointer<QObject> context;
        HostConfigCallback callback;
        QTimer* timer = nullptr;  // Owned by the worker; stopped and dropped with the slot.
        quint64 generation = 0;   // Identifies the command for its own timeout.
    };

    std::unordered_map<HostId, PendingConfigCommand> pending_config_callbacks_;

    // Hands the failure of the connection to the caller waiting on |host_id| - the slot is
    // taken, its timer stopped - and drops it, so a reconnect may send again. No-op when
    // nothing is pending.
    void failPendingConfigCommand(HostId host_id, std::string_view error_code);

    // The timeout of one configuration command. Tests shorten it; the production value is the
    // 15 seconds the host has always had to answer.
    int config_command_timeout_ms_ = 15000;
    quint64 config_command_serial_ = 0;

    // The holder of each assigned host id. At most one holder per id at any moment; a reconnecting
    // host displaces its stale predecessor. Kept next to |hosts_| so that lookups and duplicate
    // detection stay O(1) when thousands of hosts reconnect at once.
    std::unordered_map<HostId, Host*> hosts_by_id_;

    // The hosts that went away and are still marked online in the database. A storm of dropped
    // connections is written as one transaction instead of one per host.
    std::unordered_set<HostId> offline_hosts_;

    // When the queue of unacknowledged removals is swept next. Starts at the epoch, so the first
    // tick after the router comes up does it.
    TimePoint next_removal_sweep_;

    // The profiles of the router, opened on the first host that connects, and the run that sends
    // them. Both are used from the worker thread only.
    ProfileStorage profile_storage_;
    ProfileApply profile_apply_;

    friend class HostWorkerTestPeer;
    Q_DISABLE_COPY_MOVE(HostWorker)
};

#endif // ROUTER_WORKERS_HOST_WORKER_H
