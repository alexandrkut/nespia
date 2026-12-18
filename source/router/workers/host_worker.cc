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

#include "router/workers/host_worker.h"

#include <algorithm>

#include <QTimer>

#include "base/logging.h"
#include "base/crypto/mlkem_key_pair.h"
#include "base/crypto/secure_byte_array.h"
#include "base/crypto/x25519_key_pair.h"
#include "base/net/net_utils.h"
#include "base/net/tcp_channel.h"
#include "base/net/tcp_server.h"
#include "proto/key_exchange.h"
#include "proto/router.h"
#include "proto/router_constants.h"
#include "router/host.h"
#include "router/profile_reconcile.h"
#include "router/settings.h"
#include "router/shared_hosts.h"
#include "router/storage/host_store.h"
#include "router/storage/workspace_store.h"
#include "router/workers/client_worker.h"

namespace {

// A queued removal expires in months, so sweeping once a day is often enough and keeps the work
// away from the connection storms the worker also serves.
const Hours kRemovalSweepInterval{ 24 };

// A host asks for its id as soon as it is authenticated, so a connection that has not asked
// serves nobody. Anonymous access means anybody can open one and keep it for as long as it likes.
constexpr Seconds kIdentifyTimeout{ 30 };

} // namespace

//--------------------------------------------------------------------------------------------------
HostWorker::HostWorker()
    : Worker(Thread::AsioDispatcher, Seconds(1)),
      profile_apply_(profile_storage_,
                     [this](const std::string& host_id, const ProfileApply::Command& command,
                            const std::function<void(const std::string&, const std::string&)>&
                                answer)
      {
          // The transport takes one configuration command at a time, so the run sends the next
          // profile only when this answer has come back.
          setHostConfig(stringToHostId(QString::fromStdString(host_id)), command.command_name,
                        command.params, this,
                        [answer](std::string_view error_code, const std::string& result)
          {
              answer(std::string(error_code), result);
          });
      },
      [this](const std::string& host_id)
      {
          // The sources of the credentials union of the host, in the order their users are
          // assembled: what applies to the host right now, read from the tree of the router
          // database the same way the reconcile reads it. The run happens in this worker
          // thread, so the per-thread database connection is the one the worker already uses.
          ProfileReconcile reconcile(Database::instance(), profile_storage_);
          return reconcile.credentialsProfilesOf(stringToHostId(QString::fromStdString(host_id)));
      })
{
    LOG(INFO) << "Ctor";
}

//--------------------------------------------------------------------------------------------------
HostWorker::~HostWorker()
{
    LOG(INFO) << "Dtor";
}

//--------------------------------------------------------------------------------------------------
void HostWorker::requestTempHostList(bool portable, qint64 offset, qint64 count, QObject* context,
                                     TempHostListCallback callback)
{
    request(context, [this, portable, offset, count]()
    {
        return doTempHostList(portable, offset, count);
    }, std::move(callback));
}

//--------------------------------------------------------------------------------------------------
void HostWorker::disconnectHost(HostId host_id, QObject* context, ResultCallback callback)
{
    request(context, [this, host_id]() { return doDisconnectHost(host_id); }, std::move(callback));
}

//--------------------------------------------------------------------------------------------------
void HostWorker::removeHost(HostId host_id, QObject* context, RemoveHostCallback callback)
{
    request(context, [this, host_id]() { return doRemoveHost(host_id); }, std::move(callback));
}

//--------------------------------------------------------------------------------------------------
void HostWorker::updateHost(HostId host_id, QObject* context, ResultCallback callback)
{
    request(context, [this, host_id]() { return doUpdateHost(host_id); }, std::move(callback));
}

//--------------------------------------------------------------------------------------------------
void HostWorker::setHostConfig(HostId host_id, const std::string& command_name, const std::string& params,
                               QObject* context, HostConfigCallback callback)
{
    post([this, host_id, command_name, params, context, callback = std::move(callback)]()
    {
        Host* host = hostByHostId(host_id);
        if (!host)
        {
            QMetaObject::invokeMethod(context, [callback]()
            {
                callback(proto::router::kErrorHostOffline, "");
            }, Qt::QueuedConnection);
            return;
        }

        // A second command for the same host while one is still waiting would overwrite the first
        // callback and lose its reply. Reject the newcomer instead; the caller gets a defined
        // answer and the first command keeps its slot.
        if (pending_config_callbacks_.find(host_id) != pending_config_callbacks_.end())
        {
            LOG(WARNING) << "A configuration command is already pending for host" << host_id;
            QMetaObject::invokeMethod(context, [callback = std::move(callback)]()
            {
                callback(proto::router::kErrorConflict, "");
            }, Qt::QueuedConnection);
            return;
        }

        // Store the pending callback keyed by host id. Commands are serialized per host, so a
        // single pending slot is enough.
        PendingConfigCommand slot;
        slot.context = QPointer<QObject>(context);
        slot.callback = std::move(callback);
        slot.generation = ++config_command_serial_;

        // Arm a timeout in case the host never answers. The timer belongs to this command: it
        // is stopped when the slot leaves (answered or failed on a lost connection), and the
        // generation tells a stale timeout apart from the command it was armed for - a timer
        // outliving its command must not answer the next one with "timeout".
        slot.timer = new QTimer(this);
        slot.timer->setSingleShot(true);
        slot.timer->setInterval(config_command_timeout_ms_);

        const quint64 generation = slot.generation;
        connect(slot.timer, &QTimer::timeout, this, [this, host_id, generation]()
        {
            const auto it = pending_config_callbacks_.find(host_id);
            if (it == pending_config_callbacks_.end() || it->second.generation != generation)
                return;

            PendingConfigCommand expired = std::move(it->second);
            pending_config_callbacks_.erase(it);

            if (expired.timer)
            {
                expired.timer->stop();
                expired.timer->deleteLater();
            }

            if (expired.context)
            {
                QMetaObject::invokeMethod(expired.context,
                    [callback = std::move(expired.callback)]() { callback("timeout", ""); },
                    Qt::QueuedConnection);
            }
        });

        slot.timer->start();
        pending_config_callbacks_[host_id] = std::move(slot);

        host->sendConfigCommand(command_name, params);
    });
}

//--------------------------------------------------------------------------------------------------
void HostWorker::applyProfiles(HostId host_id, bool allow_freeze)
{
    post([this, host_id, allow_freeze]() { applyProfilesNow(host_id, allow_freeze); });
}

//--------------------------------------------------------------------------------------------------
void HostWorker::applyProfilesNow(HostId host_id, bool allow_freeze)
{
    if (host_id == kInvalidHostId)
        return;

    if (!profile_storage_.isValid() && !profile_storage_.open())
    {
        LOG(ERROR) << "Unable to open the profile storage; the profiles of host" << host_id
                   << "stay queued";
        return;
    }

    // What the host owes is worked out again from the assignments and the tree as they stand
    // now, before anything is sent: a host that has just appeared, or whose memberships moved
    // while it was away, gets its rows from here (the reconcile is idempotent, so the explicit
    // reconciles of the profile commands are not disturbed by running it again). An offline
    // host keeps the rows this queues pending and catches up on its next connection.
    {
        ProfileReconcile reconcile(Database::instance(), profile_storage_);
        reconcile.reconcileHost(host_id, allow_freeze);
    }

    // A host that is not connected gets nothing sent: its rows stay pending and the run happens
    // when it comes back, which is what makes an offline host catch up on the change it missed.
    if (!hostByHostId(host_id))
        return;

    profile_apply_.run(hostIdToString(host_id).toStdString());
}

//--------------------------------------------------------------------------------------------------
void HostWorker::approveHost(HostId host_id, QObject* context, ErrorCodeCallback callback)
{
    request(context, [this, host_id]() { return doApproveHost(host_id); }, std::move(callback));
}

//--------------------------------------------------------------------------------------------------
void HostWorker::sendConnectionOffer(HostId host_id, const proto::router::ConnectionOffer& offer)
{
    post([this, host_id, offer]()
    {
        Host* host = hostByHostId(host_id);
        if (!host)
        {
            LOG(ERROR) << "Host with id" << host_id << "is no longer connected. Offer dropped";
            return;
        }

        host->sendConnectionOffer(offer);
    });
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onUpdateHost(HostId host_id, const QByteArray& params)
{
    Host* host = hostByHostId(host_id);
    if (!host || host->isRemoveCommandSent())
    {
        LOG(WARNING) << "Host with id" << host_id << "is no longer connected. Update command dropped";
        return;
    }

    host->sendUpdateCommand(params.toStdString());
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onPrepare()
{
    const Settings& settings = Settings::instance();

    SecureByteArray mlkem_seed(settings.hostMlkemSeed().value_or(SecureByteArray()));
    if (!MlkemKeyPair::fromSeed(mlkem_seed).isValid())
    {
        LOG(ERROR) << "The host ML-KEM seed is missing or invalid in the configuration file";
        return;
    }

    const std::optional<SecureByteArray> private_key = settings.hostPrivateKey();
    if (!private_key.has_value())
    {
        LOG(INFO) << "No host X25519 key, hosts without the ML-KEM key are not accepted";
    }
    else if (!X25519KeyPair::fromPrivateKey(*private_key).isValid())
    {
        LOG(ERROR) << "The host X25519 key is invalid in the configuration file";
        return;
    }

    QString listen_interface = settings.hostListenInterface();
    if (!NetUtils::isValidListenInterface(listen_interface))
    {
        LOG(ERROR) << "Invalid listen interface address";
        return;
    }

    quint16 port = settings.hostPort();
    if (!port)
    {
        LOG(ERROR) << "Invalid port specified in configuration file";
        return;
    }

    QStringList host_white_list = settings.hostWhiteList();
    if (host_white_list.isEmpty())
        LOG(INFO) << "Connections from all hosts will be allowed";
    else
        LOG(INFO) << "Allowed hosts:" << host_white_list;

    // Hosts are the largest population and reconnect in storms after a network blip (e.g. hundreds
    // of hosts behind one corporate NAT coming back at once), so they get the most generous caps.
    static constexpr int kMaxPendingConnections = 100;
    static constexpr int kMaxConnectionsPerMinute = 300;

    server_ = new TcpServer();
    connect(server_, &TcpServer::sig_newConnection, this, &HostWorker::onNewHostConnection);

    server_->setPrivateKey(private_key.value_or(SecureByteArray()));
    server_->setMlkemSeed(mlkem_seed);
    server_->setAnonymousAccess(
        ServerAuthenticator::AnonymousAccess::ENABLE, proto::router::SESSION_TYPE_HOST);
    server_->setMinimumHandshakeVersion(proto::key_exchange::HANDSHAKE_VERSION_0);
    server_->setMaxPendingConnections(kMaxPendingConnections);
    server_->setMaxConnectionsPerMinute(kMaxConnectionsPerMinute);
    server_->setWhiteList(host_white_list);
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onStart()
{
    if (!server_)
        return;

    const Settings& settings = Settings::instance();
    if (!server_->start(settings.hostPort(), settings.hostListenInterface()))
    {
        LOG(ERROR) << "Unable to start host listener";
        server_.reset();
        return;
    }

    Database& database = Database::instance();
    if (!database.isValid())
        LOG(ERROR) << "Failed to connect to database";
    else if (!HostStore(database).setAllOffline())
        LOG(ERROR) << "Failed to mark all hosts offline";
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onStop()
{
    const bool listening = server_ != nullptr;
    server_.reset();

    // Every configuration command waiting on a connection of this worker loses it: the callers
    // are failed now rather than left to a timeout that a stopped worker will never fire.
    while (!pending_config_callbacks_.empty())
    {
        failPendingConfigCommand(pending_config_callbacks_.begin()->first,
                                 proto::router::kErrorLostConnection);
    }

    for (auto* host : std::as_const(hosts_))
    {
        host->disconnect();
        delete host;
    }

    hosts_.clear();
    hosts_by_id_.clear();
    offline_hosts_.clear();
    SharedHosts::instance().clear();

    if (!listening)
        return;

    Database& database = Database::instance();
    if (!database.isValid())
        LOG(ERROR) << "Failed to connect to database";
    else if (!HostStore(database).setAllOffline())
        LOG(ERROR) << "Failed to mark all hosts offline";
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onTimer(TimePoint now)
{
    std::vector<Host*> silent;

    for (Host* host : std::as_const(hosts_))
    {
        if (now - host->startTime() < kIdentifyTimeout)
            continue;

        if (host->hostId() == kInvalidHostId)
            silent.emplace_back(host);
    }

    for (Host* host : std::as_const(silent))
    {
        LOG(WARNING) << "Connection without a host id dropped (id" << host->sessionId() << ")";
        removeHostSession(host);
    }

    flushOfflineHosts();

    if (now < next_removal_sweep_)
        return;
    next_removal_sweep_ = now + kRemovalSweepInterval;

    Database& database = Database::instance();
    if (database.isValid())
        HostStore(database).pruneExpiredRemovals();
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onNewHostConnection()
{
    CHECK(server_);
    while (server_->hasReadyConnections())
    {
        TcpChannel* channel = server_->nextReadyConnection();
        LOG(INFO) << "New host:" << channel->peerAddress();

        Host* host = new Host(Database::instance(), channel, this);
        hosts_.emplace_back(host);
        connect(host, &Host::sig_hostIdAssigned, this, &HostWorker::onHostIdAssigned);
        connect(host, &Host::sig_finished, this, &HostWorker::onHostFinished);
        connect(host, &Host::sig_notifyChanged, this, &HostWorker::sig_notify);
        connect(host, &Host::sig_hostConfigResult, this,
                [this, host](const std::string& command_name, const std::string& error_code,
                         const std::string& result)
        {
            onHostConfigResult(host, command_name, error_code, result);
        });
        host->start();
    }
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onHostFinished()
{
    Host* host = dynamic_cast<Host*>(sender());
    CHECK(host);
    removeHostSession(host);
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onHostIdAssigned(HostId host_id)
{
    Host* host = dynamic_cast<Host*>(sender());
    CHECK(host);

    // The holder in the index got the id earlier, so it is the stale one. It is replaced first,
    // and its removal below skips the entry of the newcomer and publishes the newcomer.
    Host* stale_host = hostByHostId(host_id);
    hosts_by_id_[host_id] = host;

    if (stale_host && stale_host != host)
    {
        LOG(INFO) << "Duplicate host ID" << host_id << "detected. Disconnecting stale predecessor (id"
                  << stale_host->sessionId() << ")";

        removeHostSession(stale_host);
    }

    publishHostState(host_id);

    // Whatever this host owes from the changes it was offline for is sent now, before anything
    // else gets to it.
    applyProfiles(host_id);
}

//--------------------------------------------------------------------------------------------------
void HostWorker::removeHostSession(Host* host)
{
    const HostId host_id = host->hostId();

    quint32 flags = ClientWorker::NOTIFY_HOSTS;
    if (isTempHostId(host_id))
        flags |= ClientWorker::NOTIFY_TEMP_HOSTS;

    host->stop();
    host->deleteLater();
    std::erase(hosts_, host);

    if (host_id != kInvalidHostId)
    {
        // The id may already be held by the newcomer that displaced this host. Only the own
        // entries go away, and the publication below then keeps the newcomer announced.
        if (hostByHostId(host_id) == host)
            hosts_by_id_.erase(host_id);

        // The configuration command waiting on this connection will never be answered: its
        // caller gets the failure now instead of sitting until the timeout, and the slot is
        // free for the host's next connection - a reconnect must be able to configure again.
        failPendingConfigCommand(host_id, proto::router::kErrorLostConnection);

        publishHostState(host_id);
    }

    emit sig_notify(flags);
}

//--------------------------------------------------------------------------------------------------
Host* HostWorker::hostByHostId(HostId host_id)
{
    const auto it = hosts_by_id_.find(host_id);
    return it != hosts_by_id_.end() ? it->second : nullptr;
}

//--------------------------------------------------------------------------------------------------
void HostWorker::publishHostState(HostId host_id)
{
    Host* host = hostByHostId(host_id);

    // A host that was told to remove itself is not announced, whatever it does with the command.
    // An announced host is one a client may be offered a connection to, and its record is already
    // on its way out of the database.
    if (host && host->isRemoveCommandSent())
        host = nullptr;

    if (host)
    {
        SharedHosts::instance().add(host_id, host->version(), host->address(), host->computerName(),
                                    host->isPortable());
        offline_hosts_.erase(host_id);
    }
    else
    {
        SharedHosts::instance().remove(host_id);

        if (!isTempHostId(host_id))
            offline_hosts_.insert(host_id);
    }
}

//--------------------------------------------------------------------------------------------------
void HostWorker::flushOfflineHosts()
{
    if (offline_hosts_.empty())
        return;

    Database& database = Database::instance();
    if (!database.isValid())
    {
        LOG(ERROR) << "Failed to connect to database";
        return;
    }

    if (!HostStore(database).setOffline(offline_hosts_))
    {
        LOG(ERROR) << "Failed to mark" << offline_hosts_.size() << "hosts offline";
        return;
    }

    LOG(INFO) << "Marked" << offline_hosts_.size() << "hosts offline";
    offline_hosts_.clear();

    emit sig_notify(ClientWorker::NOTIFY_HOSTS);
}

//--------------------------------------------------------------------------------------------------
proto::router::TempHostList HostWorker::doTempHostList(bool portable, qint64 offset, qint64 count) const
{
    proto::router::TempHostList temp_host_list;

    if (offset < 0 || count < 1 || count > proto::router::kMaxTempHostPageSize)
    {
        LOG(ERROR) << "Invalid temporary host list page: offset" << offset << "count" << count;
        temp_host_list.set_error_code(proto::router::kErrorInvalidRequest);
        return temp_host_list;
    }

    std::vector<Host*> temp_hosts;
    for (Host* host : std::as_const(hosts_))
    {
        if (isTempHostId(host->hostId()) && host->isPortable() == portable && !host->isRemoveCommandSent())
            temp_hosts.emplace_back(host);
    }

    // The connections are kept in the order they arrived. The page has to name the same records
    // every time it is asked for, so the order is fixed here.
    std::sort(temp_hosts.begin(), temp_hosts.end(),
              [](const Host* a, const Host* b) { return a->hostId() < b->hostId(); });

    temp_host_list.set_error_code(proto::router::kErrorOk);
    temp_host_list.set_total_count(static_cast<qint64>(temp_hosts.size()));

    const qint64 wall_now = secondsSinceEpoch();
    const TimePoint monotonic_now = Clock::now();

    const size_t begin = std::min(static_cast<size_t>(offset), temp_hosts.size());
    const size_t end = std::min(begin + static_cast<size_t>(count), temp_hosts.size());

    for (size_t i = begin; i < end; ++i)
    {
        Host* host = temp_hosts[i];

        proto::router::TempHost* temp_host = temp_host_list.add_host();
        temp_host->set_temp_id(host->hostId());
        temp_host->set_computer_name(host->computerName());
        temp_host->set_version(host->version().toString().toStdString());
        temp_host->set_os_name(host->osName());
        temp_host->set_address(host->address());
        temp_host->set_portable(host->isPortable());
        temp_host->set_connect_time(
            wall_now - DurationCast<Seconds>(monotonic_now - host->startTime()).count());
    }

    return temp_host_list;
}

//--------------------------------------------------------------------------------------------------
bool HostWorker::doDisconnectHost(HostId host_id)
{
    if (host_id == kAllHostsId)
    {
        while (!hosts_.empty())
            removeHostSession(hosts_.front());
    }
    else
    {
        Host* host = hostByHostId(host_id);
        if (!host)
            return false;

        removeHostSession(host);
    }

    flushOfflineHosts();
    return true;
}

//--------------------------------------------------------------------------------------------------
HostWorker::RemoveHostResult HostWorker::doRemoveHost(HostId host_id)
{
    RemoveHostResult result;
    result.error_code = proto::router::kErrorInternalError;

    // A temporary host has no record in the database, so it is only told to remove itself.
    if (isTempHostId(host_id))
    {
        Host* host = hostByHostId(host_id);
        if (!host || host->isRemoveCommandSent())
        {
            LOG(ERROR) << "No live temporary session for host_id:" << host_id;
            result.error_code = proto::router::kErrorInvalidEntryId;
            return result;
        }

        // The remove command uninstalls the application, and on the computer of a portable host it
        // is the installed host that would go.
        if (host->isPortable())
        {
            LOG(ERROR) << "Attempt to remove a portable host:" << host_id;
            result.error_code = proto::router::kErrorAccessDenied;
            return result;
        }

        host->sendRemoveCommand();
        publishHostState(host_id);

        result.error_code = proto::router::kErrorOk;
        result.scheduled = true;
        result.online = true;

        emit sig_notify(ClientWorker::NOTIFY_TEMP_HOSTS);
        return result;
    }

    Database& database = Database::instance();
    if (!database.isValid())
    {
        LOG(ERROR) << "Failed to connect to database";
        return result;
    }

    if (!HostStore(database).scheduleRemoval(host_id))
    {
        LOG(ERROR) << "Failed to schedule host removal for host_id:" << host_id;
        return result;
    }

    // The hosts row is now in hosts_remove; if the host is online send it the remove command and
    // let Host finalize the hosts_remove row on disconnect.
    Host* host = hostByHostId(host_id);
    result.error_code = proto::router::kErrorOk;
    result.scheduled = true;
    result.online = host != nullptr;

    if (host)
    {
        host->sendRemoveCommand();

        // The connection lives on until the host carries the command out, and an announced host
        // is one a client may be offered a connection to.
        publishHostState(host_id);
    }

    emit sig_notify(ClientWorker::NOTIFY_HOSTS);
    return result;
}

//--------------------------------------------------------------------------------------------------
bool HostWorker::doUpdateHost(HostId host_id)
{
    Host* host = hostByHostId(host_id);
    if (!host)
        return false;

    host->sendUpdateCommand(std::string());
    return true;
}

//--------------------------------------------------------------------------------------------------
void HostWorker::onHostConfigResult(Host* host, const std::string& /*command_name*/, const std::string& error_code,
                                    const std::string& result)
{
    if (!host)
        return;

    const auto it = pending_config_callbacks_.find(host->hostId());
    if (it == pending_config_callbacks_.end())
        return;

    // The slot is taken before the answer goes out: its timer belongs to the command that has
    // now been answered and must not fire over the next one.
    PendingConfigCommand answered = std::move(it->second);
    pending_config_callbacks_.erase(it);

    if (answered.timer)
    {
        answered.timer->stop();
        answered.timer->deleteLater();
    }

    if (answered.context)
    {
        QMetaObject::invokeMethod(answered.context,
            [callback = std::move(answered.callback), error_code, result]()
            {
                callback(error_code, result);
            }, Qt::QueuedConnection);
    }
}

//--------------------------------------------------------------------------------------------------
void HostWorker::failPendingConfigCommand(HostId host_id, std::string_view error_code)
{
    const auto it = pending_config_callbacks_.find(host_id);
    if (it == pending_config_callbacks_.end())
        return;

    // The connection the command was waiting on is gone: answer its caller now instead of
    // letting the slot sit until the timeout, and leave the slot free so a host that comes
    // back right away can be configured again.
    PendingConfigCommand failed = std::move(it->second);
    pending_config_callbacks_.erase(it);

    if (failed.timer)
    {
        failed.timer->stop();
        failed.timer->deleteLater();
    }

    if (failed.context)
    {
        const std::string error(error_code);
        QMetaObject::invokeMethod(failed.context,
            [callback = std::move(failed.callback), error]() { callback(error, ""); },
            Qt::QueuedConnection);
    }
}

//--------------------------------------------------------------------------------------------------
std::string_view HostWorker::doApproveHost(HostId host_id)
{
    if (!isTempHostId(host_id))
    {
        LOG(ERROR) << "Attempt to approve a permanent host id:" << host_id;
        return proto::router::kErrorInvalidEntryId;
    }

    Host* host = hostByHostId(host_id);
    if (!host || host->isRemoveCommandSent())
        return proto::router::kErrorInvalidEntryId;

    if (host->isPortable())
    {
        LOG(ERROR) << "Attempt to approve a portable host:" << host_id;
        return proto::router::kErrorAccessDenied;
    }

    Database& database = Database::instance();
    if (!database.isValid())
    {
        LOG(ERROR) << "Failed to connect to database";
        return proto::router::kErrorInternalError;
    }

    HostId new_host_id = kInvalidHostId;
    if (!HostStore(database).add(host->keyHash(), host->hardwareId(), &new_host_id))
    {
        LOG(ERROR) << "Failed to persist approved host_id:" << host_id;
        return proto::router::kErrorInternalError;
    }

    // The landing space collects every newly approved host: the membership at its root is placed
    // now, and the reconcile triggered below queues the default profiles of the space for the
    // host - an offline one keeps the rows pending and takes them at its next connection, the
    // way every other change of a place does. Without the option the approval stays exactly as
    // it was: the host is permanent and belongs to no space until an administrator places it.
    const qint64 landing_id = WorkspaceStore(database).landingId();
    if (landing_id > 0 && new_host_id != kInvalidHostId)
    {
        const std::string_view membership_error =
            HostStore(database).addMembership(new_host_id, landing_id);

        if (membership_error != proto::router::kErrorOk)
        {
            // The key is persistent by now and dropping the connection must not be withheld
            // over a membership the administrator can place by hand, so the failure is logged
            // and the approval goes through.
            LOG(WARNING) << "Unable to place the approved host" << new_host_id
                         << "into the landing space" << landing_id << ":" << membership_error;
        }
        else
        {
            applyProfiles(new_host_id);
        }
    }

    // The key is now persistent. Drop the temporary connection so the host reconnects and receives
    // its permanent id via EXISTING_ID. Persist first, then drop: dropping before the row exists
    // would make the reconnect ask for a new temporary id.
    removeHostSession(host);

    emit sig_notify(ClientWorker::NOTIFY_HOSTS | ClientWorker::NOTIFY_TEMP_HOSTS);
    return proto::router::kErrorOk;
}
