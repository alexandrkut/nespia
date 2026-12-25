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

#include "router/profile_commands.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include "base/crypto/secure_string.h"
#include "base/peer/host_id.h"
#include "base/peer/user.h"
#include "proto/router_constants.h"
#include "router/client_admin.h"
#include "router/router_test_base.h"
#include "router/storage/profile_storage.h"

namespace {

std::string paramsOf(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

// A host config payload with both sections the host reads.
QJsonObject configPayload()
{
    return QJsonObject{
        { "database", QJsonObject{ { "tcp_port", 8060 } } },
        { "system", QJsonObject{ { "update_channel", "stable" } } } };
}

// A credentials payload the way the dialog that builds one hands it over: a real SRP pair, made
// the same way the client makes it for "add user on hosts".
QJsonArray credentialsPayload()
{
    const User user = User::create("alice", SecureString("Password1234!"));

    QJsonObject entry;
    entry.insert("name", user.name);
    entry.insert("group", user.group);
    entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
    entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
    entry.insert("sessions", 31); // DESKTOP | FILE_TRANSFER | SYSTEM_INFO | CHAT | TERMINAL
    entry.insert("flags", User::ENABLED);

    QJsonArray array;
    array.append(entry);
    return array;
}

//--------------------------------------------------------------------------------------------------
// One user entry of a credentials payload, with a real pair for |password|.
QJsonObject credentialsEntry(const QString& name, const QString& password)
{
    const User user = User::create(name, SecureString(password));

    QJsonObject entry;
    entry.insert("name", user.name);
    entry.insert("group", user.group);
    entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
    entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
    entry.insert("sessions", 31);
    entry.insert("flags", User::ENABLED);
    return entry;
}

} // namespace

class ProfileCommandsTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());
        ASSERT_TRUE(storage_.open(temp_dir_.path() + "/profiles.db3"));
    }

    ProfileCommands::Result run(const char* command_name, const QJsonObject& object)
    {
        return ProfileCommands::apply(storage_, command_name, paramsOf(object));
    }

    QList<ProfileStorage::Profile> profiles()
    {
        QList<ProfileStorage::Profile> list;
        EXPECT_EQ(storage_.list(&list), proto::router::kErrorOk);
        return list;
    }

    QTemporaryDir temp_dir_;
    ProfileStorage storage_;
};

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileCommandsTest, AddAnswersIdAndVersion)
{
    QJsonObject params;
    params.insert("kind", ProfileStorage::kKindHostConfig);
    params.insert("name", "workstations");
    params.insert("payload", configPayload());

    const ProfileCommands::Result result = run(proto::router::kCommandProfileAdd, params);
    ASSERT_EQ(result.error_code, proto::router::kErrorOk);

    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(result.result)).object();
    const std::string id = answer.value("profile_id").toString().toStdString();
    EXPECT_FALSE(id.empty());
    EXPECT_EQ(answer.value("version").toInteger(), 1);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.constFirst().id, id);
    EXPECT_EQ(stored.constFirst().version, 1);
    // The payload is stored as the config itself, not as the envelope it arrived in.
    EXPECT_EQ(stored.constFirst().payload,
              QString::fromUtf8(QJsonDocument(configPayload()).toJson(QJsonDocument::Compact))
                  .toStdString());
}

//--------------------------------------------------------------------------------------------------
// The author of a change is the administrator the session belongs to: a name the client put into
// the params is replaced, and what the storage keeps is the name of the session.
TEST_F(ProfileCommandsTest, AuthorOfTheChangeIsTheSessionUser)
{
    QJsonObject params;
    params.insert("initiator", "spoofed");
    params.insert("kind", ProfileStorage::kKindHostConfig);
    params.insert("name", "servers");
    params.insert("payload", configPayload());

    const std::string stamped = ClientAdmin::paramsWithInitiator(paramsOf(params), "real-admin");
    const ProfileCommands::Result result =
        ProfileCommands::apply(storage_, proto::router::kCommandProfileAdd, stamped);

    ASSERT_EQ(result.error_code, proto::router::kErrorOk);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.constFirst().updated_by, "real-admin");
    EXPECT_NE(stored.constFirst().updated_by, "spoofed");

    // The same for a change of an existing profile.
    QJsonObject modify;
    modify.insert("id", QString::fromStdString(stored.constFirst().id));
    modify.insert("base_version", 1);
    modify.insert("name", "servers-2");
    const std::string stamped_modify =
        ClientAdmin::paramsWithInitiator(paramsOf(modify), "admin-2");

    ASSERT_EQ(ProfileCommands::apply(storage_, proto::router::kCommandProfileModify, stamped_modify)
                  .error_code,
              proto::router::kErrorOk);

    const QList<ProfileStorage::Profile> changed = profiles();
    ASSERT_EQ(changed.size(), 1);
    EXPECT_EQ(changed.constFirst().name, "servers-2");
    EXPECT_EQ(changed.constFirst().updated_by, "admin-2");
}

//--------------------------------------------------------------------------------------------------
// A credentials payload that could never be applied is refused while it is made: the salt has to
// be the 64 bytes the host asks for, and the hex has to be the encoding of those bytes.
TEST_F(ProfileCommandsTest, BadHexInCredentialsIsRefused)
{
    QJsonArray array = credentialsPayload();
    QJsonObject entry = array.first().toObject();
    entry.insert("salt", "0011");
    array.replace(0, entry);

    QJsonObject params;
    params.insert("kind", ProfileStorage::kKindCredentials);
    params.insert("name", "users");
    params.insert("payload", array);

    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);
    EXPECT_TRUE(profiles().isEmpty());

    // A hex string the bytes do not round trip to - a character fromHex was lenient about.
    entry.insert("salt", QString::fromLatin1(
                             QByteArray(64, '\x01').toHex() + "zz"));
    array.replace(0, entry);
    params.insert("payload", array);
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);
    EXPECT_TRUE(profiles().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The verifier is checked against the group it claims to belong to: a value that is a valid hex
// string of a plausible size but is not a verifier (1 is excluded by SrpMath::verify_v) is
// refused, so a broken pair never reaches a host.
TEST_F(ProfileCommandsTest, VerifierThatIsNotAValidOneIsRefused)
{
    QJsonArray array = credentialsPayload();
    QJsonObject entry = array.first().toObject();
    entry.insert("verifier", "01");
    array.replace(0, entry);

    QJsonObject params;
    params.insert("kind", ProfileStorage::kKindCredentials);
    params.insert("name", "users");
    params.insert("payload", array);

    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);
    EXPECT_TRUE(profiles().isEmpty());

    // A group the router has no parameters for is refused as well.
    entry.insert("verifier", QString::fromLatin1(QByteArray(64, '\x02').toHex()));
    entry.insert("group", "12345");
    array.replace(0, entry);
    params.insert("payload", array);
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);
    EXPECT_TRUE(profiles().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The payload of a host config is a config: an object with a section the host reads. An empty
// object or an array would be applied as nothing at all.
TEST_F(ProfileCommandsTest, HostConfigPayloadMustCarryASection)
{
    QJsonObject params;
    params.insert("kind", ProfileStorage::kKindHostConfig);
    params.insert("name", "empty");

    params.insert("payload", QJsonObject{});
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);

    params.insert("payload", QJsonArray{});
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);

    params.insert("payload", "not a config at all");
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);

    // The kind decides, not the shape: a config payload under the credentials kind is refused too.
    params.insert("kind", ProfileStorage::kKindCredentials);
    params.insert("payload", configPayload());
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);

    EXPECT_TRUE(profiles().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The envelope apply_full_config accepts is unwrapped on the way in, so what is stored is the
// config itself and phase 2 can hand it over as it is.
TEST_F(ProfileCommandsTest, HostConfigEnvelopeIsUnwrapped)
{
    QJsonObject params;
    params.insert("kind", ProfileStorage::kKindHostConfig);
    params.insert("name", "envelope");
    params.insert("payload", QJsonObject{ { "config_json", configPayload() } });

    ASSERT_EQ(run(proto::router::kCommandProfileAdd, params).error_code, proto::router::kErrorOk);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_FALSE(QString::fromStdString(stored.constFirst().payload).contains("config_json"));
    EXPECT_TRUE(QString::fromStdString(stored.constFirst().payload).contains("tcp_port"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileCommandsTest, FlagsAreCheckedAgainstTheScope)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindHostConfig);
    add.insert("name", "cfg");
    add.insert("payload", configPayload());
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);
    ASSERT_EQ(profiles().size(), 1);

    const QString id = QString::fromStdString(profiles().constFirst().id);

    // A space has a default.
    QJsonObject space;
    space.insert("profile_id", id);
    space.insert("scope", ProfileStorage::kScopeSpace);
    space.insert("scope_id", "g1");
    space.insert("is_default", true);
    ASSERT_EQ(run(proto::router::kCommandProfileAssign, space).error_code, proto::router::kErrorOk);

    // A host has no default of its own.
    QJsonObject host;
    host.insert("profile_id", id);
    host.insert("scope", ProfileStorage::kScopeHost);
    host.insert("scope_id", "h1");
    host.insert("is_default", false);
    ASSERT_EQ(run(proto::router::kCommandProfileAssign, host).error_code, proto::router::kErrorOk);

    host.insert("is_default", true);
    EXPECT_EQ(run(proto::router::kCommandProfileAssign, host).error_code,
              proto::router::kErrorInvalidData);

    // A workspace assignment is a default by definition: without the flag it is refused, and
    // the default itself goes through and can be dropped.
    QJsonObject ws;
    ws.insert("profile_id", id);
    ws.insert("scope", ProfileStorage::kScopeWorkspace);
    ws.insert("scope_id", "w1");
    ws.insert("is_default", false);
    EXPECT_EQ(run(proto::router::kCommandProfileAssign, ws).error_code,
              proto::router::kErrorInvalidData);

    ws.insert("is_default", true);
    ASSERT_EQ(run(proto::router::kCommandProfileAssign, ws).error_code, proto::router::kErrorOk);

    QJsonObject ws_unassign;
    ws_unassign.insert("profile_id", id);
    ws_unassign.insert("scope", ProfileStorage::kScopeWorkspace);
    ws_unassign.insert("scope_id", "w1");
    EXPECT_EQ(run(proto::router::kCommandProfileUnassign, ws_unassign).error_code,
              proto::router::kErrorOk);

    // An unknown scope is refused, and so is an assignment of a profile that is not there.
    host.insert("scope", "rack");
    host.insert("is_default", false);
    EXPECT_EQ(run(proto::router::kCommandProfileAssign, host).error_code,
              proto::router::kErrorInvalidData);

    host.insert("profile_id", "missing");
    host.insert("scope", ProfileStorage::kScopeHost);
    EXPECT_EQ(run(proto::router::kCommandProfileAssign, host).error_code,
              proto::router::kErrorNotFound);
}

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileCommandsTest, ListCarriesProfilesAndAssignments)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindHostConfig);
    add.insert("name", "cfg");
    add.insert("payload", configPayload());
    const ProfileCommands::Result added =
        ProfileCommands::apply(storage_, proto::router::kCommandProfileAdd,
                               ClientAdmin::paramsWithInitiator(paramsOf(add), "real-admin-3"));
    ASSERT_EQ(added.error_code, proto::router::kErrorOk);

    QJsonObject assign;
    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    assign.insert("profile_id", QString::fromStdString(stored.constFirst().id));
    assign.insert("scope", ProfileStorage::kScopeSpace);
    assign.insert("scope_id", "g1");
    assign.insert("is_default", true);
    ASSERT_EQ(run(proto::router::kCommandProfileAssign, assign).error_code, proto::router::kErrorOk);

    // The list needs no params at all.
    const ProfileCommands::Result result =
        ProfileCommands::apply(storage_, proto::router::kCommandProfileList, std::string());
    ASSERT_EQ(result.error_code, proto::router::kErrorOk);

    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(result.result)).object();
    const QJsonArray stored_profiles = answer.value("profiles").toArray();
    const QJsonArray stored_assignments = answer.value("assignments").toArray();

    ASSERT_EQ(stored_profiles.size(), 1);
    EXPECT_EQ(stored_profiles.first().toObject().value("name").toString(), "cfg");
    EXPECT_EQ(stored_profiles.first().toObject().value("version").toInteger(), 1);
    EXPECT_EQ(stored_profiles.first().toObject().value("updated_by").toString(), "real-admin-3");

    ASSERT_EQ(stored_assignments.size(), 1);
    EXPECT_EQ(stored_assignments.first().toObject().value("scope").toString(), "space");
    EXPECT_EQ(stored_assignments.first().toObject().value("scope_id").toString(), "g1");
    EXPECT_TRUE(stored_assignments.first().toObject().value("is_default").toBool());
}

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileCommandsTest, ModifyWithAStaleVersionIsConflict)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindCredentials);
    add.insert("name", "users");
    add.insert("payload", credentialsPayload());
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const std::string id = profiles().constFirst().id;

    QJsonObject modify;
    modify.insert("id", QString::fromStdString(id));
    modify.insert("base_version", 1);
    modify.insert("payload", credentialsPayload());
    ASSERT_EQ(run(proto::router::kCommandProfileModify, modify).error_code, proto::router::kErrorOk);

    // The same base version again: the first change has already moved the version on.
    EXPECT_EQ(run(proto::router::kCommandProfileModify, modify).error_code,
              proto::router::kErrorConflict);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.constFirst().version, 2);

    // Neither a request without the version nor one without anything to write is accepted.
    QJsonObject no_version;
    no_version.insert("id", QString::fromStdString(id));
    no_version.insert("name", "users-2");
    EXPECT_EQ(run(proto::router::kCommandProfileModify, no_version).error_code,
              proto::router::kErrorInvalidRequest);

    QJsonObject nothing;
    nothing.insert("id", QString::fromStdString(id));
    nothing.insert("base_version", 2);
    EXPECT_EQ(run(proto::router::kCommandProfileModify, nothing).error_code,
              proto::router::kErrorInvalidRequest);
}

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileCommandsTest, DeleteAndUnassign)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindHostConfig);
    add.insert("name", "cfg");
    add.insert("payload", configPayload());
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const std::string id = profiles().constFirst().id;

    QJsonObject assign;
    assign.insert("profile_id", QString::fromStdString(id));
    assign.insert("scope", ProfileStorage::kScopeSpace);
    assign.insert("scope_id", "g1");
    assign.insert("is_default", true);
    ASSERT_EQ(run(proto::router::kCommandProfileAssign, assign).error_code, proto::router::kErrorOk);

    QJsonObject unassign;
    unassign.insert("profile_id", QString::fromStdString(id));
    unassign.insert("scope", ProfileStorage::kScopeSpace);
    unassign.insert("scope_id", "g1");
    EXPECT_EQ(run(proto::router::kCommandProfileUnassign, unassign).error_code,
              proto::router::kErrorOk);

    QJsonObject remove;
    remove.insert("id", QString::fromStdString(id));
    EXPECT_EQ(run(proto::router::kCommandProfileDelete, remove).error_code, proto::router::kErrorOk);
    EXPECT_TRUE(profiles().isEmpty());

    // Deleting it again says so instead of pretending it worked.
    EXPECT_EQ(run(proto::router::kCommandProfileDelete, remove).error_code,
              proto::router::kErrorNotFound);
}

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileCommandsTest, UnknownCommandAndBrokenParamsAreRefused)
{
    EXPECT_EQ(ProfileCommands::apply(storage_, "profile_dance", std::string()).error_code,
              proto::router::kErrorInvalidRequest);
    EXPECT_EQ(ProfileCommands::apply(storage_, proto::router::kCommandProfileList,
                                     "not json at all")
                  .error_code,
              proto::router::kErrorInvalidRequest);

    // An add of an unknown kind, and a name the router will not store.
    QJsonObject params;
    params.insert("kind", "everything");
    params.insert("name", "cfg");
    params.insert("payload", configPayload());
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);

    params.insert("kind", ProfileStorage::kKindHostConfig);
    params.insert("name", QString());
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, params).error_code,
              proto::router::kErrorInvalidData);

    EXPECT_TRUE(profiles().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// An empty list of users can never be applied - the host keeps at least one enabled user - so a
// profile carrying one is refused while it is made, and a modify cannot empty an existing one.
TEST_F(ProfileCommandsTest, EmptyCredentialsAreRefused)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindCredentials);
    add.insert("name", "users");
    add.insert("payload", QJsonArray());
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, add).error_code,
              proto::router::kErrorInvalidData);
    EXPECT_TRUE(profiles().isEmpty());

    // A real one goes in, and the empty list is refused as a change of it. The payload is made
    // once: the salt of a record is random, so a second call would build a different one.
    const QJsonArray payload = credentialsPayload();
    const std::string stored_payload =
        QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact)).toStdString();

    add.insert("payload", payload);
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);
    ASSERT_EQ(profiles().size(), 1);

    const std::string id = profiles().constFirst().id;

    QJsonObject modify;
    modify.insert("id", QString::fromStdString(id));
    modify.insert("base_version", 1);
    modify.insert("payload", QJsonArray());
    EXPECT_EQ(run(proto::router::kCommandProfileModify, modify).error_code,
              proto::router::kErrorInvalidData);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.constFirst().version, 1); // nothing was written
    EXPECT_EQ(stored.constFirst().payload, stored_payload);
}

//--------------------------------------------------------------------------------------------------
// The answer of "profile_list" carries the queue and the journal of the rollout, which is what
// the client shows as the state of the application.
TEST_F(ProfileCommandsTest, ListCarriesTheApplyStates)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindHostConfig);
    add.insert("name", "cfg");
    add.insert("payload", configPayload());
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const std::string id = profiles().constFirst().id;
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h2", id, 1), proto::router::kErrorOk);

    const ProfileCommands::Result result =
        ProfileCommands::apply(storage_, proto::router::kCommandProfileList, std::string());
    ASSERT_EQ(result.error_code, proto::router::kErrorOk);

    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(result.result)).object();
    const QJsonArray states = answer.value("apply").toArray();

    ASSERT_EQ(states.size(), 2);

    const QJsonObject applied = states.at(0).toObject();
    EXPECT_EQ(applied.value("host_id").toString(), "h1");
    EXPECT_EQ(applied.value("profile_id").toString(), QString::fromStdString(id));
    EXPECT_EQ(applied.value("version").toInteger(), 1);
    EXPECT_EQ(applied.value("state").toString(), "applied");
    EXPECT_EQ(applied.value("detail").toString(), "{}");
    EXPECT_GT(applied.value("last_attempt").toInteger(), 0);

    const QJsonObject pending = states.at(1).toObject();
    EXPECT_EQ(pending.value("host_id").toString(), "h2");
    EXPECT_EQ(pending.value("state").toString(), "pending");
    EXPECT_EQ(pending.value("last_attempt").toInteger(), 0);
}

//--------------------------------------------------------------------------------------------------
// A user name repeated inside one profile is refused while the profile is made - the list a
// host would take must not carry the same name twice.
TEST_F(ProfileCommandsTest, DuplicateNameInsideAProfileIsRefused)
{
    QJsonArray payload;
    payload.append(credentialsEntry("alice", "Password1234!"));
    payload.append(credentialsEntry("alice", "AnotherPass1!"));

    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindCredentials);
    add.insert("name", "users");
    add.insert("payload", payload);

    const ProfileCommands::Result result = run(proto::router::kCommandProfileAdd, add);
    EXPECT_EQ(result.error_code, proto::router::kErrorInvalidData);

    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(result.result)).object();
    EXPECT_TRUE(answer.value("error").toString().contains(QLatin1String("alice")));
    // The structured field rides along with the text, and there is no profile to name.
    EXPECT_EQ(answer.value("conflicting_user").toString(), "alice");
    EXPECT_FALSE(answer.contains("conflicting_profile"));
    EXPECT_TRUE(profiles().isEmpty());

    // An ordinary refusal carries neither field.
    QJsonObject bad;
    bad.insert("kind", "no_such_kind");
    bad.insert("name", "users");
    bad.insert("payload", payload);
    const ProfileCommands::Result refused_plain = run(proto::router::kCommandProfileAdd, bad);
    EXPECT_EQ(refused_plain.error_code, proto::router::kErrorInvalidData);
    const QJsonObject plain_answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(refused_plain.result)).object();
    EXPECT_FALSE(plain_answer.contains("conflicting_user"));
    EXPECT_FALSE(plain_answer.contains("conflicting_profile"));
}

//--------------------------------------------------------------------------------------------------
// A user name that another credentials profile already holds is refused on add and on modify,
// and the answer names the profile that holds it. The own names of a profile are not a
// conflict: changing the password of its own user goes through.
TEST_F(ProfileCommandsTest, NameOfAnotherProfileIsRefusedWithItsName)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindCredentials);
    add.insert("name", "office");
    add.insert("payload", credentialsPayload()); // alice
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const std::string office_id = profiles().constFirst().id;

    // The same name in a second profile, spelled with a capital letter even.
    QJsonArray taken;
    taken.append(credentialsEntry("Alice", "AnotherPass1!"));
    QJsonObject second;
    second.insert("kind", ProfileStorage::kKindCredentials);
    second.insert("name", "servers");
    second.insert("payload", taken);

    const ProfileCommands::Result refused = run(proto::router::kCommandProfileAdd, second);
    EXPECT_EQ(refused.error_code, proto::router::kErrorInvalidData);

    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(refused.result)).object();
    EXPECT_EQ(answer.value("conflicting_profile").toString(), "office");
    // The user as spelled in the refused payload ("Alice"), beside the profile that holds it.
    EXPECT_EQ(answer.value("conflicting_user").toString(), "Alice");
    EXPECT_TRUE(answer.value("error").toString().contains(QLatin1String("office")));
    EXPECT_EQ(profiles().size(), 1);

    // Its own user with a new password is no conflict - the rotation of phase 3 works.
    QJsonObject modify;
    modify.insert("id", QString::fromStdString(office_id));
    modify.insert("base_version", 1);
    QJsonArray rotated;
    rotated.append(credentialsEntry("alice", "NewPassword1234!"));
    modify.insert("payload", rotated);
    EXPECT_EQ(run(proto::router::kCommandProfileModify, modify).error_code,
              proto::router::kErrorOk);

    // And a second profile, once made with a name of its own, may not be modified onto a name
    // the first profile holds.
    QJsonObject third;
    third.insert("kind", ProfileStorage::kKindCredentials);
    third.insert("name", "servers");
    QJsonArray own;
    own.append(credentialsEntry("bob", "AnotherPass1!"));
    third.insert("payload", own);
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, third).error_code, proto::router::kErrorOk);

    std::string servers_id;
    for (const ProfileStorage::Profile& profile : profiles())
    {
        if (profile.name == "servers")
            servers_id = profile.id;
    }
    ASSERT_FALSE(servers_id.empty());

    QJsonObject steal;
    steal.insert("id", QString::fromStdString(servers_id));
    steal.insert("base_version", 1);
    QJsonArray stolen;
    stolen.append(credentialsEntry("alice", "AnotherPass1!"));
    steal.insert("payload", stolen);

    const ProfileCommands::Result refused_modify =
        run(proto::router::kCommandProfileModify, steal);
    EXPECT_EQ(refused_modify.error_code, proto::router::kErrorInvalidData);
    EXPECT_EQ(QJsonDocument::fromJson(QByteArray::fromStdString(refused_modify.result))
                  .object()
                  .value("conflicting_profile")
                  .toString(),
              "office");
    EXPECT_EQ(QJsonDocument::fromJson(QByteArray::fromStdString(refused_modify.result))
                  .object()
                  .value("conflicting_user")
                  .toString(),
              "alice");

    // The name of a profile that went away is free again.
    QJsonObject remove;
    remove.insert("id", QString::fromStdString(office_id));
    ASSERT_EQ(run(proto::router::kCommandProfileDelete, remove).error_code,
              proto::router::kErrorOk);

    QJsonObject reuse;
    reuse.insert("kind", ProfileStorage::kKindCredentials);
    reuse.insert("name", "branch");
    reuse.insert("payload", credentialsPayload());
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, reuse).error_code, proto::router::kErrorOk);
}

//--------------------------------------------------------------------------------------------------
// A disabled user is accepted as one: flags zero in, flags zero stored (the host keeps it
// disabled since the matching host change). Bits beyond ENABLED and a session mask outside the
// known bits are still refused - the rest of the validation did not move.
TEST_F(ProfileCommandsTest, DisabledUserIsAccepted)
{
    QJsonObject disabled_entry = credentialsEntry("alice", "Password1234!");
    disabled_entry.insert("flags", 0);

    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindCredentials);
    add.insert("name", "users");
    add.insert("payload", QJsonArray{ disabled_entry });
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    const QJsonArray payload =
        QJsonDocument::fromJson(QByteArray::fromStdString(stored.constFirst().payload)).array();
    ASSERT_EQ(payload.size(), 1);
    EXPECT_EQ(payload.first().toObject().value("flags").toInteger(), 0);

    ASSERT_EQ(run(proto::router::kCommandProfileDelete,
                QJsonObject{ { "id", QString::fromStdString(stored.constFirst().id) } })
                  .error_code,
              proto::router::kErrorOk);

    // Any flag bit besides ENABLED is refused as well.
    QJsonObject other_bits = credentialsEntry("alice", "Password1234!");
    other_bits.insert("flags", 3);
    add.insert("payload", QJsonArray{ other_bits });
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, add).error_code,
              proto::router::kErrorInvalidData);

    // A session mask beyond the known bits is refused with the user enabled, too.
    QJsonObject bad_mask = credentialsEntry("alice", "Password1234!");
    bad_mask.insert("sessions", 64);
    add.insert("payload", QJsonArray{ bad_mask });
    EXPECT_EQ(run(proto::router::kCommandProfileAdd, add).error_code,
              proto::router::kErrorInvalidData);
    EXPECT_TRUE(profiles().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The unlock password keys of a host_config profile go through the validation untouched: the
// router checks the sections, not the leaves - the host validates the pair itself.
TEST_F(ProfileCommandsTest, HostConfigWithUnlockPasswordKeysIsAccepted)
{
    QJsonObject database;
    database.insert("password_hash", QString(64, QLatin1Char('a')));
    database.insert("password_hash_salt", QString(512, QLatin1Char('b')));

    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindHostConfig);
    add.insert("name", "protected");
    add.insert("payload", QJsonObject{ { "database", database } });

    EXPECT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_TRUE(QString::fromStdString(stored.constFirst().payload)
                    .contains(QLatin1String("password_hash")));
}

//--------------------------------------------------------------------------------------------------
// Deleting a host_config profile through the command keeps the applied rows of the hosts that
// carry it: they become unapplications with the applied snapshot kept for the reset, while the
// row of a host that never received the profile goes with the profile.
TEST_F(ProfileCommandsTest, DeletingAHostConfigProfileKeepsTheAppliedRowsForReset)
{
    QJsonObject add;
    add.insert("kind", ProfileStorage::kKindHostConfig);
    add.insert("name", "cfg");
    add.insert("payload", configPayload());
    ASSERT_EQ(run(proto::router::kCommandProfileAdd, add).error_code, proto::router::kErrorOk);

    const std::string id = profiles().constFirst().id;
    const std::string snapshot = R"({"database":{"connect_confirmation":true}})";

    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "ok", ProfileStorage::kStatePending, snapshot),
              proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h2", id, 1), proto::router::kErrorOk);

    QJsonObject remove;
    remove.insert("id", QString::fromStdString(id));
    ASSERT_EQ(run(proto::router::kCommandProfileDelete, remove).error_code,
              proto::router::kErrorOk);

    QList<ProfileStorage::ApplyState> h1_rows;
    ASSERT_EQ(storage_.statesForHost("h1", &h1_rows), proto::router::kErrorOk);
    ASSERT_EQ(h1_rows.size(), 1);
    EXPECT_EQ(h1_rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(h1_rows.constFirst().detail, "[]");
    EXPECT_EQ(h1_rows.constFirst().applied_payload, snapshot);
    EXPECT_TRUE(h1_rows.constFirst().host_has_profile);

    QList<ProfileStorage::ApplyState> h2_rows;
    ASSERT_EQ(storage_.statesForHost("h2", &h2_rows), proto::router::kErrorOk);
    EXPECT_TRUE(h2_rows.isEmpty());
}

 //--------------------------------------------------------------------------------------------------
// The prune of the apply states of the hosts the router has deleted. The fixture keeps a database
// of its own with the hosts the router knows in it, beside a profile storage with the rows.
class ProfilePruneTest : public RouterTestBase
{
protected:
    void SetUp() override
    {
        RouterTestBase::SetUp();

        ASSERT_TRUE(profile_temp_.isValid());
        ASSERT_TRUE(profiles_.open(profile_temp_.path() + "/profiles.db3"));
    }

    // A profile in the storage, the way the command layer stores one.
    std::string addProfile(const char* name)
    {
        ProfileStorage::Profile profile;
        profile.kind = ProfileStorage::kKindHostConfig;
        profile.name = name;
        profile.payload = R"({"system":{"update_channel":"stable"}})";
        EXPECT_EQ(profiles_.add(&profile), proto::router::kErrorOk);
        return profile.id;
    }

    // The rows of one host, the queue and the journal together.
    QList<ProfileStorage::ApplyState> statesOf(const std::string& host_id)
    {
        QList<ProfileStorage::ApplyState> rows;
        EXPECT_EQ(profiles_.statesForHost(host_id, &rows), proto::router::kErrorOk);
        return rows;
    }

    QTemporaryDir profile_temp_;
    ProfileStorage profiles_;
};

 //--------------------------------------------------------------------------------------------------
// The prune takes the rows of the deleted hosts alone: every row of a host the router no longer
// knows goes - applied included - and the rows of a host that is still there stay, applied
// included. An id that parses but is nobody's and an id that is not an id at all are hosts the
// router does not know, so their rows go too. A second call finds nothing left to take.
TEST_F(ProfilePruneTest, PruneTakesTheRowsOfTheDeletedHostsAlone)
{
    const std::string cfg1 = addProfile("cfg1");
    const std::string cfg2 = addProfile("cfg2");

    const HostId live_host = addHost("hash-live");
    ASSERT_NE(live_host, kInvalidHostId);
    const std::string live = hostIdToString(live_host).toStdString();

    // The live host carries one profile and owes another.
    ASSERT_EQ(profiles_.enqueue(live, cfg1, 1), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(live, cfg1, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.enqueue(live, cfg2, 1), proto::router::kErrorOk);

    // A host the router does not know: an id that parses but is nobody's, with rows of both
    // kinds, and an id that is not one at all.
    ASSERT_EQ(profiles_.enqueue("987654321", cfg1, 1), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.enqueue("987654321", cfg2, 1), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied("987654321", cfg1, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.enqueue("not-a-host", cfg1, 1), proto::router::kErrorOk);

    ASSERT_EQ(statesOf(live).size(), 2);
    ASSERT_EQ(statesOf("987654321").size(), 2);
    ASSERT_EQ(statesOf("not-a-host").size(), 1);

    EXPECT_EQ(ProfileCommands::pruneDeletedHosts(db_, profiles_), 3);

    EXPECT_TRUE(statesOf("987654321").isEmpty());
    EXPECT_TRUE(statesOf("not-a-host").isEmpty());

    const QList<ProfileStorage::ApplyState> live_rows = statesOf(live);
    ASSERT_EQ(live_rows.size(), 2);

    // A second call: the rows that are left belong to hosts the router knows, so nothing goes.
    EXPECT_EQ(ProfileCommands::pruneDeletedHosts(db_, profiles_), 0);
    EXPECT_EQ(statesOf(live).size(), 2);
}

 //--------------------------------------------------------------------------------------------------
// A database that cannot be read is not a set of hosts that are gone: the prune stops where it
// stands and drops nothing.
TEST_F(ProfilePruneTest, PruneAbortsWhenTheHostsCannotBeChecked)
{
    const std::string cfg = addProfile("cfg");

    ASSERT_EQ(profiles_.enqueue("987654321", cfg, 1), proto::router::kErrorOk);

    Database broken; // not open: no host of it can be checked
    EXPECT_EQ(ProfileCommands::pruneDeletedHosts(broken, profiles_), 0);

    EXPECT_EQ(statesOf("987654321").size(), 1);
}

 //--------------------------------------------------------------------------------------------------
// A storage that cannot be read: the prune drops nothing - a read that fails is not a set of
// hosts that are gone, and the list request it serves stays intact.
TEST_F(ProfilePruneTest, PruneStaysOutWhenTheStatesCannotBeRead)
{
    ProfileStorage closed; // not open: the states cannot be read from it
    EXPECT_EQ(ProfileCommands::pruneDeletedHosts(db_, closed), 0);
}
