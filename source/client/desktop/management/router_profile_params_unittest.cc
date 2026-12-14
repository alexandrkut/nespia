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

#include "client/desktop/management/router_profile_params.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <gtest/gtest.h>

#include "base/crypto/big_num.h"
#include "base/crypto/secure_string.h"
#include "base/crypto/srp_math.h"
#include "base/peer/user.h"
#include "client/config.h"
#include "proto/peer.h"

namespace {

//--------------------------------------------------------------------------------------------------
// A credentials profile the way the router stores it after checking it.
QJsonArray credentialsPayload()
{
    const User user = User::create("alice", SecureString("Password1234!"));

    QJsonObject entry;
    entry.insert("name", user.name);
    entry.insert("group", user.group);
    entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
    entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
    entry.insert("sessions", 31);
    entry.insert("flags", User::ENABLED);

    QJsonArray array;
    array.append(entry);
    return array;
}

//--------------------------------------------------------------------------------------------------
// The record of the address book with a name, a password and everything else unset.
CredentialConfig makeRecord(const QString& username, const QString& password)
{
    CredentialConfig record;
    record.setUsername(username);
    record.setPassword(SecureString(password));
    return record;
}

//--------------------------------------------------------------------------------------------------
// Whether the pair of a record is a pair the host would take: the hex has to be the encoding of
// the bytes and the verifier has to belong to the group it names.
bool pairIsValid(const QJsonObject& entry)
{
    const QString group = entry.value("group").toString();
    const QByteArray salt = QByteArray::fromHex(entry.value("salt").toString().toLatin1());
    const QByteArray verifier = QByteArray::fromHex(entry.value("verifier").toString().toLatin1());

    if (salt.size() != 64 || salt.toHex() != entry.value("salt").toString().toLatin1())
        return false;

    if (verifier.isEmpty() ||
        verifier.toHex() != entry.value("verifier").toString().toLatin1())
    {
        return false;
    }

    const std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(group);
    if (!ng.has_value())
        return false;

    return SrpMath::verify_v(BigNum::fromByteArray(verifier),
                             BigNum::fromStdString(ng->first));
}

} // namespace

//--------------------------------------------------------------------------------------------------
// A credentials profile turns into the params of add_user: the six fields, nothing else.
TEST(RouterProfileParamsTest, CredentialsProfileGivesTheShapeOfAddUser)
{
    const QJsonArray users = RouterProfileParams::usersOfProfile(credentialsPayload());
    ASSERT_EQ(users.size(), 1);

    const QJsonObject params = RouterProfileParams::addUserParams(users.first().toObject());

    EXPECT_EQ(params.value("name").toString(), "alice");
    EXPECT_EQ(params.value("group").toString(), "8192");
    EXPECT_EQ(params.value("sessions").toInteger(), 31);
    EXPECT_EQ(params.value("flags").toInteger(), User::ENABLED);
    EXPECT_TRUE(pairIsValid(params));

    // The command carries the six fields of add_user and nothing else.
    EXPECT_EQ(params.keys().size(), 6);

    // A payload that holds no list of users gives nothing to send - the dialog stays in the mode
    // it had.
    EXPECT_TRUE(RouterProfileParams::usersOfProfile(QJsonValue(QJsonArray())).isEmpty());
    EXPECT_TRUE(RouterProfileParams::usersOfProfile(QJsonValue(QJsonObject())).isEmpty());
    EXPECT_TRUE(RouterProfileParams::usersOfProfile(QJsonValue(QString("not a list"))).isEmpty());

    QJsonArray not_objects;
    not_objects.append(QJsonValue(QString("a user that is not an object")));
    EXPECT_TRUE(RouterProfileParams::usersOfProfile(QJsonValue(not_objects)).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A host_config profile turns into the params of apply_full_config: the config as it is stored,
// nothing kept back.
TEST(RouterProfileParamsTest, HostConfigProfileGivesTheParamsOfFullConfig)
{
    const QString config = R"({"database":{"tcp_port":8060},"system":{"update_channel":"beta"}})";

    const QJsonObject from_string = RouterProfileParams::fullConfigParams(QJsonValue(config));
    EXPECT_EQ(from_string.value("config_json").toString(), config);
    EXPECT_TRUE(from_string.value("keep_local").toArray().isEmpty());
    EXPECT_FALSE(from_string.value("dry_run").toBool());

    // The config may also arrive as an object; it is stored the same way.
    const QJsonObject from_object =
        RouterProfileParams::fullConfigParams(QJsonValue(
            QJsonDocument::fromJson(config.toUtf8()).object()));
    EXPECT_EQ(from_object.value("config_json").toString(), config);

    // Nothing a host could apply gives no params at all, which the caller refuses.
    EXPECT_TRUE(RouterProfileParams::fullConfigParams(QJsonValue(QJsonArray())).isEmpty());
    EXPECT_TRUE(RouterProfileParams::fullConfigParams(QJsonValue()).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The dialogs offer the profiles of their own kind, and nothing at all when there are none - the
// mode they had before stays.
TEST(RouterProfileParamsTest, OnlyTheProfilesOfTheAskedKindAreOffered)
{
    // The router hands the payload over as a string of JSON; the dialogs want the value.
    QJsonArray list;
    list.append(QJsonObject{ { "id", "1" },
                             { "kind", "credentials" },
                             { "name", "office" },
                             { "version", 3 },
                             { "payload", QString::fromUtf8(
                                 QJsonDocument(credentialsPayload()).toJson(
                                     QJsonDocument::Compact)) } });
    list.append(QJsonObject{ { "id", "2" },
                             { "kind", "host_config" },
                             { "name", "servers" },
                             { "version", 1 },
                             { "payload", "{}" } });

    const QJsonArray credentials =
        RouterProfileParams::profilesOfKind(QJsonValue(list), "credentials");
    ASSERT_EQ(credentials.size(), 1);
    EXPECT_EQ(credentials.first().toObject().value("id").toString(), "1");
    EXPECT_EQ(credentials.first().toObject().value("name").toString(), "office");
    EXPECT_EQ(credentials.first().toObject().value("version").toInteger(), 3);
    EXPECT_TRUE(credentials.first().toObject().value("payload").isArray());

    const QJsonArray configs =
        RouterProfileParams::profilesOfKind(QJsonValue(list), "host_config");
    ASSERT_EQ(configs.size(), 1);
    EXPECT_EQ(configs.first().toObject().value("id").toString(), "2");
    EXPECT_TRUE(configs.first().toObject().value("payload").isObject());

    // No profiles of that kind - the dialog has nothing to offer and keeps its old mode.
    EXPECT_TRUE(RouterProfileParams::profilesOfKind(QJsonValue(QJsonArray()), "credentials")
                    .isEmpty());
    EXPECT_TRUE(RouterProfileParams::profilesOfKind(QJsonValue(list), "nothing-else").isEmpty());
    EXPECT_TRUE(RouterProfileParams::profilesOfKind(QJsonValue(QJsonObject()), "credentials")
                    .isEmpty());
}

//--------------------------------------------------------------------------------------------------
// Exporting the address book into a profile computes an SRP pair for every record: the password
// never leaves the caller and what comes out is a pair the host accepts.
TEST(RouterProfileParamsTest, ExportComputesTheSrpPairOfEveryRecord)
{
    QList<CredentialConfig> records;
    records.append(makeRecord("alice", "Password1234!"));
    records.append(makeRecord("bob", "AnotherPass1!"));

    const QJsonArray users = RouterProfileParams::usersFromRecords(records);
    ASSERT_EQ(users.size(), 2);

    EXPECT_EQ(users.at(0).toObject().value("name").toString(), "alice");
    EXPECT_EQ(users.at(1).toObject().value("name").toString(), "bob");
    EXPECT_TRUE(pairIsValid(users.at(0).toObject()));
    EXPECT_TRUE(pairIsValid(users.at(1).toObject()));

    // The users get every session and stay enabled, which is what the dialog that adds a user by
    // hand offers by default.
    EXPECT_EQ(users.at(0).toObject().value("sessions").toInteger(),
              static_cast<qint64>(proto::peer::SESSION_TYPE_ALL));
    EXPECT_EQ(users.at(0).toObject().value("flags").toInteger(), User::ENABLED);

    // A record without a password has no pair to compute, and one such record fails the export
    // instead of quietly leaving a user out of the profile.
    QList<CredentialConfig> broken;
    broken.append(makeRecord("alice", "Password1234!"));
    broken.append(makeRecord("nobody", QString()));
    EXPECT_TRUE(RouterProfileParams::usersFromRecords(broken).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// Changing the password of one user of a profile recomputes that pair and leaves the rest of the
// list exactly as it was: the name, the group, the sessions and the flags of the user do not move.
TEST(RouterProfileParamsTest, ChangingAPasswordRecomputesOnlyThatPair)
{
    QList<CredentialConfig> records;
    records.append(makeRecord("alice", "Password1234!"));
    records.append(makeRecord("bob", "AnotherPass1!"));

    const QJsonArray before = RouterProfileParams::usersFromRecords(records);
    ASSERT_EQ(before.size(), 2);

    const QJsonArray after =
        RouterProfileParams::usersWithPassword(before, "alice", SecureString("NewPass5678!"));
    ASSERT_EQ(after.size(), 2);

    const QJsonObject changed = after.at(0).toObject();
    const QJsonObject unchanged = after.at(1).toObject();

    // The pair of alice is a new one, and it belongs to the group she had.
    EXPECT_NE(changed.value("salt").toString(), before.at(0).toObject().value("salt").toString());
    EXPECT_NE(changed.value("verifier").toString(),
              before.at(0).toObject().value("verifier").toString());
    EXPECT_TRUE(pairIsValid(changed));
    EXPECT_EQ(changed.value("name").toString(), "alice");
    EXPECT_EQ(changed.value("group").toString(),
              before.at(0).toObject().value("group").toString());
    EXPECT_EQ(changed.value("sessions").toInteger(),
              before.at(0).toObject().value("sessions").toInteger());
    EXPECT_EQ(changed.value("flags").toInteger(), before.at(0).toObject().value("flags").toInteger());

    // Bob is not touched at all - not his pair, not his fields.
    EXPECT_EQ(unchanged.value("salt").toString(),
              before.at(1).toObject().value("salt").toString());
    EXPECT_EQ(unchanged.value("verifier").toString(),
              before.at(1).toObject().value("verifier").toString());

    // The same password of the same user is a different pair every time: the salt is new.
    const QJsonArray twice =
        RouterProfileParams::usersWithPassword(before, "alice", SecureString("NewPass5678!"));
    ASSERT_EQ(twice.size(), 2);
    EXPECT_NE(twice.at(0).toObject().value("salt").toString(), changed.value("salt").toString());

    // A profile that holds no such user has nothing to change.
    EXPECT_TRUE(
        RouterProfileParams::usersWithPassword(before, "nobody", SecureString("NewPass5678!"))
            .isEmpty());
}
