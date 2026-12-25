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

#include "router/client_admin.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <optional>

#include "base/core_application.h"
#include "base/logging.h"
#include "base/peer/host_id.h"
#include "base/serialization.h"
#include "proto/router_admin.h"
#include "proto/router_constants.h"
#include "proto/router_host.h"
#include "router/client_operator.h"
#include "router/handlers/host_request_handler.h"
#include "router/handlers/request_result.h"
#include "router/handlers/user_request_handler.h"
#include "router/handlers/workspace_request_handler.h"
#include "router/profile_commands.h"
#include "router/profile_reconcile.h"
#include "router/settings.h"
#include "router/storage/access_log.h"
#include "router/storage/group_store.h"
#include "router/storage/host_store.h"
#include "router/workers/client_worker.h"
#include "router/workers/host_worker.h"
#include "router/workers/relay_worker.h"
#include "router/workers/update_worker.h"

//--------------------------------------------------------------------------------------------------
ClientAdmin::ClientAdmin(Database& database, AccessLog& access_log, TcpChannel* channel, QObject* parent,
                         bool two_factor_required)
    : ClientManager(database, access_log, channel, parent, two_factor_required)
{
    CLOG(INFO) << "Ctor";
}

//--------------------------------------------------------------------------------------------------
ClientAdmin::~ClientAdmin()
{
    CLOG(INFO) << "Dtor";
}

//--------------------------------------------------------------------------------------------------
// static
std::string ClientAdmin::paramsWithInitiator(const std::string& params, const std::string& user_name)
{
    QJsonObject params_obj;
    const QJsonDocument params_doc =
        QJsonDocument::fromJson(QByteArray::fromStdString(params));
    if (params_doc.isObject())
        params_obj = params_doc.object();
    params_obj["initiator"] = QString::fromStdString(user_name);
    return QString::fromUtf8(QJsonDocument(params_obj).toJson(QJsonDocument::Compact)).toStdString();
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::onSessionMessage(quint8 channel_id, const QByteArray& buffer)
{
    if (channel_id != proto::router::CHANNEL_ID_ADMIN)
    {
        ClientManager::onSessionMessage(channel_id, buffer);
        return;
    }

    if (!isTwoFactorCompleted())
    {
        CLOG(ERROR) << "Admin message before 2FA completion";
        return;
    }

    proto::router::AdminToRouter message;
    if (!parse(buffer, &message))
    {
        CLOG(ERROR) << "Could not read message from manager";
        return;
    }

    if (message.has_relay_list_request())
        doRelayListRequest(message.relay_list_request());
    else if (message.has_host_request())
        doHostRequest(message.host_request());
    else if (message.has_relay_request())
        doRelayRequest(message.relay_request());
    else if (message.has_client_list_request())
        emit sig_clientListRequest(message.client_list_request());
    else if (message.has_client_request())
        emit sig_clientRequest(message.client_request());
    else if (message.has_user_list_request())
        doUserListRequest(message.user_list_request());
    else if (message.has_user_request())
        doUserRequest(message.user_request());
    else if (message.has_user_token_list_request())
        doUserTokenListRequest(message.user_token_list_request());
    else if (message.has_user_token_request())
        doUserTokenRequest(message.user_token_request());
    else if (message.has_peer_request())
        doPeerRequest(message.peer_request());
    else if (message.has_workspace_request())
        doWorkspaceRequest(message.workspace_request());
    else if (message.has_host_telemetry_request())
        doHostTelemetryRequest(message.host_telemetry_request());
    else if (message.has_access_log_list_request())
        doAccessLogListRequest(message.access_log_list_request());
    else if (message.has_update_state_request())
        doUpdateStateRequest(message.update_state_request());
    else if (message.has_update_progress_request())
        doUpdateProgressRequest(message.update_progress_request());
    else if (message.has_update_request())
        doUpdateRequest(message.update_request());
    else if (message.has_profile_request())
        doProfileRequest(message.profile_request());
    else
        CLOG(ERROR) << "Unhandled message from manager";
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doRelayListRequest(const proto::router::RelayListRequest& request)
{
    RelayWorker* relay_worker = CoreApplication::findWorker<RelayWorker>();
    CHECK(relay_worker);

    const auto request_id = request.request_id();

    relay_worker->requestRelayList(this, [this, request_id](proto::router::RelayList&& relay_list)
    {
        relay_list.set_request_id(request_id);
        relay_list.set_error_code(proto::router::kErrorOk);

        proto::router::RouterToAdmin message;
        message.mutable_relay_list()->Swap(&relay_list);

        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    });
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUserListRequest(const proto::router::UserListRequest& request)
{
    proto::router::RouterToAdmin message;
    proto::router::UserList* list = message.mutable_user_list();
    list->set_request_id(request.request_id());

    handleUserList(database(), request, list);

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUserTokenListRequest(const proto::router::UserTokenListRequest& request)
{
    proto::router::RouterToAdmin message;
    proto::router::UserTokenList* list = message.mutable_user_token_list();
    list->set_request_id(request.request_id());

    handleUserTokenList(database(), requestCaller(), request, list);

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUserTokenRequest(const proto::router::UserTokenRequest& request)
{
    const RequestResult handled = handleUserTokenRequest(database(), requestCaller(), request);

    proto::router::RouterToAdmin message;
    proto::router::UserTokenResult* result = message.mutable_user_token_result();
    result->set_request_id(request.request_id());
    result->set_command_name(request.command_name());
    result->set_error_code(handled.error_code);

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));

    applyRequestResult(handled);
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUserRequest(const proto::router::UserRequest& request)
{
    const RequestResult handled = handleUserRequest(database(), requestCaller(), request);

    proto::router::RouterToAdmin message;
    proto::router::UserResult* result = message.mutable_user_result();
    result->set_request_id(request.request_id());
    result->set_command_name(request.command_name());
    result->set_error_code(handled.error_code);

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));

    applyRequestResult(handled);
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doHostRequest(const proto::router::HostRequest& request)
{
    HostWorker* host_worker = CoreApplication::findWorker<HostWorker>();
    CHECK(host_worker);

    const auto request_id = request.request_id();
    const std::string command_name = request.command_name();
    const HostId host_id = request.host().host_id();

    auto send_result = [this, request_id, command_name](std::string_view error_code,
                                                        const std::string& result = "")
    {
        proto::router::RouterToAdmin message;
        proto::router::HostResult* host_result = message.mutable_host_result();
        host_result->set_request_id(request_id);
        host_result->set_command_name(command_name);
        host_result->set_error_code(error_code);
        if (!result.empty())
            host_result->set_result(result);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    };

    if (command_name == proto::router::kCommandHostDisconnect)
    {
        host_worker->disconnectHost(host_id, this, [this, host_id, send_result](bool result)
        {
            if (host_id == kAllHostsId)
            {
                CLOG(INFO) << "All host sessions disconnected by" << userName();
                send_result(proto::router::kErrorOk);
            }
            else if (!result)
            {
                CLOG(ERROR) << "No live session for host_id:" << host_id;
                send_result(proto::router::kErrorInvalidEntryId);
            }
            else
            {
                CLOG(INFO) << "Host" << host_id << "disconnected by" << userName();
                send_result(proto::router::kErrorOk);
            }
        });
    }
    else if (command_name == proto::router::kCommandHostRemove)
    {
        host_worker->removeHost(host_id, this,
            [this, host_id, send_result](HostWorker::RemoveHostResult&& result)
        {
            if (result.scheduled)
            {
                CLOG(INFO) << "Host" << host_id << "removal scheduled by" << userName()
                           << "(online:" << result.online << ")";
            }

            send_result(result.error_code);
        });
    }
    else if (command_name == proto::router::kCommandHostUpdate)
    {
        host_worker->updateHost(host_id, this, [this, host_id, send_result](bool result)
        {
            if (!result)
            {
                CLOG(ERROR) << "No live session for host_id:" << host_id;
                send_result(proto::router::kErrorInvalidEntryId);
            }
            else
            {
                CLOG(INFO) << "Host" << host_id << "update check requested by" << userName();
                send_result(proto::router::kErrorOk);
            }
        });
    }
    else if (command_name == proto::router::kCommandHostApprove)
    {
        host_worker->approveHost(host_id, this, [this, host_id, send_result](std::string_view error_code)
        {
            if (error_code == proto::router::kErrorInvalidEntryId)
                CLOG(ERROR) << "No live temporary session for host_id:" << host_id;
            else if (error_code == proto::router::kErrorOk)
                CLOG(INFO) << "Temporary host" << host_id << "approved by" << userName();

            send_result(error_code);
        });
    }
    else if (command_name == proto::router::kCommandHostSetUpdateConfig ||
             command_name == proto::router::kCommandHostAddUser ||
             command_name == proto::router::kCommandHostModifyUser ||
             command_name == proto::router::kCommandHostRemoveUser ||
             command_name == proto::router::kCommandHostGetUsers ||
             command_name == proto::router::kCommandHostSetAccessConfig ||
             command_name == proto::router::kCommandHostSetOnetimeConfig ||
             command_name == proto::router::kCommandHostReplaceUsers ||
             command_name == proto::router::kCommandHostSetMisc ||
             command_name == proto::router::kCommandHostApplyFullConfig)
    {
        // The router is the authority on who ordered the change: it stamps the params with
        // the name of the authenticated admin session. A client-supplied "initiator" is
        // replaced, never trusted.
        const std::string params = paramsWithInitiator(request.params(), userName());

        host_worker->setHostConfig(host_id, command_name, params, this,
            [this, host_id, command_name, send_result](
                std::string_view error_code, const std::string& result)
            {
                // Reads (get_*) are routine, especially under bulk runs: keep them at TRACE
                // so they don't flood the log. Mutations stay loud.
                const bool is_read = command_name.rfind("get_", 0) == 0;
                if (error_code == proto::router::kErrorOk)
                {
                    if (is_read)
                    {
                        CLOG(TRACE) << "Host" << host_id << "config command '"
                                    << QString::fromStdString(command_name)
                                    << "' by" << userName() << ": ok";
                    }
                    else
                    {
                        CLOG(INFO) << "Host" << host_id << "config command '"
                                   << QString::fromStdString(command_name)
                                   << "' by" << userName() << ": ok";
                    }
                }
                else
                {
                    if (is_read)
                    {
                        CLOG(TRACE) << "Host" << host_id << "config command '"
                                    << QString::fromStdString(command_name)
                                    << "' by" << userName() << " failed:" << error_code;
                    }
                    else
                    {
                        CLOG(WARNING) << "Host" << host_id << "config command '"
                                      << QString::fromStdString(command_name)
                                      << "' by" << userName() << " failed:" << error_code;
                    }
                }
                send_result(error_code, result);
            });
    }
    else if (command_name == proto::router::kCommandHostChannel)
    {
        const RequestResult handled = handleHostChannelRequest(database(), request);
        if (handled.error_code == proto::router::kErrorOk)
        {
            CLOG(INFO) << "Update channel of host" << host_id << "set to"
                       << request.host().update_channel() << "by" << userName();
        }

        send_result(handled.error_code);
        applyRequestResult(handled);
    }
    else
    {
        CLOG(ERROR) << "Unknown host request command:" << command_name;
        send_result(proto::router::kErrorInvalidRequest);
    }
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doHostTelemetryRequest(const proto::router::HostTelemetryRequest& request)
{
    proto::router::RouterToAdmin message;
    proto::router::HostTelemetryResult* result = message.mutable_host_telemetry_result();
    result->set_request_id(request.request_id());
    result->set_host_id(request.host_id());

    std::string telemetry;
    result->set_error_code(HostStore(database()).telemetry(request.host_id(), &telemetry));
    result->set_json(std::move(telemetry));

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doRelayRequest(const proto::router::RelayRequest& request)
{
    const auto request_id = request.request_id();
    const std::string command_name = request.command_name();

    if (command_name != proto::router::kCommandRelayDisconnect)
    {
        CLOG(ERROR) << "Unknown relay request command:" << command_name;

        proto::router::RouterToAdmin message;
        proto::router::RelayResult* relay_result = message.mutable_relay_result();
        relay_result->set_request_id(request_id);
        relay_result->set_command_name(command_name);
        relay_result->set_error_code(proto::router::kErrorInvalidRequest);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
        return;
    }

    RelayWorker* relay_worker = CoreApplication::findWorker<RelayWorker>();
    CHECK(relay_worker);

    const qint64 entry_id = request.entry_id();

    relay_worker->stopRelay(entry_id, this, [this, request_id, command_name, entry_id](bool result)
    {
        proto::router::RouterToAdmin message;
        proto::router::RelayResult* relay_result = message.mutable_relay_result();
        relay_result->set_request_id(request_id);
        relay_result->set_command_name(command_name);

        if (entry_id == -1)
        {
            if (result)
            {
                CLOG(INFO) << "All relay sessions disconnected by" << userName();
                relay_result->set_error_code(proto::router::kErrorOk);
            }
            else
            {
                relay_result->set_error_code(proto::router::kErrorInternalError);
            }
        }
        else if (!result)
        {
            CLOG(ERROR) << "Session not found:" << entry_id;
            relay_result->set_error_code(proto::router::kErrorInvalidEntryId);
        }
        else
        {
            CLOG(INFO) << "Relay session '" << entry_id << "' disconnected by" << userName();
            relay_result->set_error_code(proto::router::kErrorOk);
        }

        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    });
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doPeerRequest(const proto::router::PeerRequest& request)
{
    const auto request_id = request.request_id();
    const std::string command_name = request.command_name();

    if (command_name != proto::router::kCommandPeerDisconnect)
    {
        CLOG(ERROR) << "Unknown peer request command:" << command_name;

        proto::router::RouterToAdmin message;
        proto::router::PeerResult* peer_result = message.mutable_peer_result();
        peer_result->set_request_id(request_id);
        peer_result->set_command_name(command_name);
        peer_result->set_error_code(proto::router::kErrorInvalidRequest);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
        return;
    }

    RelayWorker* relay_worker = CoreApplication::findWorker<RelayWorker>();
    CHECK(relay_worker);

    const qint64 relay_id = request.relay_id();

    relay_worker->disconnectPeerSession(relay_id, request, this,
        [this, request_id, command_name, relay_id](bool result)
    {
        proto::router::RouterToAdmin message;
        proto::router::PeerResult* peer_result = message.mutable_peer_result();
        peer_result->set_request_id(request_id);
        peer_result->set_command_name(command_name);

        if (!result)
        {
            CLOG(ERROR) << "Relay with id" << relay_id << "is not found";
            peer_result->set_error_code(proto::router::kErrorNotFound);
        }
        else
        {
            peer_result->set_error_code(proto::router::kErrorOk);
        }

        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    });
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doWorkspaceRequest(const proto::router::WorkspaceRequest& request)
{
    const RequestResult handled = handleWorkspaceRequest(database(), requestCaller(), request);

    proto::router::RouterToAdmin message;
    proto::router::WorkspaceResult* result = message.mutable_workspace_result();
    result->set_request_id(request.request_id());
    result->set_command_name(request.command_name());
    result->set_error_code(handled.error_code);
    if (handled.entry_id > 0)
        result->set_entry_id(handled.entry_id);

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));

    applyRequestResult(handled);
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doAccessLogListRequest(const proto::router::AccessLogListRequest& request)
{
    proto::router::RouterToAdmin message;
    proto::router::AccessLogList* list = message.mutable_access_log_list();
    list->set_request_id(request.request_id());

    accessLog().entries(request.filter(), request.max_entry_id(), request.offset(), request.count(), list);

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUpdateStateRequest(const proto::router::UpdateStateRequest& request)
{
    UpdateWorker* update_worker = CoreApplication::findWorker<UpdateWorker>();
    CHECK(update_worker);

    const auto request_id = request.request_id();

    update_worker->requestUpdateState(this, [this, request_id](proto::router::UpdateState&& state)
    {
        proto::router::RouterToAdmin message;
        proto::router::UpdateState* update_state = message.mutable_update_state();
        update_state->Swap(&state);
        update_state->set_request_id(request_id);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    });
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUpdateProgressRequest(const proto::router::UpdateProgressRequest& request)
{
    UpdateWorker* update_worker = CoreApplication::findWorker<UpdateWorker>();
    CHECK(update_worker);

    const auto request_id = request.request_id();

    update_worker->requestUpdateProgress(this, [this, request_id](proto::router::UpdateProgress&& progress)
    {
        proto::router::RouterToAdmin message;
        proto::router::UpdateProgress* update_progress = message.mutable_update_progress();
        update_progress->Swap(&progress);
        update_progress->set_request_id(request_id);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    });
}

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doUpdateRequest(const proto::router::UpdateRequest& request)
{
    UpdateWorker* update_worker = CoreApplication::findWorker<UpdateWorker>();
    CHECK(update_worker);

    const auto request_id = request.request_id();
    const std::string command_name = request.command_name();

    auto send_result = [this, request_id, command_name](std::string_view error_code)
    {
        proto::router::RouterToAdmin message;
        proto::router::UpdateResult* update_result = message.mutable_update_result();
        update_result->set_request_id(request_id);
        update_result->set_command_name(command_name);
        update_result->set_error_code(error_code);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
    };

    if (command_name == proto::router::kCommandUpdateApprove)
    {
        const QString version = QString::fromStdString(request.version());
        const QString channel = QString::fromStdString(request.channel());

        update_worker->approveVersion(version, channel, this,
            [this, version, channel, send_result](std::string_view error_code)
        {
            if (error_code == proto::router::kErrorOk)
                CLOG(INFO) << "Version" << version << "approved for channel" << channel << "by" << userName();

            send_result(error_code);
        });
    }
    else if (command_name == proto::router::kCommandUpdateRevoke)
    {
        const QString version = QString::fromStdString(request.version());
        const QString channel = QString::fromStdString(request.channel());

        update_worker->revokeVersion(version, channel, this,
            [this, version, channel, send_result](std::string_view error_code)
        {
            if (error_code == proto::router::kErrorOk)
                CLOG(INFO) << "Version" << version << "revoked for channel" << channel << "by" << userName();

            send_result(error_code);
        });
    }
    else if (command_name == proto::router::kCommandUpdateCheck)
    {
        update_worker->checkUpdates(this, [this, send_result](std::string_view error_code)
        {
            CLOG(INFO) << "Update check requested by" << userName();
            send_result(error_code);
        });
    }
    else
    {
        CLOG(ERROR) << "Unknown update request command:" << command_name;
        send_result(proto::router::kErrorInvalidRequest);
    }
}

//--------------------------------------------------------------------------------------------------
// The profiles live in a file of their own, opened on the first command that needs them: an
// administrator who never touches profiles does not pay for the file.
ProfileStorage& ClientAdmin::profileStorage()
{
    if (!profile_storage_.isValid())
    {
        if (!profile_storage_.open())
            CLOG(ERROR) << "Unable to open the profile storage";
    }

    return profile_storage_;
}

//--------------------------------------------------------------------------------------------------
// The hosts a profile command can reach, worked out from the params it carries: the hosts the
// profile is attached to and the hosts of the place it is assigned to. The caller reads this
// before the command runs, because a command that takes an assignment away - or the profile
// itself - takes its hosts with it and would leave nothing to look at afterwards.
QList<HostId> affectedHosts(Database& database, ProfileStorage& storage,
                            const std::string& command_name, const std::string& params)
{
    if (command_name == proto::router::kCommandProfileAdd ||
        command_name == proto::router::kCommandProfileList)
    {
        return QList<HostId>();
    }

    const QJsonObject object =
        QJsonDocument::fromJson(QByteArray::fromStdString(params)).object();

    ProfileReconcile reconcile(database, storage);

    QList<HostId> hosts;

    // "profile_modify" and "profile_delete" name the profile with "id", the rest with
    // "profile_id".
    std::string profile_id = object.value("profile_id").toString().toStdString();
    if (profile_id.empty())
        profile_id = object.value("id").toString().toStdString();

    if (!profile_id.empty())
        hosts = reconcile.hostsOfProfile(profile_id);

    const std::string scope = object.value("scope").toString().trimmed().toStdString();
    const std::string scope_id = object.value("scope_id").toString().trimmed().toStdString();

    if (!scope.empty() && !scope_id.empty())
    {
        for (const HostId host_id : reconcile.hostsOfScope(scope, scope_id))
        {
            if (!hosts.contains(host_id))
                hosts.append(host_id);
        }
    }

    return hosts;
}

//--------------------------------------------------------------------------------------------------
// The states the inheritance commands take, by the word the client sends them in. "auto" is
// what the Enable button stages now - the personal choice of a host taken back to the default
// inheritance - and the storage keeps it, so the command reads it too; "enabled" is legacy on
// a host (it reads as auto) but the state a folder turns back on with.
std::optional<int> inheritanceStateOf(const QJsonObject& params)
{
    const QString state = params.value("state").toString().trimmed();

    if (state == QLatin1String("auto"))
        return kInheritAuto;

    if (state == QLatin1String("enabled"))
        return kInheritEnabled;

    if (state == QLatin1String("disabled"))
        return kInheritDisabled;

    return std::nullopt;
}

//--------------------------------------------------------------------------------------------------
// "profile_set_host_inheritance": the host's own decision about one workspace it is a member of.
// The flag lives in the router database (host_workspaces.inherit_state), not in the profile
// storage; what the profiles storage owes afterwards is reworked right here, the way the
// assignment commands do it through the affected-hosts path.
ProfileCommands::Result setHostInheritance(Database& database, ProfileStorage& storage,
                                           const QJsonObject& params)
{
    const HostId host_id = stringToHostId(params.value("host_id").toString());
    const qint64 workspace_id = params.value("workspace_id").toInteger();
    const std::optional<int> state = inheritanceStateOf(params);

    if (host_id == kInvalidHostId || workspace_id <= 0 || !state)
    {
        LOG(ERROR) << "Invalid inheritance request of host" << params.value("host_id").toString()
                   << "in workspace" << workspace_id;
        return ProfileCommands::Result{ proto::router::kErrorInvalidData, "" };
    }

    const std::string_view error =
        HostStore(database).setMembershipInheritance(host_id, workspace_id, *state);
    if (error != proto::router::kErrorOk)
        return ProfileCommands::Result{ std::string(error), "" };

    // The decision changes what the host inherits, so what it owes is worked out again, and a
    // host that is connected right now is told about the new queue at once.
    ProfileReconcile reconcile(database, storage);
    reconcile.reconcileHost(host_id);

    HostWorker* host_worker = CoreApplication::findWorker<HostWorker>();
    if (host_worker)
        host_worker->applyProfiles(host_id);

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = QJsonDocument(QJsonObject{
            { "host_id", params.value("host_id") },
            { "workspace_id", workspace_id },
            { "state", params.value("state") } }).toJson(QJsonDocument::Compact).toStdString();
    return result;
}

//--------------------------------------------------------------------------------------------------
// "profile_set_group_inheritance": the group's decision about its hosts, the whole subtree of it.
ProfileCommands::Result setGroupInheritance(Database& database, ProfileStorage& storage,
                                            const QJsonObject& params)
{
    const qint64 group_id = params.value("group_id").toInteger();
    const std::optional<int> state = inheritanceStateOf(params);

    if (group_id <= 0 || !state)
    {
        LOG(ERROR) << "Invalid inheritance request of group" << group_id;
        return ProfileCommands::Result{ proto::router::kErrorInvalidData, "" };
    }

    const std::string_view error = GroupStore(database).setInheritance(group_id, *state);
    if (error != proto::router::kErrorOk)
        return ProfileCommands::Result{ std::string(error), "" };

    // The hosts of the group and of every group below it change what they inherit: their queues
    // are worked out again, the connected ones told at once.
    ProfileReconcile reconcile(database, storage);
    const QList<HostId> hosts =
        reconcile.hostsOfScope(ProfileStorage::kScopeSpace, QString::number(group_id).toStdString());

    reconcile.reconcileHosts(hosts);

    HostWorker* host_worker = CoreApplication::findWorker<HostWorker>();
    if (host_worker)
    {
        for (const HostId host_id : hosts)
            host_worker->applyProfiles(host_id);
    }

    ProfileCommands::Result result;
    result.error_code = std::string(error);
    result.result = QJsonDocument(QJsonObject{
            { "group_id", group_id },
            { "state", params.value("state") } }).toJson(QJsonDocument::Compact).toStdString();
    return result;
}

//--------------------------------------------------------------------------------------------------
// "profile_force_apply": send the profiles of one host again. The application does not know about
// a change made locally on the host - users added or settings edited there by hand - and this is
// what overwrites the host with what the profiles say it has. The queue first comes to what the
// host owes now (the reconcile every profile command ends with), and the rows that stand at
// applied or error for a profile the host owes go back to pending, so the host takes them again.
// What the resolution no longer wants - a frozen profile, a queued removal - is left alone.
ProfileCommands::Result forceApplyProfiles(Database& database, ProfileStorage& storage,
                                           const QJsonObject& params)
{
    const HostId host_id = stringToHostId(params.value("host_id").toString());

    if (host_id == kInvalidHostId)
    {
        LOG(ERROR) << "Invalid force apply request of host" << params.value("host_id").toString();
        return ProfileCommands::Result{ proto::router::kErrorInvalidData, "" };
    }

    // The host has to be one of the router's: the profiles are sent to a host it knows, and an
    // id nothing knows is refused the way the host commands refuse an unknown host.
    const std::string_view error = HostStore(database).checkEntry(host_id);
    if (error != proto::router::kErrorOk)
        return ProfileCommands::Result{ std::string(error), "" };

    // What the host owes comes to the surface first, so the re-queue below reads the current
    // state and not a stale one: an applied row of the current version stays applied here and
    // only the force apply brings it back, an error row is re-queued by the reconcile itself.
    ProfileReconcile reconcile(database, storage);
    reconcile.reconcileHost(host_id);

    // The owed profiles, by the very resolution the reconcile just ran - the inheritance flags,
    // the cut and the freeze are part of it, so a frozen profile (applied but refused by the
    // flags) is not in this list and does not go back to the queue.
    const QList<std::string> wanted = reconcile.wantedProfiles(host_id);

    qint64 requeued = 0;
    const std::string_view requeue_error =
        storage.requeue(hostIdToString(host_id).toStdString(), wanted, &requeued);
    if (requeue_error != proto::router::kErrorOk)
        return ProfileCommands::Result{ std::string(requeue_error), "" };

    // A host connected right now is told about the queue at once, the way every profile command
    // tells it; the ones that are not keep their rows pending and catch up on their next
    // connection.
    HostWorker* host_worker = CoreApplication::findWorker<HostWorker>();
    if (host_worker)
        host_worker->applyProfiles(host_id);

    ProfileCommands::Result result;
    result.error_code = std::string(proto::router::kErrorOk);
    result.result = QJsonDocument(QJsonObject{
            { "host_id", params.value("host_id") },
            { "requeued", requeued } }).toJson(QJsonDocument::Compact).toStdString();
    return result;
}

//--------------------------------------------------------------------------------------------------
// "profile_clear_apply": drop the apply state rows of one host - without reconciling and without
// re-applying anything. The button that sends it serves the hosts that are gone from the router
// while their queue still hangs on; a live host would be queued again by the reconcile this
// command deliberately does not run, so no reconcile and no applyProfiles go with it. The host is
// checked against the router's list: a host the router knows keeps everything the flag says it
// carries - the applied row and the newer-version rows queued while it still has the old profile
// - and only the work the host never received goes; a host that is gone takes every row with it.
ProfileCommands::Result clearApplyProfiles(Database& database, ProfileStorage& storage,
                                           const QJsonObject& params)
{
    const HostId host_id = stringToHostId(params.value("host_id").toString());

    if (host_id == kInvalidHostId)
    {
        LOG(ERROR) << "Invalid clear apply request of host" << params.value("host_id").toString();
        return ProfileCommands::Result{ proto::router::kErrorInvalidData, "" };
    }

    // A database that cannot be read is not a host that is gone: the command is refused and
    // nothing is dropped, the way the read that fails drops nothing in the prune.
    const std::string_view check = HostStore(database).checkEntry(host_id);
    if (check == proto::router::kErrorInternalError)
        return ProfileCommands::Result{ proto::router::kErrorInternalError, "" };

    const bool clear_applied = check != proto::router::kErrorOk;

    qint64 removed = 0;
    const std::string_view error =
        storage.dequeueHost(hostIdToString(host_id).toStdString(), clear_applied, &removed);
    if (error != proto::router::kErrorOk)
        return ProfileCommands::Result{ std::string(error), "" };

    ProfileCommands::Result result;
    result.error_code = std::string(proto::router::kErrorOk);
    result.result = QJsonDocument(QJsonObject{
            { "host_id", params.value("host_id") },
            { "removed", removed },
            { "clear_applied", clear_applied } }).toJson(QJsonDocument::Compact).toStdString();
    return result;
}

//--------------------------------------------------------------------------------------------------
namespace {

// The profile commands that change the profiles, their assignments or the apply queue. The list
// is a read, so it stays allowed while the profile editor is turned off.
bool isProfileEditCommand(const std::string& command_name)
{
    return command_name == proto::router::kCommandProfileAdd ||
           command_name == proto::router::kCommandProfileModify ||
           command_name == proto::router::kCommandProfileDelete ||
           command_name == proto::router::kCommandProfileAssign ||
           command_name == proto::router::kCommandProfileUnassign ||
           command_name == proto::router::kCommandProfileSetHostInheritance ||
           command_name == proto::router::kCommandProfileSetGroupInheritance ||
           command_name == proto::router::kCommandProfileForceApply ||
           command_name == proto::router::kCommandProfileClearApply;
}

} // namespace

//--------------------------------------------------------------------------------------------------
void ClientAdmin::doProfileRequest(const proto::router::ProfileRequest& request)
{
    const std::string command_name = request.command_name();

    // The author of the change is the administrator the session authenticated as: a name the
    // client put into the params is replaced here, the same way the config commands do it.
    const std::string params = paramsWithInitiator(request.params(), userName());

    proto::router::RouterToAdmin message;
    proto::router::ProfileResult* result = message.mutable_profile_result();
    result->set_request_id(request.request_id());
    result->set_command_name(command_name);

    // The profile editor can be turned off in the router configuration: the client hides the
    // profile interface then, but the router refuses the changes by itself, so nothing that
    // changes a profile, its assignments or the queue gets through from any client. The profiles
    // stored before keep being applied to the hosts: the reconcile and the apply of a host do
    // not come through here.
    if (!Settings::instance().isProfileEditingEnabled() && isProfileEditCommand(command_name))
    {
        CLOG(WARNING) << "Profile command" << command_name << "refused: profile editing is disabled";
        result->set_error_code(proto::router::kErrorAccessDenied);
        sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
        return;
    }

    ProfileStorage& storage = profileStorage();

    if (!storage.isValid())
    {
        CLOG(ERROR) << "Profile command" << command_name << "refused: no profile storage";
        result->set_error_code(proto::router::kErrorInternalError);
    }
    else if (command_name == proto::router::kCommandProfileSetHostInheritance ||
             command_name == proto::router::kCommandProfileSetGroupInheritance)
    {
        // The inheritance commands are handled here and not in ProfileCommands: they write the
        // flags of the router database (host_workspaces and host_groups), which the profile
        // storage does not see, and they work out what the affected hosts owe themselves.
        const QJsonObject object =
            QJsonDocument::fromJson(QByteArray::fromStdString(params)).object();

        const ProfileCommands::Result handled =
            command_name == proto::router::kCommandProfileSetHostInheritance
                ? setHostInheritance(database(), storage, object)
                : setGroupInheritance(database(), storage, object);

        result->set_error_code(handled.error_code);
        if (!handled.result.empty())
            result->set_result(handled.result);

        if (handled.error_code == proto::router::kErrorOk)
        {
            CLOG(INFO) << "Profile command" << command_name << "by" << userName();

            // The lists the other sessions cache have changed: the states of hosts and groups
            // are part of what they show.
            RequestResult notify;
            notify.error_code = handled.error_code;
            notify.notify_flags = command_name == proto::router::kCommandProfileSetHostInheritance
                                      ? ClientWorker::NOTIFY_HOSTS
                                      : ClientWorker::NOTIFY_GROUPS | ClientWorker::NOTIFY_HOSTS;
            applyRequestResult(notify);
        }
        else
        {
            CLOG(WARNING) << "Profile command" << command_name << "by" << userName()
                          << "failed:" << handled.error_code;
        }
    }
    else if (command_name == proto::router::kCommandProfileForceApply)
    {
        // The force apply is handled here and not in ProfileCommands: it reads the tree of the
        // host and its inheritance flags from the router database and re-queues by the
        // reconcile, which the profile storage does not see - the way the inheritance commands
        // are. Nothing of the host or the groups changes, so no notify flags go with it: the
        // ordinary profile commands do not set them either.
        const QJsonObject object =
            QJsonDocument::fromJson(QByteArray::fromStdString(params)).object();

        const ProfileCommands::Result handled = forceApplyProfiles(database(), storage, object);

        result->set_error_code(handled.error_code);
        if (!handled.result.empty())
            result->set_result(handled.result);

        if (handled.error_code == proto::router::kErrorOk)
        {
            CLOG(INFO) << "Profile command" << command_name << "by" << userName();
        }
        else
        {
            CLOG(WARNING) << "Profile command" << command_name << "by" << userName()
                          << "failed:" << handled.error_code;
        }
    }
    else if (command_name == proto::router::kCommandProfileClearApply)
    {
        // The clear apply is handled here and not in ProfileCommands: it only drops the rows of
        // the host - the queue of a host the router still knows, every row of one that is gone -
        // with no reconcile and no re-apply. Nothing of the host or the groups changes, so no
        // notify flags go with it: the ordinary profile commands do not set them either.
        const QJsonObject object =
            QJsonDocument::fromJson(QByteArray::fromStdString(params)).object();

        const ProfileCommands::Result handled = clearApplyProfiles(database(), storage, object);

        result->set_error_code(handled.error_code);
        if (!handled.result.empty())
            result->set_result(handled.result);

        if (handled.error_code == proto::router::kErrorOk)
        {
            CLOG(INFO) << "Profile command" << command_name << "by" << userName();
        }
        else
        {
            CLOG(WARNING) << "Profile command" << command_name << "by" << userName()
                          << "failed:" << handled.error_code;
        }
    }
    else
    {
        // The rows of hosts the router has deleted would hang in the apply states for good - no
        // reconcile reaches them any more, the hosts are gone. The list request is the moment
        // that sweeps them away: the client reads it on every refresh, so the garbage goes before
        // the answer is built and the answer carries the rows that are left.
        if (command_name == proto::router::kCommandProfileList)
            ProfileCommands::pruneDeletedHosts(database(), storage);

        const QList<HostId> affected = affectedHosts(database(), storage, command_name, params);

        const ProfileCommands::Result handled =
            ProfileCommands::apply(storage, command_name, params);

        result->set_error_code(handled.error_code);

        if (!handled.result.empty())
            result->set_result(handled.result);

        if (command_name == proto::router::kCommandProfileList)
        {
            // A read is routine: it stays out of the way of the log.
            CLOG(TRACE) << "Profile list requested by" << userName();
        }
        else if (handled.error_code == proto::router::kErrorOk)
        {
            CLOG(INFO) << "Profile command" << command_name << "by" << userName();
        }
        else
        {
            CLOG(WARNING) << "Profile command" << command_name << "by" << userName()
                          << "failed:" << handled.error_code;
        }

        if (handled.error_code == proto::router::kErrorOk &&
            command_name != proto::router::kCommandProfileList)
        {
            // What the affected hosts owe is worked out again from scratch: a host that lost its
            // profile drops the row, one that gained it or got a new version gets one.
            ProfileReconcile reconcile(database(), storage);
            reconcile.reconcileHosts(affected);

            // The hosts that are connected get the change now; the ones that are not keep their
            // row pending and catch up on their next connection.
            HostWorker* host_worker = CoreApplication::findWorker<HostWorker>();
            if (host_worker)
            {
                for (const HostId host_id : affected)
                    host_worker->applyProfiles(host_id);
            }
        }
    }

    sendMessage(proto::router::CHANNEL_ID_ADMIN, serialize(message));
}
