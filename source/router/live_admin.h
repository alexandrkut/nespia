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

// The administrator session of a live check: one connection to a router running as a process of
// its own, and the requests a check makes over it. Test-only code - it lives here so that both
// the check of the router (source/router/live_profile_check_unittest.cc) and the check of the
// client (source/client/router/live_profile_client_unittest.cc) can talk to the same router
// without either of them growing a second copy of the handshake.
//
// The check is run by hand and skipped unless the environment names the router:
//
//   ASPIA_LIVE_DB        the database of the router - the host id is read out of it
//   ASPIA_LIVE_ROUTER    address:port of the client port of the router
//   ASPIA_LIVE_USER      the administrator to log in as
//   ASPIA_LIVE_PASSWORD  its password

#ifndef ROUTER_LIVE_ADMIN_H
#define ROUTER_LIVE_ADMIN_H

#include <QByteArray>
#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QThread>

#include <functional>
#include <iostream>
#include <string>

#include "base/crypto/secure_string.h"
#include "base/net/tcp_channel.h"
#include "base/net/tcp_channel_native.h"
#include "base/peer/client_authenticator.h"
#include "base/peer/host_id.h"
#include "base/serialization.h"
#include "base/sql/sql_database.h"
#include "base/sql/sql_query.h"
#include "base/time_types.h"
#include "proto/key_exchange.h"
#include "proto/router_admin.h"
#include "proto/router_client.h"
#include "proto/router_constants.h"

//--------------------------------------------------------------------------------------------------
// Runs the event loop until |done| holds. The deadline turns a stuck check into a failure
// instead of a hang - the same shape LoopbackChannel uses for its own waits.
inline bool waitFor(const std::function<bool()>& done, int seconds = 30)
{
    const TimePoint deadline = Clock::now() + Seconds(seconds);

    while (!done())
    {
        if (Clock::now() >= deadline)
            return false;

        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
// The administrator of a live check: one connection to the router and the requests a check
// makes over it.
class LiveAdmin
{
public:
    struct Answer
    {
        std::string error_code;
        std::string result; // JSON
    };

    ~LiveAdmin() { delete channel_; }

    // Logs in at |address| ("host:port") as |user|. Returns false when the router does not take
    // the session - the wrong password, a second factor the check cannot give, no router there.
    bool connectTo(const QString& address, const QString& user, const QString& password)
    {
        const int colon = address.lastIndexOf(QLatin1Char(':'));
        if (colon <= 0)
            return false;

        ClientAuthenticator* authenticator = new ClientAuthenticator();
        authenticator->setIdentify(proto::key_exchange::IDENTIFY_SRP);
        authenticator->setUserName(user);
        authenticator->setPassword(SecureString(password));
        authenticator->setSessionType(proto::router::SESSION_TYPE_ADMIN);

        channel_ = new TcpChannelNative(TcpChannel::Type::DIRECT, authenticator, nullptr);

        QObject::connect(channel_, &TcpChannel::sig_authenticated, channel_, [this]()
        {
            channel_->setPaused(false);
            authenticated_ = true;
        });

        QObject::connect(channel_, &TcpChannel::sig_errorOccurred, channel_,
                         [this](TcpChannel::ErrorCode /* error_code */)
        {
            failed_ = true;
        });

        QObject::connect(channel_, &TcpChannel::sig_messageReceived, channel_,
                         [this](quint8 /* channel_id */, const QByteArray& buffer)
        {
            onMessage(buffer);
        });

        channel_->connectTo(address.left(colon), static_cast<quint16>(address.mid(colon + 1).toUInt()));
        return waitFor([this]() { return authenticated_ || failed_; }, 20);
    }

    //------------------------------------------------------------------------------------------------
    // One profile command and its answer.
    Answer profile(const char* command_name, const QJsonObject& params)
    {
        const int request_id = ++request_id_;
        pending_profile_id_ = request_id;
        have_profile_ = false;

        proto::router::AdminToRouter message;
        proto::router::ProfileRequest* request = message.mutable_profile_request();
        request->set_request_id(request_id);
        request->set_command_name(command_name);
        request->set_params(QJsonDocument(params).toJson(QJsonDocument::Compact).toStdString());

        channel_->send(proto::router::CHANNEL_ID_ADMIN, serialize(message));

        if (!waitFor([this]() { return have_profile_ || failed_; }, 30))
            return { "timeout", std::string() };

        return profile_answer_;
    }

    //------------------------------------------------------------------------------------------------
    // The state the router keeps for one host and one profile, or an empty string when there is
    // no row for the pair.
    std::string applyState(const std::string& host_id, const std::string& profile_id)
    {
        const Answer answer = profile("profile_list", QJsonObject());
        if (answer.error_code != proto::router::kErrorOk)
            return std::string();

        const QJsonObject root =
            QJsonDocument::fromJson(QByteArray::fromStdString(answer.result)).object();

        for (const QJsonValue& value : root.value("apply").toArray())
        {
            const QJsonObject row = value.toObject();
            if (row.value("host_id").toString().toStdString() == host_id &&
                row.value("profile_id").toString().toStdString() == profile_id)
            {
                return row.value("state").toString().toStdString();
            }
        }

        return std::string();
    }

    //------------------------------------------------------------------------------------------------
    // Waits until the router says the host has the profile in |state|.
    bool waitForState(const std::string& host_id, const std::string& profile_id,
                      const std::string& state, int seconds)
    {
        const TimePoint deadline = Clock::now() + Seconds(seconds);
        std::string seen;

        for (;;)
        {
            seen = applyState(host_id, profile_id);
            if (seen == state)
                return true;

            if (Clock::now() >= deadline)
            {
                std::cout << "  still '" << seen << "' instead of '" << state << "'" << std::endl;
                return false;
            }

            QThread::msleep(500);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
        }
    }

    //------------------------------------------------------------------------------------------------
    // The telemetry the host reported last. The router keeps the last report even when the host
    // is away, so this is the state of the host as of its last answer.
    std::string telemetry(const std::string& host_id)
    {
        const int request_id = ++request_id_;
        pending_telemetry_id_ = request_id;
        have_telemetry_ = false;

        proto::router::AdminToRouter message;
        proto::router::HostTelemetryRequest* request = message.mutable_host_telemetry_request();
        request->set_request_id(request_id);
        request->set_host_id(stringToHostId(QString::fromStdString(host_id)));

        channel_->send(proto::router::CHANNEL_ID_ADMIN, serialize(message));

        if (!waitFor([this]() { return have_telemetry_ || failed_; }, 30))
            return std::string();

        return telemetry_json_;
    }

    //------------------------------------------------------------------------------------------------
    // Any command that reaches the host through the transport of the configuration commands: the
    // users of the host, the approval that gives it a permanent id, and so on. An answer of
    // "host_offline" says the host is not connected right now. |params| is the JSON body of the
    // command (the values of a "set_*" command, the pre-built SRP pair of a user command).
    Answer hostCommand(const char* command_name, const std::string& host_id,
                       const QJsonObject& params = QJsonObject())
    {
        const int request_id = ++request_id_;
        pending_host_id_ = request_id;
        have_host_ = false;

        proto::router::AdminToRouter message;
        proto::router::HostRequest* request = message.mutable_host_request();
        request->set_request_id(request_id);
        request->set_command_name(command_name);
        request->mutable_host()->set_host_id(stringToHostId(QString::fromStdString(host_id)));
        if (!params.isEmpty())
        {
            request->set_params(
                QJsonDocument(params).toJson(QJsonDocument::Compact).toStdString());
        }

        channel_->send(proto::router::CHANNEL_ID_ADMIN, serialize(message));

        if (!waitFor([this]() { return have_host_ || failed_; }, 30))
            return { "timeout", std::string() };

        return host_answer_;
    }

    //------------------------------------------------------------------------------------------------
    // The users of the host as the host reports them: names, session masks, flags and the SRP
    // salt/verifier, which an administrator snapshot of the users is built from.
    Answer hostUsers(const std::string& host_id)
    {
        return hostCommand(proto::router::kCommandHostGetUsers, host_id);
    }

    //------------------------------------------------------------------------------------------------
    // The host that is connected to the router right now. A host the router does not know yet -
    // one whose key is not in its database - is kept among the temporary hosts, which is where
    // the host of a check shows up. Empty when nothing is connected.
    std::string connectedHostId()
    {
        const int request_id = ++request_id_;
        pending_temp_hosts_id_ = request_id;
        have_temp_hosts_ = false;

        proto::router::ClientToRouter message;
        proto::router::TempHostListRequest* request = message.mutable_temp_host_list_request();
        request->set_request_id(request_id);
        request->set_offset(0);
        request->set_count(10);
        request->set_portable(false);

        channel_->send(proto::router::CHANNEL_ID_CLIENT, serialize(message));

        if (!waitFor([this]() { return have_temp_hosts_ || failed_; }, 20))
            return std::string();

        if (temp_hosts_.error_code() != proto::router::kErrorOk || temp_hosts_.host_size() == 0)
            return std::string();

        return hostIdToString(static_cast<HostId>(temp_hosts_.host(0).temp_id())).toStdString();
    }

    bool failed() const { return failed_; }

private:
    void onMessage(const QByteArray& buffer)
    {
        proto::router::RouterToAdmin message;
        if (parse(buffer, &message))
        {
            if (message.has_profile_result() &&
                message.profile_result().request_id() == pending_profile_id_)
            {
                profile_answer_.error_code = message.profile_result().error_code();
                profile_answer_.result = message.profile_result().result();
                have_profile_ = true;
                return;
            }

            if (message.has_host_telemetry_result() &&
                message.host_telemetry_result().request_id() == pending_telemetry_id_)
            {
                telemetry_json_ = message.host_telemetry_result().json();
                have_telemetry_ = true;
                return;
            }

            if (message.has_host_result() &&
                message.host_result().request_id() == pending_host_id_)
            {
                host_answer_.error_code = message.host_result().error_code();
                host_answer_.result = message.host_result().result();
                have_host_ = true;
                return;
            }
        }

        // The lists of the address book travel on the client channel of the session.
        proto::router::RouterToClient client_message;
        if (parse(buffer, &client_message) &&
            client_message.has_temp_host_list() &&
            client_message.temp_host_list().request_id() == pending_temp_hosts_id_)
        {
            temp_hosts_ = client_message.temp_host_list();
            have_temp_hosts_ = true;
        }
    }

    TcpChannel* channel_ = nullptr;
    int request_id_ = 0;

    int pending_profile_id_ = 0;
    bool have_profile_ = false;
    Answer profile_answer_;

    int pending_telemetry_id_ = 0;
    bool have_telemetry_ = false;
    std::string telemetry_json_;

    int pending_host_id_ = 0;
    bool have_host_ = false;
    Answer host_answer_;

    int pending_temp_hosts_id_ = 0;
    bool have_temp_hosts_ = false;
    proto::router::TempHostList temp_hosts_;

    bool authenticated_ = false;
    bool failed_ = false;
};

//--------------------------------------------------------------------------------------------------
// The host a check works on: the one that connected to the router last. Read out of the router
// database, which a check reads while the router holds it - the database runs in WAL mode and a
// second connection to the same file is fine. Empty when the environment names no database.
inline std::string liveHostId()
{
    const QString path = qEnvironmentVariable("ASPIA_LIVE_DB");
    if (path.isEmpty())
        return std::string();

    SqlDatabase database;
    if (!database.open(path))
        return std::string();

    SqlQuery query(database, "SELECT id FROM hosts ORDER BY last_connect DESC LIMIT 1");
    if (query.next() != SqlQuery::StepResult::ROW)
        return std::string();

    return hostIdToString(static_cast<HostId>(query.columnUInt64(0))).toStdString();
}

#endif // ROUTER_LIVE_ADMIN_H
