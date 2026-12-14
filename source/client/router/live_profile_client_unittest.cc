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

// The live check of the client side of the profiles: the same router, the same host and the
// same administrator as the check of the router (source/router/live_profile_check_unittest.cc),
// but every payload is built by the builders the client dialogs use - the export of the address
// book into a profile, the params of add_user out of a profile, and the recomputed pair of a
// password change. Skipped unless the environment names the router:
//
//   ASPIA_LIVE_DB         the database of the router - the host id is read out of it
//   ASPIA_LIVE_ROUTER     address:port of the client port of the router
//   ASPIA_LIVE_USER       the administrator to log in as
//   ASPIA_LIVE_PASSWORD   its password
//   ASPIA_LIVE_HOST_EXPORT  optional: the export of the host, read for the port the host
//                        listens on, so that the check can log in as the user of the profile
//
// The setup is in reports/plan-profiles-phase2.md.

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QThread>

#include <iostream>
#include <optional>
#include <string>

#include <gtest/gtest.h>

#include "base/crypto/big_num.h"
#include "base/crypto/secure_string.h"
#include "base/crypto/srp_math.h"
#include "base/net/tcp_channel.h"
#include "base/net/tcp_channel_native.h"
#include "base/peer/client_authenticator.h"
#include "base/peer/user.h"
#include "client/config.h"
#include "client/desktop/management/router_profile_params.h"
#include "proto/key_exchange.h"
#include "proto/peer.h"
#include "proto/router_constants.h"
#include "router/live_admin.h"

namespace {

const char kProfileName[] = "client live check";
const char kSnapshotName[] = "client live check snapshot";
const char kAlice[] = "live-check-alice";
const QString kOldPassword = QStringLiteral("Password1234!");
const QString kNewPassword = QStringLiteral("NewPassword1234!");

//--------------------------------------------------------------------------------------------------
// The records of the address book the export works from: what the credentials of the client
// look like before they become a profile of the router.
QList<CredentialConfig> liveRecords()
{
    CredentialConfig alice;
    alice.setUsername(QLatin1String(kAlice));
    alice.setDisplayName(QStringLiteral("Alice"));
    alice.setPassword(SecureString(kOldPassword));

    CredentialConfig bob;
    bob.setUsername(QStringLiteral("live-check-bob"));
    bob.setDisplayName(QStringLiteral("Bob"));
    bob.setPassword(SecureString(QStringLiteral("AnotherPass1!")));

    return { alice, bob };
}

//--------------------------------------------------------------------------------------------------
// The profile of the check out of the list the router answers with, or an empty object. The
// payload comes over as a string of JSON - it is read the way the dialogs read it, through the
// normalizer of the client.
QJsonObject findProfile(LiveAdmin& admin, const std::string& profile_id)
{
    const LiveAdmin::Answer answer = admin.profile("profile_list", QJsonObject());
    if (answer.error_code != proto::router::kErrorOk)
        return QJsonObject();

    const QJsonObject root =
        QJsonDocument::fromJson(QByteArray::fromStdString(answer.result)).object();

    for (const QJsonValue& value : RouterProfileParams::profilesOfKind(
             root.value("profiles"), QLatin1String("credentials")))
    {
        const QJsonObject profile = value.toObject();
        if (profile.value("id").toString().toStdString() == profile_id)
            return profile;
    }

    return QJsonObject();
}

//--------------------------------------------------------------------------------------------------
// The profiles of the check by name, so that a run cut short does not leave one behind.
void dropProfilesNamed(LiveAdmin& admin, const QString& name)
{
    const LiveAdmin::Answer answer = admin.profile("profile_list", QJsonObject());
    if (answer.error_code != proto::router::kErrorOk)
        return;

    const QJsonObject root =
        QJsonDocument::fromJson(QByteArray::fromStdString(answer.result)).object();

    for (const QJsonValue& value : root.value("profiles").toArray())
    {
        const QJsonObject profile = value.toObject();
        if (profile.value("name").toString() != name)
            continue;

        QJsonObject params;
        params.insert("id", profile.value("id"));
        admin.profile("profile_delete", params);
    }
}

//--------------------------------------------------------------------------------------------------
// Whether the host already has a user with that name.
bool hasUser(const QJsonArray& users, const QString& name)
{
    for (const QJsonValue& value : users)
    {
        if (value.toObject().value("name").toString().compare(name, Qt::CaseInsensitive) == 0)
            return true;
    }

    return false;
}

//--------------------------------------------------------------------------------------------------
// The entry id the host gives to the user with that name, or -1.
qint64 entryOf(const QJsonArray& users, const QString& name)
{
    for (const QJsonValue& value : users)
    {
        const QJsonObject user = value.toObject();
        if (user.value("name").toString().compare(name, Qt::CaseInsensitive) == 0)
            return user.value("entry_id").toInteger(-1);
    }

    return -1;
}

//--------------------------------------------------------------------------------------------------
// Whether the pair of the record belongs to |password|: the verifier recomputed from the salt
// and the name of the record with that password has to be the verifier the record carries.
bool pairMatches(const QJsonObject& entry, const SecureString& password)
{
    const std::optional<SrpMath::NgPair> ng =
        SrpMath::pairByGroup(entry.value("group").toString());
    if (!ng.has_value())
        return false;

    const QByteArray salt =
        QByteArray::fromHex(entry.value("salt").toString().toLatin1());
    const QByteArray verifier =
        QByteArray::fromHex(entry.value("verifier").toString().toLatin1());

    const BigNum s = BigNum::fromByteArray(salt);
    const BigNum N = BigNum::fromStdString(ng->first);
    const BigNum g = BigNum::fromStdString(ng->second);

    return SrpMath::calc_v(entry.value("name").toString(), password, s, N, g).toByteArray() ==
           verifier;
}

//--------------------------------------------------------------------------------------------------
// The port the host of the check listens on, out of the export the check was set up with. 0
// when the environment names no export - the login below is then left out of the check.
quint16 liveHostPort()
{
    const QString path = qEnvironmentVariable("ASPIA_LIVE_HOST_EXPORT");
    if (path.isEmpty())
        return 0;

    QFile file(path);
    if (!file.open(QFile::ReadOnly))
        return 0;

    const QJsonObject config =
        QJsonDocument::fromJson(file.readAll()).object();
    return static_cast<quint16>(
        config.value("database").toObject().value("tcp_port").toInteger(0));
}

//--------------------------------------------------------------------------------------------------
// A login at the host of the check as |name| with |password|: the answer of the host to the
// pair the profile carries. True only when the host accepted the session.
bool loginToHost(quint16 port, const QString& name, const SecureString& password)
{
    if (port == 0)
        return false;

    ClientAuthenticator* authenticator = new ClientAuthenticator();
    authenticator->setIdentify(proto::key_exchange::IDENTIFY_SRP);
    authenticator->setUserName(name);
    authenticator->setPassword(password);
    authenticator->setSessionType(proto::peer::SESSION_TYPE_DESKTOP);

    TcpChannelNative channel(TcpChannel::Type::DIRECT, authenticator, nullptr);

    bool authenticated = false;
    bool failed = false;

    QObject::connect(&channel, &TcpChannel::sig_authenticated, &channel, [&]()
    {
        channel.setPaused(false);
        authenticated = true;
    });

    QObject::connect(&channel, &TcpChannel::sig_errorOccurred, &channel,
                     [&](TcpChannel::ErrorCode /* error_code */)
    {
        failed = true;
    });

    channel.connectTo(QStringLiteral("127.0.0.1"), port, Seconds(30));

    if (!waitFor([&]() { return authenticated || failed; }, 15))
        return false;

    return authenticated;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// The whole client way: the address book into a profile, the profile onto the host the way the
// bulk dialog sends it, and the password of one user of the profile changed by recomputing the
// pair - with the host accepting a login under the new password at the end.
TEST(LiveProfileClientCheck, FromTheAddressBookToTheHostAndBack)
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

    // The host of the check may be one the router of the check does not know yet: it then starts
    // out as a temporary host, which has no row of its own to send a command to. It is approved
    // first - it comes back with a permanent id, which is what the rest of the check works on.
    std::string host_id = admin.connectedHostId();

    if (!host_id.empty())
    {
        std::cout << "approving the temporary host " << host_id << std::endl;

        const LiveAdmin::Answer approved =
            admin.hostCommand(proto::router::kCommandHostApprove, host_id);
        ASSERT_EQ(approved.error_code, std::string(proto::router::kErrorOk))
            << approved.result;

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

    // The user list of the host, with the answer checked: a host that does not answer is a
    // failure of this check, and not an empty list to work around.
    const auto users_of_host = [&admin, &host_id](const char* what)
    {
        const LiveAdmin::Answer answer = admin.hostUsers(host_id);
        EXPECT_EQ(answer.error_code, std::string(proto::router::kErrorOk))
            << what << ": " << answer.error_code << " " << answer.result;
        return QJsonDocument::fromJson(QByteArray::fromStdString(answer.result)).array();
    };

    // A run that was cut short leaves its profile behind; this one starts from a clean slate.
    dropProfilesNamed(admin, QLatin1String(kProfileName));
    dropProfilesNamed(admin, QLatin1String(kSnapshotName));

    // --- [1] the export: the records of the address book into a profile ------------------------
    std::cout << "[1] the address book becomes a profile" << std::endl;

    const QJsonArray users = RouterProfileParams::usersFromRecords(liveRecords());
    ASSERT_EQ(users.size(), 2) << "the export did not build a pair for every record";
    EXPECT_TRUE(pairMatches(users.at(0).toObject(), SecureString(kOldPassword)));
    EXPECT_TRUE(pairMatches(users.at(1).toObject(), SecureString(QStringLiteral("AnotherPass1!"))));

    QJsonObject add;
    add.insert("kind", QLatin1String("credentials"));
    add.insert("name", QLatin1String(kProfileName));
    add.insert("payload", users);

    const LiveAdmin::Answer added = admin.profile("profile_add", add);
    ASSERT_EQ(added.error_code, proto::router::kErrorOk) << added.result;

    const std::string profile_id =
        QJsonDocument::fromJson(QByteArray::fromStdString(added.result))
            .object().value("profile_id").toString().toStdString();
    ASSERT_FALSE(profile_id.empty());

    QJsonObject stored = findProfile(admin, profile_id);
    ASSERT_FALSE(stored.isEmpty()) << "the profile is not in the list of the router";
    EXPECT_EQ(stored.value("version").toInteger(), 1);
    EXPECT_EQ(stored.value("payload").toArray().size(), 2);

    // The name the profile was given is the name it is listed under, and the list carries the
    // kind it was created with - the client found it by that kind, through profilesOfKind.
    EXPECT_EQ(stored.value("name").toString(), QLatin1String(kProfileName));
    {
        const LiveAdmin::Answer list_answer = admin.profile("profile_list", QJsonObject());
        ASSERT_EQ(list_answer.error_code, std::string(proto::router::kErrorOk))
            << list_answer.result;

        const QJsonObject list_root =
            QJsonDocument::fromJson(QByteArray::fromStdString(list_answer.result)).object();

        bool kind_ok = false;
        for (const QJsonValue& value : list_root.value("profiles").toArray())
        {
            const QJsonObject profile = value.toObject();
            if (profile.value("id").toString().toStdString() != profile_id)
                continue;

            kind_ok = profile.value("kind").toString() == QLatin1String("credentials");
        }
        EXPECT_TRUE(kind_ok) << "the profile is not listed as a credentials profile";
    }

    // --- [2] the bulk path: one add_user per user of the profile ------------------------------
    std::cout << "[2] the profile goes onto the host" << std::endl;

    const QJsonArray before = users_of_host("user list before");
    ASSERT_FALSE(before.isEmpty()) << "the host did not answer with its user list";

    const QJsonArray from_profile =
        RouterProfileParams::usersOfProfile(stored.value("payload"));
    ASSERT_EQ(from_profile.size(), 2);

    // A run that was cut short leaves its users on the host; this check adds them itself, so
    // they go first - which is also what makes the preview of the bulk dialog honest.
    for (const QJsonValue& value : from_profile)
    {
        const QString name = value.toObject().value("name").toString();
        const qint64 entry = entryOf(before, name);
        if (entry <= 0)
            continue;

        QJsonObject params;
        params.insert("entry_id", entry);
        ASSERT_EQ(admin.hostCommand(proto::router::kCommandHostRemoveUser, host_id, params)
                      .error_code,
                  proto::router::kErrorOk) << "unable to remove " << name.toStdString();
    }

    int sent = 0;
    for (const QJsonValue& value : from_profile)
    {
        const QJsonObject params = RouterProfileParams::addUserParams(value.toObject());
        const QString name = params.value("name").toString();

        if (hasUser(before, name))
        {
            std::cout << "  " << name.toStdString() << " is already on the host" << std::endl;
            continue;
        }

        const LiveAdmin::Answer answer =
            admin.hostCommand(proto::router::kCommandHostAddUser, host_id, params);
        ASSERT_EQ(answer.error_code, proto::router::kErrorOk)
            << "add_user " << name.toStdString() << ": " << answer.result;
        ++sent;
    }
    EXPECT_EQ(sent, 2) << "the users of the profile did not reach the host";

    const QJsonArray after = users_of_host("user list after the add");
    for (const QJsonValue& value : from_profile)
        EXPECT_TRUE(hasUser(after, value.toObject().value("name").toString()))
            << "the host does not have the user of the profile";

    // --- [3] the snapshot: the users the host reports become a profile ------------------------
    std::cout << "[3] a snapshot of the host users becomes a profile" << std::endl;

    {
        int skipped_disabled = 0;
        const QJsonArray snapshot =
            RouterProfileParams::usersFromHostUsers(QJsonValue(after), &skipped_disabled);
        ASSERT_FALSE(snapshot.isEmpty())
            << "the host did not report the salt/verifier of its users, there is no snapshot";

        // The pairs of the users this check put on the host are the pairs of the profile they
        // came from: the snapshot carries exactly what the host holds.
        for (const QJsonValue& value : from_profile)
        {
            const QJsonObject expected = value.toObject();
            bool found = false;

            for (const QJsonValue& snap_value : snapshot)
            {
                const QJsonObject snap_user = snap_value.toObject();
                if (snap_user.value("name").toString() != expected.value("name").toString())
                    continue;

                found = true;
                EXPECT_EQ(snap_user.value("salt").toString(), expected.value("salt").toString());
                EXPECT_EQ(snap_user.value("verifier").toString(),
                          expected.value("verifier").toString());
            }

            EXPECT_TRUE(found) << "the snapshot has no user " << expected.value("name").toString().toStdString();
        }

        QJsonObject snap_add;
        snap_add.insert("kind", QLatin1String("credentials"));
        snap_add.insert("name", QLatin1String(kSnapshotName));
        snap_add.insert("payload", snapshot);

        const LiveAdmin::Answer snap_added = admin.profile("profile_add", snap_add);
        ASSERT_EQ(snap_added.error_code, proto::router::kErrorOk) << snap_added.result;

        const std::string snap_id =
            QJsonDocument::fromJson(QByteArray::fromStdString(snap_added.result))
                .object().value("profile_id").toString().toStdString();
        ASSERT_FALSE(snap_id.empty());

        const QJsonObject snap_stored = findProfile(admin, snap_id);
        ASSERT_FALSE(snap_stored.isEmpty());
        EXPECT_EQ(snap_stored.value("payload").toArray().size(), snapshot.size());

        QJsonObject snap_delete;
        snap_delete.insert("id", QLatin1String(snap_id.c_str()));
        EXPECT_EQ(admin.profile("profile_delete", snap_delete).error_code,
                  proto::router::kErrorOk);
    }

    // --- [4] the password change: the pair recomputed, the profile written back ---------------
    std::cout << "[4] the password of one user of the profile is changed" << std::endl;

    const QJsonArray stored_users = stored.value("payload").toArray();
    const QJsonArray changed = RouterProfileParams::usersWithPassword(
        stored_users, QLatin1String(kAlice), SecureString(kNewPassword));
    ASSERT_EQ(changed.size(), 2) << "the profile holds no such user";

    const QJsonObject changed_alice = changed.at(0).toObject();
    EXPECT_TRUE(pairMatches(changed_alice, SecureString(kNewPassword)))
        << "the recomputed pair does not belong to the new password";
    EXPECT_NE(changed_alice.value("salt").toString(),
              stored_users.at(0).toObject().value("salt").toString());

    // The other user of the profile is not touched at all.
    EXPECT_EQ(changed.at(1), stored_users.at(1));

    QJsonObject modify;
    modify.insert("id", QLatin1String(profile_id.c_str()));
    modify.insert("base_version", 1);
    modify.insert("payload", changed);

    const LiveAdmin::Answer modified = admin.profile("profile_modify", modify);
    ASSERT_EQ(modified.error_code, proto::router::kErrorOk) << modified.result;

    // The version moved, which is what the queue of the router carries to the hosts, and the
    // payload of the profile is the one with the new pair.
    stored = findProfile(admin, profile_id);
    ASSERT_FALSE(stored.isEmpty());
    EXPECT_EQ(stored.value("version").toInteger(), 2);
    EXPECT_EQ(stored.value("payload").toArray().at(0), changed.at(0));
    EXPECT_EQ(stored.value("payload").toArray().at(1), changed.at(1));

    // --- [5] the host takes the new pair, and answers a login with the new password -----------
    std::cout << "[5] the host takes the new pair" << std::endl;

    const QJsonArray with_entry = users_of_host("user list for the entry id");
    const qint64 entry_id = entryOf(with_entry, QLatin1String(kAlice));
    ASSERT_GT(entry_id, 0) << "the host does not have the user of the profile";

    QJsonObject modify_user;
    modify_user.insert("entry_id", entry_id);
    modify_user.insert("name", QLatin1String(kAlice));
    modify_user.insert("group", changed_alice.value("group"));
    modify_user.insert("salt", changed_alice.value("salt"));
    modify_user.insert("verifier", changed_alice.value("verifier"));
    modify_user.insert("sessions", changed_alice.value("sessions"));
    modify_user.insert("flags", changed_alice.value("flags"));

    const LiveAdmin::Answer rewritten =
        admin.hostCommand(proto::router::kCommandHostModifyUser, host_id, modify_user);
    ASSERT_EQ(rewritten.error_code, proto::router::kErrorOk) << rewritten.result;

    const quint16 port = liveHostPort();
    if (port == 0)
    {
        std::cout << "  no export to read the port of the host from, "
                     "the login under the new password is left out" << std::endl;
    }
    else
    {
        EXPECT_TRUE(loginToHost(port, QLatin1String(kAlice), SecureString(kNewPassword)))
            << "the host did not accept a login of the user with the new password";
        EXPECT_FALSE(loginToHost(port, QLatin1String(kAlice), SecureString(kOldPassword)))
            << "the host still accepts the password that was changed";
    }

    // --- [6] cleanup: the profile and the users this check put on the host -------------------
    std::cout << "[6] cleanup" << std::endl;

    {
        QJsonObject params;
        params.insert("id", QLatin1String(profile_id.c_str()));
        EXPECT_EQ(admin.profile("profile_delete", params).error_code, proto::router::kErrorOk);
    }

    const QJsonArray final_users = users_of_host("user list before the cleanup");
    for (const QJsonValue& value : from_profile)
    {
        const QString name = value.toObject().value("name").toString();
        const qint64 entry = entryOf(final_users, name);
        if (entry <= 0)
            continue;

        QJsonObject params;
        params.insert("entry_id", entry);
        EXPECT_EQ(admin.hostCommand(proto::router::kCommandHostRemoveUser, host_id, params)
                      .error_code,
                  proto::router::kErrorOk) << "unable to remove " << name.toStdString();
    }
}
