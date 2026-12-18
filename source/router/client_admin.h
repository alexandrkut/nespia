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

#ifndef ROUTER_CLIENT_ADMIN_H
#define ROUTER_CLIENT_ADMIN_H

#include <QJsonObject>

#include "router/client_manager.h"
#include "router/profile_commands.h"
#include "router/storage/profile_storage.h"

namespace proto::router {
class AccessLogListRequest;
class ClientListRequest;
class ClientRequest;
class HostRequest;
class HostTelemetryRequest;
class PeerRequest;
class ProfileRequest;
class RelayListRequest;
class RelayRequest;
class UpdateProgressRequest;
class UpdateRequest;
class UpdateStateRequest;
class UserListRequest;
class UserRequest;
class UserTokenListRequest;
class UserTokenRequest;
class WorkspaceRequest;
} // namespace proto::router

class ClientAdmin final : public ClientManager
{
    Q_OBJECT

public:
    ClientAdmin(Database& database, AccessLog& access_log, TcpChannel* channel, QObject* parent,
                bool two_factor_required = true);
    ~ClientAdmin() final;

    // Puts the authenticated administrator's name into a config command's JSON params. Any
    // "initiator" supplied by the client is replaced, never trusted. Exposed for the tests that
    // check the author of a command cannot be forged.
    static std::string paramsWithInitiator(const std::string& params, const std::string& user_name);

signals:
    void sig_clientListRequest(const proto::router::ClientListRequest& request);
    void sig_clientRequest(const proto::router::ClientRequest& request);

protected:
    // ClientOperator implementation.
    void onSessionMessage(quint8 channel_id, const QByteArray& buffer) final;

private:
    void doRelayListRequest(const proto::router::RelayListRequest& request);
    void doUserListRequest(const proto::router::UserListRequest& request);
    void doUserRequest(const proto::router::UserRequest& request);
    void doUserTokenListRequest(const proto::router::UserTokenListRequest& request);
    void doUserTokenRequest(const proto::router::UserTokenRequest& request);
    void doHostRequest(const proto::router::HostRequest& request);
    void doHostTelemetryRequest(const proto::router::HostTelemetryRequest& request);
    void doRelayRequest(const proto::router::RelayRequest& request);
    void doPeerRequest(const proto::router::PeerRequest& request);
    void doWorkspaceRequest(const proto::router::WorkspaceRequest& request);
    void doAccessLogListRequest(const proto::router::AccessLogListRequest& request);
    void doUpdateStateRequest(const proto::router::UpdateStateRequest& request);
    void doUpdateProgressRequest(const proto::router::UpdateProgressRequest& request);
    void doUpdateRequest(const proto::router::UpdateRequest& request);
    void doProfileRequest(const proto::router::ProfileRequest& request);

    // The profiles of the router, opened on the first command that needs them. The file is its
    // own (profiles.db3), the same way the update approvals keep updates.db3.
    ProfileStorage& profileStorage();

    ProfileStorage profile_storage_;

    Q_DISABLE_COPY_MOVE(ClientAdmin)
};

// "profile_clear_apply": drop the apply state rows of one host - the work a live host never
// received, every row of a host the router has deleted. No session, no reconcile and no
// re-apply go with it: the command is a database question and a storage question, and nothing
// else. Exposed for the tests, the way paramsWithInitiator is.
ProfileCommands::Result clearApplyProfiles(Database& database, ProfileStorage& storage,
                                           const QJsonObject& params);

#endif // ROUTER_CLIENT_ADMIN_H
