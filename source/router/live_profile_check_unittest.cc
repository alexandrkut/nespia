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

// The live check of the profiles: a router running as a process of its own, a host connected to
// it, and an administrator session that makes the whole way from a profile to the settings of the
// host. Both tests are skipped unless the environment names the router, so the unit tests stay
// hermetic and the check is run by hand:
//
//   ASPIA_LIVE_DB        the database of the router - the host id is read out of it and the
//                        administrator of the check is written into it before the router starts
//   ASPIA_LIVE_ROUTER    address:port of the client port of the router
//   ASPIA_LIVE_USER      the administrator to log in as
//   ASPIA_LIVE_PASSWORD  its password
//
// The setup is in reports/plan-profiles-phase2.md.

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QThread>

#include <functional>
#include <iostream>
#include <string>

#include <gtest/gtest.h>

#include "base/crypto/secure_byte_array.h"
#include "base/crypto/secure_string.h"
#include "base/crypto/x25519_key_pair.h"
#include "base/net/tcp_channel.h"
#include "base/net/tcp_channel_native.h"
#include "base/peer/client_authenticator.h"
#include "base/peer/host_id.h"
#include "base/peer/router_user.h"
#include "base/peer/user.h"
#include "base/serialization.h"
#include "base/sql/sql_database.h"
#include "base/sql/sql_query.h"
#include "base/time_types.h"
#include "proto/key_exchange.h"
#include "proto/router_admin.h"
#include "proto/router_client.h"
#include "proto/router_constants.h"
#include "router/live_admin.h"
#include "router/storage/database.h"
#include "router/storage/profile_storage.h"
#include "router/storage/user_store.h"
#include "router/settings.h"

namespace {

// The administrator the check writes into the database of the router before the router starts.
const char kLiveUser[] = "profile-check";
const QString kLivePassword = QStringLiteral("ProfileCheck1234!");

// How long the check waits for the telemetry of the host. The host reports right after a
// configuration command and then once a minute (kTelemetryInterval), and the router keeps at most
// one report every five seconds (kMinTelemetryInterval), so a window of one period is what makes
// sure a report with the new settings is seen.
constexpr int kTelemetryWaitSeconds = 75;

//--------------------------------------------------------------------------------------------------
// Reads a number out of the telemetry of the host: 0 when the path is not in it.
qint64 telemetryNumber(const std::string& json, const char* section, const char* field)
{
    const QJsonObject root = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
    return root.value(section).toObject().value(field).toInteger();
}

} // namespace

//--------------------------------------------------------------------------------------------------
// Writes the administrator of the check into the database of the router. Run before the router
// starts: the router reads its users when it comes up.
TEST(LiveProfileCheck, PrepareRouterDatabase)
{
    const QString path = qEnvironmentVariable("ASPIA_LIVE_DB");
    if (path.isEmpty())
        GTEST_SKIP() << "ASPIA_LIVE_DB is not set, the live check is not prepared";

    Database database;
    ASSERT_TRUE(database.open(path)) << "unable to open the router database";

    UserStore users(database);

    RouterUser user = RouterUser::create(QLatin1String(kLiveUser), SecureString(kLivePassword));
    ASSERT_TRUE(user.isValid());
    user.sessions = proto::router::SESSION_TYPE_ADMIN;
    user.flags = User::ENABLED;

    RouterUser existing;
    if (users.find(QLatin1String(kLiveUser), &existing) == proto::router::kErrorOk)
    {
        // A run that was cut short leaves the user behind; the database of this check is a copy,
        // so dropping the old record and adding a fresh one is enough.
        ASSERT_EQ(users.remove(existing.entry_id), proto::router::kErrorOk);
    }

    ASSERT_EQ(users.add(user), proto::router::kErrorOk);
    std::cout << "prepared the administrator " << kLiveUser << " in " << path.toStdString()
              << std::endl;
}

//--------------------------------------------------------------------------------------------------
// The public key of the router that the hosts pin: the counterpart of the private key the router
// holds for them. The check writes it into the host before it points the host at the router of
// the check - a host accepts only the router whose key it was given.
TEST(LiveProfileCheck, PrintHostFacingPublicKey)
{
    const QString config = qEnvironmentVariable("ASPIA_ROUTER_CONFIG_FILE");
    if (config.isEmpty())
        GTEST_SKIP() << "ASPIA_ROUTER_CONFIG_FILE is not set, the live check is not prepared";

    Settings settings;
    const std::optional<SecureByteArray> private_key = settings.hostPrivateKey();
    ASSERT_TRUE(private_key.has_value()) << "the configuration holds no key for hosts";

    const X25519KeyPair keys = X25519KeyPair::fromPrivateKey(*private_key);
    ASSERT_TRUE(keys.isValid());

    const QByteArray public_key = keys.publicKey().toHex();
    std::cout << "HOST_KEY=" << public_key.constData() << std::endl;
}

//--------------------------------------------------------------------------------------------------
// The whole way: a profile of the settings, a profile of the users, the change of a profile, and
// every step of it seen from the router and from the host itself.
TEST(LiveProfileCheck, ApplyProfilesToTheConnectedHost)
{
    const QString address = qEnvironmentVariable("ASPIA_LIVE_ROUTER");
    const QString user = qEnvironmentVariable("ASPIA_LIVE_USER");
    const QString password = qEnvironmentVariable("ASPIA_LIVE_PASSWORD");

    if (address.isEmpty() || user.isEmpty() || password.isEmpty())
        GTEST_SKIP() << "the live check is not configured (ASPIA_LIVE_ROUTER/USER/PASSWORD)";

    std::cout << "connecting to the router at " << address.toStdString() << std::endl;

    LiveAdmin admin;
    ASSERT_TRUE(admin.connectTo(address, user, password))
        << "the router did not take the session - wrong password, a second factor, or no router";

    // The host of the check is one the router of the check does not know yet, so it starts out as
    // a temporary host. The router keeps no telemetry of a host it does not know (host.cc:329),
    // so the host is approved first: it comes back with a permanent id and reports like every
    // other host, which is what the read-back of the settings needs.
    std::string host_id = admin.connectedHostId();

    if (!host_id.empty())
    {
        std::cout << "approving the temporary host " << host_id << std::endl;

        const LiveAdmin::Answer approved =
            admin.hostCommand(proto::router::kCommandHostApprove, host_id);
        ASSERT_EQ(approved.error_code, proto::router::kErrorOk) << approved.result;

        // The router drops the connection of the temporary host so that it comes back with its
        // permanent id, which is in the database of the router from then on.
        const TimePoint approve_deadline = Clock::now() + Seconds(60);
        for (;;)
        {
            const std::string candidate = liveHostId();
            if (!candidate.empty() &&
                admin.hostUsers(candidate).error_code == proto::router::kErrorOk)
            {
                host_id = candidate;
                break;
            }

            if (Clock::now() >= approve_deadline)
            {
                host_id.clear();
                break;
            }

            QThread::msleep(500);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
        }
    }

    if (host_id.empty())
        host_id = liveHostId();
    if (host_id.empty())
        FAIL() << "no host is connected to the router";

    std::cout << "working on host " << host_id << std::endl;

    // The host has to be connected: every command of a configuration goes through the transport
    // that answers "host_offline" for a host that is not there.
    const LiveAdmin::Answer users_before = admin.hostUsers(host_id);
    ASSERT_EQ(users_before.error_code, proto::router::kErrorOk)
        << "the host is not connected to the router (" << users_before.error_code << ")";

    const QJsonArray users_before_array =
        QJsonDocument::fromJson(QByteArray::fromStdString(users_before.result)).array();
    std::cout << "the host is online with " << users_before_array.size() << " users" << std::endl;

    // --- The settings of the host ---------------------------------------------------------------
    std::cout << "[1] a host_config profile" << std::endl;

    // The host only takes a check frequency it knows: 1, 7 or 30 days
    // (host_config_applier.cc:936-944). The host was found with 7, so 1 is a change it can see.
    QJsonObject config_payload;
    config_payload.insert("system", QJsonObject{ { "update_check_frequency", 1 } });

    QJsonObject add;
    add.insert("kind", QLatin1String(ProfileStorage::kKindHostConfig));
    add.insert("name", "live check");
    add.insert("payload", config_payload);

    const LiveAdmin::Answer added = admin.profile("profile_add", add);
    ASSERT_EQ(added.error_code, proto::router::kErrorOk) << added.result;

    const std::string profile_id =
        QJsonDocument::fromJson(QByteArray::fromStdString(added.result))
            .object()
            .value("profile_id")
            .toString()
            .toStdString();
    ASSERT_FALSE(profile_id.empty());

    QJsonObject assign;
    assign.insert("profile_id", QString::fromStdString(profile_id));
    assign.insert("scope", QLatin1String(ProfileStorage::kScopeHost));
    assign.insert("scope_id", QString::fromStdString(host_id));
    assign.insert("is_default", false);
    assign.insert("excluded", false);

    ASSERT_EQ(admin.profile("profile_assign", assign).error_code, proto::router::kErrorOk);

    // The host is connected, so the row does not wait for a reconnect.
    ASSERT_TRUE(admin.waitForState(host_id, profile_id, ProfileStorage::kStateApplied, 60))
        << "the router never got the answer of the host";

    // The read-back: the host reports its settings with the telemetry the router keeps, and the
    // field the profile carries has to be the value the profile carried.
    const TimePoint telemetry_deadline = Clock::now() + Seconds(kTelemetryWaitSeconds);
    qint64 frequency = 0;
    for (;;)
    {
        frequency = telemetryNumber(admin.telemetry(host_id), "update", "check_frequency");
        if (frequency == 1 || Clock::now() >= telemetry_deadline)
            break;

        QThread::msleep(500);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    }
    EXPECT_EQ(frequency, 1) << "the host did not report the value of the profile";

    // --- The users of the host -----------------------------------------------------------------
    // replace_users swaps the whole list of the host, so the profile carries the users the host
    // was found with as well: the check cannot read a list back out of the host that it could put
    // there, and the host must not lose the accounts it had. The list comes out of the export the
    // check was set up with.
    std::cout << "[2] a credentials profile" << std::endl;

    {
        QJsonArray entries;

        const QString export_path = qEnvironmentVariable("ASPIA_LIVE_HOST_EXPORT");
        if (!export_path.isEmpty())
        {
            QFile export_file(export_path);
            if (export_file.open(QFile::ReadOnly))
            {
                const QJsonObject exported =
                    QJsonDocument::fromJson(export_file.readAll()).object();
                entries = exported.value(QLatin1String("database")).toObject()
                              .value(QLatin1String("users")).toArray();
            }
        }

        User probe = User::create("live-check-user", SecureString("LiveCheck1234!"));
        ASSERT_TRUE(probe.isValid());

        QJsonObject entry;
        entry.insert("name", probe.name);
        entry.insert("group", probe.group);
        entry.insert("salt", QString::fromLatin1(probe.salt.toHex()));
        entry.insert("verifier", QString::fromLatin1(probe.verifier.toHex()));
        entry.insert("sessions", 31);
        entry.insert("flags", User::ENABLED);
        entries.append(entry);

        QJsonObject users_payload;
        users_payload.insert("kind", QLatin1String(ProfileStorage::kKindCredentials));
        users_payload.insert("name", "live check users");
        users_payload.insert("payload", entries);

        const LiveAdmin::Answer added_users = admin.profile("profile_add", users_payload);
        ASSERT_EQ(added_users.error_code, proto::router::kErrorOk) << added_users.result;

        const std::string users_profile_id =
            QJsonDocument::fromJson(QByteArray::fromStdString(added_users.result))
                .object()
                .value("profile_id")
                .toString()
                .toStdString();

        QJsonObject assign_users;
        assign_users.insert("profile_id", QString::fromStdString(users_profile_id));
        assign_users.insert("scope", QLatin1String(ProfileStorage::kScopeHost));
        assign_users.insert("scope_id", QString::fromStdString(host_id));
        assign_users.insert("is_default", false);
        assign_users.insert("excluded", false);

        ASSERT_EQ(admin.profile("profile_assign", assign_users).error_code, proto::router::kErrorOk);
        ASSERT_TRUE(admin.waitForState(host_id, users_profile_id, ProfileStorage::kStateApplied, 60));

        const TimePoint users_deadline = Clock::now() + Seconds(kTelemetryWaitSeconds);
        qint64 count = 0;
        for (;;)
        {
            count = telemetryNumber(admin.telemetry(host_id), "users", "total");
            if (count == entries.size() || Clock::now() >= users_deadline)
                break;

            QThread::msleep(500);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
        }
        EXPECT_EQ(count, entries.size()) << "the host does not report the users of the profile";

        // The profile stays: what the host has now is the list of the profile, and the setup puts
        // the host back the way it was found when the check is over.
        std::cout << "  the host reports " << count << " users" << std::endl;
    }

    // --- A change of the profile ----------------------------------------------------------------
    std::cout << "[3] a change of the profile raises the version" << std::endl;

    QJsonObject modify;
    modify.insert("id", QString::fromStdString(profile_id));
    modify.insert("base_version", 1);

    // The second version carries another value, so the second application is visible in the
    // telemetry of the host and not only in the journal of the router.
    QJsonObject changed_payload;
    changed_payload.insert("system", QJsonObject{ { "update_check_frequency", 30 } });
    modify.insert("payload", changed_payload);

    const LiveAdmin::Answer modified = admin.profile("profile_modify", modify);
    ASSERT_EQ(modified.error_code, proto::router::kErrorOk) << modified.result;
    EXPECT_EQ(QJsonDocument::fromJson(QByteArray::fromStdString(modified.result))
                  .object()
                  .value("version")
                  .toInteger(),
              2);

    ASSERT_TRUE(admin.waitForState(host_id, profile_id, ProfileStorage::kStateApplied, 60));

    const TimePoint changed_deadline = Clock::now() + Seconds(kTelemetryWaitSeconds);
    qint64 changed_frequency = 0;
    for (;;)
    {
        changed_frequency = telemetryNumber(admin.telemetry(host_id), "update", "check_frequency");
        if (changed_frequency == 30 || Clock::now() >= changed_deadline)
            break;

        QThread::msleep(500);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
    }
    EXPECT_EQ(changed_frequency, 30) << "the second version of the profile was not applied";

    // The queue of the host says which version it has, and the journal says when it answered.
    const LiveAdmin::Answer listed = admin.profile("profile_list", QJsonObject());
    ASSERT_EQ(listed.error_code, proto::router::kErrorOk);

    bool saw_version_two = false;
    const QJsonObject root = QJsonDocument::fromJson(QByteArray::fromStdString(listed.result)).object();
    for (const QJsonValue& value : root.value("apply").toArray())
    {
        const QJsonObject row = value.toObject();
        if (row.value("host_id").toString().toStdString() == host_id &&
            row.value("profile_id").toString().toStdString() == profile_id)
        {
            saw_version_two = row.value("version").toInteger() == 2 &&
                              row.value("state").toString() == QLatin1String(ProfileStorage::kStateApplied) &&
                              row.value("last_attempt").toInteger() > 0;
        }
    }
    EXPECT_TRUE(saw_version_two) << "the journal does not carry the second version";

    // The check leaves the router the way it found it.
    QJsonObject remove;
    remove.insert("id", QString::fromStdString(profile_id));
    EXPECT_EQ(admin.profile("profile_delete", remove).error_code, proto::router::kErrorOk);

    std::cout << "live check finished" << std::endl;
}
