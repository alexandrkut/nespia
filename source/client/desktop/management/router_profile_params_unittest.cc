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
#include "base/crypto/password_hash.h"
#include "base/crypto/secure_string.h"
#include "base/crypto/srp_math.h"
#include "base/peer/user.h"
#include "client/config.h"
#include "common/desktop/password_edit.h"
#include "proto/peer.h"
#include "proto/router_constants.h"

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

//--------------------------------------------------------------------------------------------------
// The section reads every profile with the author and the time of its last edit, and the payload
// parsed out of the string the router stores it as.
TEST(RouterProfileParamsTest, EveryProfileCarriesItsKindAndAuthor)
{
    QJsonArray list;
    list.append(QJsonObject{ { "id", "1" },
                             { "kind", "credentials" },
                             { "name", "office" },
                             { "version", 3 },
                             { "updated_by", "root" },
                             { "updated_at", 1734000000 },
                             { "payload", QString::fromUtf8(
                                 QJsonDocument(credentialsPayload()).toJson(
                                     QJsonDocument::Compact)) } });

    const QJsonArray all = RouterProfileParams::profilesOf(QJsonValue(list));
    ASSERT_EQ(all.size(), 1);

    const QJsonObject profile = all.first().toObject();
    EXPECT_EQ(profile.value("kind").toString(), "credentials");
    EXPECT_EQ(profile.value("updated_by").toString(), "root");
    EXPECT_EQ(profile.value("updated_at").toInteger(), 1734000000);
    EXPECT_TRUE(profile.value("payload").isArray());

    // None of it is an array gives nothing, and the kind filter goes through the same reader.
    EXPECT_TRUE(RouterProfileParams::profilesOf(QJsonValue(QJsonObject())).isEmpty());
    EXPECT_EQ(RouterProfileParams::profilesOfKind(QJsonValue(list), "credentials").size(), 1);
}

//--------------------------------------------------------------------------------------------------
// The assignments and the application journal parse out of the answer of profile_list, with the
// flags read as booleans and rows that are not objects skipped.
TEST(RouterProfileParamsTest, AssignmentsAndApplyStatesAreReadFromTheList)
{
    QJsonArray assignments;
    assignments.append(QJsonObject{ { "profile_id", "p1" },
                                    { "scope", "space" },
                                    { "scope_id", "10" },
                                    { "is_default", true } });
    assignments.append(QJsonObject{ { "profile_id", "p1" },
                                    { "scope", "host" },
                                    { "scope_id", "42" },
                                    { "is_default", false } });
    assignments.append(QJsonValue(QString("not an assignment")));

    QJsonArray apply;
    apply.append(QJsonObject{ { "host_id", "42" },
                              { "profile_id", "p1" },
                              { "version", 2 },
                              { "state", "error" },
                              { "last_attempt", 1734000100 },
                              { "detail", "invalid_data {...}" } });

    QJsonObject root;
    root.insert("assignments", assignments);
    root.insert("apply", apply);

    const QJsonArray parsed_assignments = RouterProfileParams::assignmentsOf(root);
    ASSERT_EQ(parsed_assignments.size(), 2);
    EXPECT_TRUE(parsed_assignments.at(0).toObject().value("is_default").toBool());
    EXPECT_FALSE(parsed_assignments.at(0).toObject().contains("excluded"));

    const QJsonArray parsed_apply = RouterProfileParams::applyStatesOf(root);
    ASSERT_EQ(parsed_apply.size(), 1);
    EXPECT_EQ(parsed_apply.at(0).toObject().value("state").toString(), "error");
    EXPECT_EQ(parsed_apply.at(0).toObject().value("version").toInteger(), 2);
    EXPECT_EQ(parsed_apply.at(0).toObject().value("last_attempt").toInteger(), 1734000100);

    // An answer without the arrays gives empty lists, not a crash.
    EXPECT_TRUE(RouterProfileParams::assignmentsOf(QJsonObject()).isEmpty());
    EXPECT_TRUE(RouterProfileParams::applyStatesOf(QJsonObject()).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The tree of the section maps to the params of profile_assign: a folder checked is the default
// of the space, a host checked is an explicit assignment - and the reading back of a row says
// which of the two it is.
TEST(RouterProfileParamsTest, AssignmentParamsMapTheTreePlaces)
{
    const QJsonObject folder_default =
        RouterProfileParams::assignParams("p1", "space", "10", true);
    EXPECT_EQ(folder_default.value("profile_id").toString(), "p1");
    EXPECT_EQ(folder_default.value("scope").toString(), "space");
    EXPECT_EQ(folder_default.value("scope_id").toString(), "10");
    EXPECT_TRUE(folder_default.value("is_default").toBool());

    const QJsonObject host_explicit =
        RouterProfileParams::assignParams("p1", "host", "42", false);
    EXPECT_EQ(host_explicit.value("scope").toString(), "host");
    EXPECT_FALSE(host_explicit.value("is_default").toBool());

    const QJsonObject unassign = RouterProfileParams::unassignParams("p1", "host", "42");
    EXPECT_EQ(unassign.keys().size(), 3);
    EXPECT_EQ(unassign.value("scope_id").toString(), "42");

    QJsonArray assignments;
    assignments.append(folder_default);
    assignments.append(host_explicit);

    EXPECT_EQ(RouterProfileParams::assignmentKind(assignments, "p1", "space", "10"),
              RouterProfileParams::AssignmentKind::SPACE);
    EXPECT_EQ(RouterProfileParams::assignmentKind(assignments, "p1", "host", "42"),
              RouterProfileParams::AssignmentKind::HOST);
    EXPECT_EQ(RouterProfileParams::assignmentKind(assignments, "p1", "host", "43"),
              RouterProfileParams::AssignmentKind::NONE);
    EXPECT_EQ(RouterProfileParams::assignmentKind(assignments, "p2", "space", "10"),
              RouterProfileParams::AssignmentKind::NONE);

    // A workspace default reads as its own kind - the checkbox of the workspace node.
    const QJsonObject workspace_default =
        RouterProfileParams::assignParams("p1", "workspace", "7", true);
    EXPECT_EQ(workspace_default.value("scope").toString(), "workspace");
    EXPECT_EQ(workspace_default.value("scope_id").toString(), "7");
    EXPECT_TRUE(workspace_default.value("is_default").toBool());

    QJsonArray workspace_assignments;
    workspace_assignments.append(workspace_default);
    EXPECT_EQ(RouterProfileParams::assignmentKind(workspace_assignments, "p1", "workspace", "7"),
              RouterProfileParams::AssignmentKind::WORKSPACE);
    EXPECT_EQ(RouterProfileParams::assignmentKind(workspace_assignments, "p1", "workspace", "8"),
              RouterProfileParams::AssignmentKind::NONE);
    // The same row read at another scope is nothing: scope "space" is a folder, not a workspace.
    EXPECT_EQ(RouterProfileParams::assignmentKind(workspace_assignments, "p1", "space", "7"),
              RouterProfileParams::AssignmentKind::NONE);
}

//--------------------------------------------------------------------------------------------------
// The snapshot of the users of a host: the enabled users with the pair the host reported, in the
// shape of add_user and with the entry id left behind.
TEST(RouterProfileParamsTest, SnapshotTakesTheEnabledUsersWithTheirPairs)
{
    const QJsonArray exported = RouterProfileParams::usersFromRecords(
        { makeRecord("alice", "Password1234!"), makeRecord("bob", "AnotherPass1!") });
    ASSERT_EQ(exported.size(), 2);

    QJsonArray host_users;
    for (int i = 0; i < exported.size(); ++i)
    {
        QJsonObject user = exported.at(i).toObject();
        user.insert("entry_id", i + 1);
        host_users.append(user);
    }

    // A disabled user of the host goes into the snapshot disabled, as the host holds it.
    QJsonObject disabled = exported.at(0).toObject();
    disabled.insert("name", "carol");
    disabled.insert("flags", 0);
    host_users.append(disabled);

    const QJsonArray snapshot = RouterProfileParams::usersFromHostUsers(QJsonValue(host_users));
    ASSERT_EQ(snapshot.size(), 3);

    EXPECT_EQ(snapshot.at(0).toObject().value("name").toString(), "alice");
    EXPECT_TRUE(pairIsValid(snapshot.at(0).toObject()));
    EXPECT_EQ(snapshot.at(0).toObject().value("flags").toInteger(), User::ENABLED);
    EXPECT_FALSE(snapshot.at(0).toObject().contains("entry_id"));
    EXPECT_EQ(snapshot.at(2).toObject().value("name").toString(), "carol");
    EXPECT_EQ(snapshot.at(2).toObject().value("flags").toInteger(), 0);

    // A host that does not report the pair - an old build - refuses the whole snapshot rather
    // than quietly leaving a user out of it.
    QJsonArray without_pairs;
    for (const QJsonValue& value : exported)
    {
        QJsonObject user = value.toObject();
        user.remove("salt");
        user.remove("verifier");
        without_pairs.append(user);
    }

    EXPECT_TRUE(RouterProfileParams::usersFromHostUsers(QJsonValue(without_pairs)).isEmpty());

    EXPECT_TRUE(RouterProfileParams::usersFromHostUsers(QJsonValue(QJsonObject())).isEmpty());
    EXPECT_TRUE(RouterProfileParams::usersFromHostUsers(QJsonValue(QJsonArray())).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The params of profile_modify carry the version the edit was built on, and a conflict - the
// answer to a stale version - is the one error said in words.
TEST(RouterProfileParamsTest, ModifyParamsCarryTheBaseVersionAndConflictsAreSaid)
{
    const QJsonObject params =
        RouterProfileParams::modifyParams("p1", 3, "office", credentialsPayload());

    EXPECT_EQ(params.value("id").toString(), "p1");
    EXPECT_EQ(params.value("base_version").toInteger(), 3);
    EXPECT_EQ(params.value("name").toString(), "office");
    EXPECT_TRUE(params.value("payload").isArray());

    EXPECT_FALSE(RouterProfileParams::profileErrorText(proto::router::kErrorConflict).isEmpty());
    EXPECT_FALSE(
        RouterProfileParams::profileErrorText(proto::router::kErrorAlreadyExists).isEmpty());
    EXPECT_FALSE(RouterProfileParams::profileErrorText(proto::router::kErrorNotFound).isEmpty());
    EXPECT_FALSE(
        RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData).isEmpty());

    // Any other code is shown by the caller as itself.
    EXPECT_TRUE(RouterProfileParams::profileErrorText(proto::router::kErrorInternalError)
                    .isEmpty());
    EXPECT_TRUE(RouterProfileParams::profileErrorText(proto::router::kErrorOk).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// An answer that carries its own text - the refused user name, with the profile that holds it -
// is shown as the router wrote it; without the text the code reading is the fallback.
TEST(RouterProfileParamsTest, ResultErrorTextComesFromTheAnswer)
{
    const QString result = QStringLiteral(
        R"({"error":"The user name \"alice\" is already used in the host profile \"office\".","conflicting_profile":"office"})");

    EXPECT_EQ(RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData, result),
              QStringLiteral("The user name \"alice\" is already used in the host profile "
                             "\"office\"."));

    EXPECT_EQ(RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData,
                                                    QStringLiteral("{}")),
              QStringLiteral("The router refused the data."));
    EXPECT_EQ(RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData, QString()),
              QStringLiteral("The router refused the data."));
}

//--------------------------------------------------------------------------------------------------
// The structured fields of a uniqueness refusal build the sentence on the client - from the
// translatable source string, with the user's and the profile's names substituted - instead of
// showing the router's English text. A conflicting user alone is the name twice in the profile.
TEST(RouterProfileParamsTest, ConflictingUserFieldsBuildTheLocalizedText)
{
    const QString taken_elsewhere = QStringLiteral(
        R"({"error":"server wording","conflicting_user":"alice","conflicting_profile":"office"})");

    EXPECT_EQ(RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData,
                                                     taken_elsewhere),
              QStringLiteral("The user name \"alice\" is already used in the host profile "
                             "\"office\"."));

    const QString twice = QStringLiteral(
        R"({"error":"server wording","conflicting_user":"bob"})");

    EXPECT_EQ(RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData, twice),
              QStringLiteral("The user name \"bob\" appears twice in the profile."));

    // No fields at all: the server text stands, as before.
    const QString plain = QStringLiteral(R"({"error":"The router refused the data."})");
    EXPECT_EQ(RouterProfileParams::profileErrorText(proto::router::kErrorInvalidData, plain),
              QStringLiteral("The router refused the data."));
}

//--------------------------------------------------------------------------------------------------
// The names taken by other credentials profiles: the early check of the add-user dialog reads
// the same map, case-insensitively, with the profile being edited excluded.
TEST(RouterProfileParamsTest, TakenNamesComeFromOtherCredentialsProfiles)
{
    const QJsonArray credentials_payload = credentialsPayload(); // alice

    QJsonArray profiles;
    profiles.append(QJsonObject{ { "id", "p1" },
                                 { "kind", "credentials" },
                                 { "name", "office" },
                                 { "payload", credentials_payload } });
    profiles.append(QJsonObject{ { "id", "p2" },
                                 { "kind", "host_config" },
                                 { "name", "servers" },
                                 { "payload", QJsonObject() } });

    EXPECT_EQ(RouterProfileParams::conflictingProfileNameForUser(profiles, "alice", ""),
              "office");
    EXPECT_EQ(RouterProfileParams::conflictingProfileNameForUser(profiles, "ALICE", ""),
              "office");
    EXPECT_EQ(RouterProfileParams::conflictingProfileNameForUser(profiles, "bob", ""), "");

    // The profile being edited does not count against itself.
    EXPECT_EQ(RouterProfileParams::conflictingProfileNameForUser(profiles, "alice", "p1"), "");

    const QHash<QString, QString> taken =
        RouterProfileParams::takenUserNames(profiles, "");
    EXPECT_EQ(taken.value("alice"), "office");
    EXPECT_FALSE(taken.contains("bob"));

    EXPECT_TRUE(RouterProfileParams::takenUserNames(QJsonArray(), "").isEmpty());
    EXPECT_EQ(RouterProfileParams::conflictingProfileNameForUser(QJsonArray(), "alice", ""),
              "");
}

//--------------------------------------------------------------------------------------------------
// The session mask as letters: every known bit in its order, combinations, and the empty mask
// that shows no brackets in a user list.
TEST(RouterProfileParamsTest, SessionLettersCoverEveryBit)
{
    EXPECT_EQ(RouterProfileParams::sessionsToString(0), "");
    EXPECT_EQ(RouterProfileParams::sessionsToString(1), "D");
    EXPECT_EQ(RouterProfileParams::sessionsToString(4), "F");
    EXPECT_EQ(RouterProfileParams::sessionsToString(8), "I");
    EXPECT_EQ(RouterProfileParams::sessionsToString(16), "C");
    EXPECT_EQ(RouterProfileParams::sessionsToString(32), "T");
    EXPECT_EQ(RouterProfileParams::sessionsToString(63), "D,F,I,C,T");
    EXPECT_EQ(RouterProfileParams::sessionsToString(1 | 16 | 32), "D,C,T");

    EXPECT_EQ(RouterProfileParams::userListLabel(QJsonObject{ { "name", "alice" },
                                                              { "sessions", 25 },
                                                              { "flags", User::ENABLED } }),
              "alice (D,I,C)");
    EXPECT_EQ(RouterProfileParams::userListLabel(QJsonObject{ { "name", "alice" },
                                                              { "sessions", 0 },
                                                              { "flags", User::ENABLED } }),
              "alice");
    EXPECT_EQ(RouterProfileParams::userListLabel(QJsonObject{ { "name", "alice" },
                                                              { "flags", User::ENABLED } }),
              "alice");

    // A disabled user is visibly marked in the list; a missing flags field carries no ENABLED bit.
    EXPECT_EQ(RouterProfileParams::userListLabel(QJsonObject{ { "name", "alice" },
                                                              { "sessions", 25 },
                                                              { "flags", 0 } }),
              "alice (D,I,C) (disabled)");
    EXPECT_EQ(RouterProfileParams::userListLabel(QJsonObject{ { "name", "alice" },
                                                              { "sessions", 0 },
                                                              { "flags", 0 } }),
              "alice (disabled)");
    EXPECT_EQ(RouterProfileParams::userListLabel(QJsonObject{ { "name", "alice" } }),
              "alice (disabled)");
}

//--------------------------------------------------------------------------------------------------
// The flat settings of the form build the two sections of the payload - only the keys present,
// the interval converted from seconds to the milliseconds the host stores - and read back the
// same way. The settings the form does not offer never appear, even when handed in.
TEST(RouterProfileParamsTest, FormSettingsBuildAndReadThePayload)
{
    QJsonObject settings;
    settings.insert("update_channel", "beta");
    settings.insert("update_check_frequency", 30);
    settings.insert("auto_update_enabled", true);
    settings.insert("one_time_password", true);
    settings.insert("one_time_password_expire", 3600000);
    settings.insert("auto_confirmation_interval", 45);
    settings.insert("application_shutdown_disabled", true);
    settings.insert("preferred_video_capturer", 2);

    const QJsonObject payload = RouterProfileParams::hostConfigFromSettings(settings);

    const QJsonObject system = payload.value("system").toObject();
    EXPECT_EQ(system.value("update_channel").toString(), "beta");
    EXPECT_EQ(system.value("update_check_frequency").toInteger(), 30);
    EXPECT_TRUE(system.value("auto_update_enabled").toBool());
    EXPECT_FALSE(system.contains("update_server"));
    EXPECT_TRUE(system.value("application_shutdown_disabled").toBool());
    EXPECT_FALSE(system.contains("preferred_video_capturer"));

    const QJsonObject database = payload.value("database").toObject();
    EXPECT_TRUE(database.value("one_time_password").toBool());
    EXPECT_EQ(database.value("one_time_password_expire").toInteger(), 3600000);
    EXPECT_EQ(database.value("auto_confirmation_interval").toInteger(), 45000);
    EXPECT_FALSE(database.contains("one_time_password_length"));

    QJsonObject read_back;
    ASSERT_TRUE(RouterProfileParams::hostConfigToSettings(payload, &read_back));
    EXPECT_EQ(read_back.value("auto_confirmation_interval").toInteger(), 45);
    EXPECT_EQ(read_back.value("update_channel").toString(), "beta");
    EXPECT_TRUE(read_back.value("application_shutdown_disabled").toBool());

    // Nothing checked - nothing to send; and no section of the payload is invented.
    EXPECT_TRUE(RouterProfileParams::hostConfigFromSettings(QJsonObject()).isEmpty());

    QJsonObject only_system;
    only_system.insert("update_server", "https://example.invalid");
    const QJsonObject system_payload = RouterProfileParams::hostConfigFromSettings(only_system);
    EXPECT_TRUE(system_payload.contains("system"));
    EXPECT_FALSE(system_payload.contains("database"));

    EXPECT_FALSE(RouterProfileParams::hostConfigToSettings(
        QJsonObject{ { "other", 1 } }, &read_back));
}

//--------------------------------------------------------------------------------------------------
// The two profile columns of the assignments tree: a folder names its defaults, a host names
// what it takes explicitly, each split by kind.
TEST(RouterProfileParamsTest, AssignmentNamesSplitByKind)
{
    const QJsonArray profiles = {
        QJsonObject{ { "id", "cred-a" }, { "kind", "credentials" }, { "name", "office" } },
        QJsonObject{ { "id", "cred-b" }, { "kind", "credentials" }, { "name", "branch" } },
        QJsonObject{ { "id", "cfg-a" }, { "kind", "host_config" }, { "name", "servers" } }
    };

    const QJsonArray assignments = {
        QJsonObject{ { "profile_id", "cred-a" },
                     { "scope", "host" },
                     { "scope_id", "42" },
                     { "is_default", false } },
        QJsonObject{ { "profile_id", "cfg-a" },
                     { "scope", "host" },
                     { "scope_id", "42" },
                     { "is_default", false } },
        QJsonObject{ { "profile_id", "cred-b" },
                     { "scope", "space" },
                     { "scope_id", "g1" },
                     { "is_default", false } },
        QJsonObject{ { "profile_id", "cred-a" },
                     { "scope", "space" },
                     { "scope_id", "g1" },
                     { "is_default", true } }
    };

    const auto host_credentials = RouterProfileParams::assignmentNamesForPlace(
        assignments, profiles, "host", "42", "credentials");
    EXPECT_EQ(host_credentials.assigned, QStringList{ "office" });

    const auto host_settings = RouterProfileParams::assignmentNamesForPlace(
        assignments, profiles, "host", "42", "host_config");
    EXPECT_EQ(host_settings.assigned, QStringList{ "servers" });

    // Of a folder only its defaults stand in the columns.
    const auto folder_credentials = RouterProfileParams::assignmentNamesForPlace(
        assignments, profiles, "space", "g1", "credentials");
    EXPECT_EQ(folder_credentials.assigned, QStringList{ "office" });

    // A workspace default reads as its own kind - the column of the workspace node.
    const QJsonArray workspace_assignments = {
        QJsonObject{ { "profile_id", "cred-a" },
                     { "scope", "workspace" },
                     { "scope_id", "w1" },
                     { "is_default", true } },
        QJsonObject{ { "profile_id", "cfg-a" },
                     { "scope", "workspace" },
                     { "scope_id", "w1" },
                     { "is_default", true } }
    };

    const auto workspace_credentials = RouterProfileParams::assignmentNamesForPlace(
        workspace_assignments, profiles, "workspace", "w1", "credentials");
    EXPECT_EQ(workspace_credentials.assigned, QStringList{ "office" });

    const auto workspace_settings = RouterProfileParams::assignmentNamesForPlace(
        workspace_assignments, profiles, "workspace", "w1", "host_config");
    EXPECT_EQ(workspace_settings.assigned, QStringList{ "servers" });

    // Another workspace, and the folder of the same numeric id, have no defaults of their own.
    const auto other_workspace = RouterProfileParams::assignmentNamesForPlace(
        workspace_assignments, profiles, "workspace", "w2", "credentials");
    EXPECT_TRUE(other_workspace.assigned.isEmpty());
}

namespace {

// A profile record the resolution reads: an id, a kind and a name.
QJsonObject profileRecord(const char* id, const char* kind, const char* name)
{
    QJsonObject profile;
    profile.insert("id", id);
    profile.insert("kind", kind);
    profile.insert("name", name);
    return profile;
}

// An assignment row the way the router keeps one.
QJsonObject assignmentRow(const char* profile_id, const char* scope, const QString& scope_id,
                          bool is_default)
{
    QJsonObject row;
    row.insert("profile_id", profile_id);
    row.insert("scope", scope);
    row.insert("scope_id", scope_id);
    row.insert("is_default", is_default);
    return row;
}

RouterGroup makeGroup(qint64 entry_id, qint64 workspace_id, qint64 parent_id, const char* name)
{
    RouterGroup group;
    group.entry_id = entry_id;
    group.workspace_id = workspace_id;
    group.parent_id = parent_id;
    group.name = name;
    return group;
}

// The names of the profiles in effect, in order, with the "*" of an inherited one - the shape
// the column of the tree draws.
QStringList drawnNames(const QList<RouterProfileParams::EffectiveProfile>& in_effect)
{
    QStringList names;
    for (const RouterProfileParams::EffectiveProfile& entry : in_effect)
        names.append(entry.own ? entry.profile_name : QStringLiteral("*") + entry.profile_name);
    return names;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// The resolution the columns stand on, in the order the router builds it: the assignments of
// the place itself, then the folder chain nearest first, then the workspaces - a profile
// already taken not repeated, every step in the ascending order of the profile id.
TEST(RouterProfileParamsTest, EffectiveProfilesFollowTheResolveOrder)
{
    const QJsonArray profiles = {
        profileRecord("cred-a", "credentials", "office"),
        profileRecord("cred-b", "credentials", "branch"),
        profileRecord("cred-c", "credentials", "field"),
        profileRecord("cfg-a", "host_config", "servers")
    };

    const QJsonArray assignments = {
        // The explicit assignment of the host comes before every folder.
        assignmentRow("cred-b", "host", "42", false),
        // The nearest folder first, then its parent.
        assignmentRow("cred-a", "space", "g2", true),
        assignmentRow("cred-c", "space", "g1", true),
        // The workspace last - and its office is already taken, so it is not repeated.
        assignmentRow("cred-a", "workspace", "w1", true),
        assignmentRow("cfg-a", "workspace", "w1", true)
    };

    const QList<RouterProfileParams::EffectiveProfile> in_effect =
        RouterProfileParams::effectiveProfiles(assignments, profiles, "host", "42",
                                               { "g2", "g1" }, { "w1" }, "credentials");

    EXPECT_EQ(drawnNames(in_effect), QStringList({ "branch", "*office", "*field" }));

    ASSERT_EQ(in_effect.size(), 3);
    EXPECT_TRUE(in_effect.at(0).own);
    EXPECT_EQ(in_effect.at(0).profile_id, QStringLiteral("cred-b"));
    EXPECT_FALSE(in_effect.at(1).own);
    EXPECT_EQ(in_effect.at(1).source_scope, QStringLiteral("space"));
    EXPECT_EQ(in_effect.at(1).source_id, QStringLiteral("g2"));
    EXPECT_EQ(in_effect.at(2).source_scope, QStringLiteral("space"));
    EXPECT_EQ(in_effect.at(2).source_id, QStringLiteral("g1"));

    // The settings column of the same host: nothing explicit, only what the workspace carries.
    const QList<RouterProfileParams::EffectiveProfile> settings =
        RouterProfileParams::effectiveProfiles(assignments, profiles, "host", "42",
                                               { "g2", "g1" }, { "w1" }, "host_config");

    ASSERT_EQ(settings.size(), 1);
    EXPECT_FALSE(settings.at(0).own);
    EXPECT_EQ(settings.at(0).profile_name, QStringLiteral("servers"));
    EXPECT_EQ(settings.at(0).source_scope, QStringLiteral("workspace"));
    EXPECT_EQ(settings.at(0).source_id, QStringLiteral("w1"));
}

//--------------------------------------------------------------------------------------------------
// The refusal the inheritance flags bring in: a host that turned the inheritance of a
// workspace off takes only its explicit assignments, and one without a choice that overrides
// the folders - auto, or the legacy "enabled" which reads as the default inheritance now - is
// stopped by a disabled folder of its chain: the mirror of the rule the router's resolve
// follows.
TEST(RouterProfileParamsTest, TheInheritanceFlagsDecideWhatDefaultsAreTaken)
{
    const QList<RouterGroup> groups = {
        makeGroup(11, 1, 0, "root"),
        makeGroup(12, 1, 11, "leaf")
    };
    RouterGroup disabled = makeGroup(12, 1, 11, "leaf");
    disabled.inheritance = 2;

    const QJsonArray profiles = {
        profileRecord("cred-a", "credentials", "office"),
        profileRecord("cred-b", "credentials", "branch"),
        profileRecord("cred-c", "credentials", "own")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-a", "space", "12", true),
        assignmentRow("cred-a", "workspace", "1", true),
        assignmentRow("cred-b", "workspace", "1", true),
        assignmentRow("cred-c", "host", "42", false)
    };

    // The host turned the inheritance of the workspace off: its folder chain is refused with
    // the workspace, and only the explicit assignment is left.
    RouterHost off;
    off.host_id = 42;
    off.memberships.append(QPair<qint64, qint64>(1, 12));
    off.workspace_inheritance.insert(1, 2);

    const QSet<QString> refused_off =
        RouterProfileParams::refusedDefaultPlaces(groups, off);
    EXPECT_TRUE(refused_off.contains(QStringLiteral("workspace:1")));
    EXPECT_TRUE(refused_off.contains(QStringLiteral("11")));
    EXPECT_TRUE(refused_off.contains(QStringLiteral("12")));

    // The defaults are refused; the explicit assignment of the host is never refused.
    const QList<RouterProfileParams::EffectiveProfile> refused_result =
        RouterProfileParams::effectiveProfiles(assignments, profiles, "host", "42",
                                               { "12" }, { "1" }, "credentials", refused_off);
    ASSERT_EQ(refused_result.size(), 1);
    EXPECT_TRUE(refused_result.constFirst().own);
    EXPECT_EQ(refused_result.constFirst().profile_name, QStringLiteral("own"));

    // The legacy "enabled" reads as auto now: the host is cut at the disabled folder of its
    // chain exactly like the auto one - the workspace and the folder over the cut are
    // refused, the default of the cut folder keeps coming.
    RouterHost on = off;
    on.workspace_inheritance.insert(1, 1);
    const QSet<QString> refused_on =
        RouterProfileParams::refusedDefaultPlaces(
            QList<RouterGroup>{ makeGroup(11, 1, 0, "root"), disabled }, on);
    EXPECT_EQ(refused_on, (QSet<QString>{ QStringLiteral("workspace:1"),
                                          QStringLiteral("11") }));
    EXPECT_EQ(drawnNames(RouterProfileParams::effectiveProfiles(
                  assignments, profiles, "host", "42", { "12" }, { "1" }, "credentials",
                  refused_on)),
              QStringList({ "own", "*office" }));

    // The host without a choice of its own is cut at the disabled folder of its chain: the
    // workspace above the cut is refused, the folder at the cut is not - its own default
    // profile keeps coming down to its hosts, which is the rule the router works out in
    // ProfileReconcile::noDefaultPlaces and this mirrors. The root folder over the cut goes
    // with the workspace.
    RouterHost automatic = off;
    automatic.workspace_inheritance.insert(1, 0);
    const QSet<QString> refused_auto = RouterProfileParams::refusedDefaultPlaces(
        QList<RouterGroup>{ makeGroup(11, 1, 0, "root"), disabled }, automatic);
    EXPECT_EQ(refused_auto, (QSet<QString>{ QStringLiteral("workspace:1"),
                                            QStringLiteral("11") }));

    // The folder default of the cut folder reaches the host, the workspace default does not,
    // and the explicit assignment is never refused.
    EXPECT_EQ(drawnNames(RouterProfileParams::effectiveProfiles(
                  assignments, profiles, "host", "42", { "12" }, { "1" }, "credentials",
                  refused_auto)),
              QStringList({ "own", "*office" }));

    // The same host under an enabled folder takes everything inherited.
    const QSet<QString> nothing_refused = RouterProfileParams::refusedDefaultPlaces(
        groups, automatic);
    EXPECT_TRUE(nothing_refused.isEmpty());
    EXPECT_EQ(drawnNames(RouterProfileParams::effectiveProfiles(
                  assignments, profiles, "host", "42", { "12" }, { "1" }, "credentials",
                  nothing_refused)),
              QStringList({ "own", "*office", "*branch" }));
}

//--------------------------------------------------------------------------------------------------
// The ids of the two tables are counted separately and can come out equal: a folder and a
// workspace with the same number. The refusal marks the workspace with a prefix and the folders
// bare, so the refusal of a workspace does not take the folder of the same number with it -
// the two are refused for their own reasons, and the folder keeps its defaults unless its own
// flag or the cut above it says otherwise.
TEST(RouterProfileParamsTest, AFolderAndAWorkspaceOfTheSameIdAreRefusedApart)
{
    // The folder 5 of the workspace 6: the same number the host's first membership carries as
    // its workspace.
    const QList<RouterGroup> groups = { makeGroup(5, 6, 0, "five") };

    // The host in the root of the workspace 5 with its flag off - the workspace is refused, no
    // folder of its chain with it, it sits at the root - and in the folder 5 of the workspace
    // 6 with no choice of its own.
    RouterHost host;
    host.host_id = 42;
    host.memberships.append(QPair<qint64, qint64>(5, 0));
    host.memberships.append(QPair<qint64, qint64>(6, 5));
    host.workspace_inheritance.insert(5, 2);

    const QSet<QString> refused = RouterProfileParams::refusedDefaultPlaces(groups, host);
    EXPECT_TRUE(refused.contains(QStringLiteral("workspace:5")));
    EXPECT_FALSE(refused.contains(QStringLiteral("5")));

    // The folder default of the folder 5 reaches the host through its second membership: the
    // refusal of the workspace did not take the folder of the same number with it.
    const QJsonArray profiles = { profileRecord("cred-a", "credentials", "office") };
    const QJsonArray assignments = { assignmentRow("cred-a", "space", "5", true) };

    EXPECT_EQ(drawnNames(RouterProfileParams::effectiveProfiles(
                  assignments, profiles, "host", "42", { "5" }, { "5", "6" }, "credentials",
                  refused)),
              QStringList({ "*office" }));
}

//--------------------------------------------------------------------------------------------------
// The nearest disabled folder of the chain is the cut point: it keeps its own defaults
// flowing and takes everything over it - the other disabled folders included - with the
// workspace. Enabling the nearest one hands the cut to the next disabled folder up.
TEST(RouterProfileParamsTest, TheNearestDisabledFolderCutsTheChain)
{
    RouterGroup root = makeGroup(11, 1, 0, "root");
    RouterGroup middle = makeGroup(12, 1, 11, "middle");
    RouterGroup leaf = makeGroup(13, 1, 12, "leaf");

    RouterHost host;
    host.host_id = 42;
    host.memberships.append(QPair<qint64, qint64>(1, 13));

    const auto refused_with = [&host](const QList<RouterGroup>& groups)
    {
        return RouterProfileParams::refusedDefaultPlaces(groups, host);
    };

    // All three folders disabled: the leaf is the nearest and the cut, so the leaf itself is
    // taken and everything over it - the disabled middle and root too, and the workspace.
    QList<RouterGroup> all_off = { root, middle, leaf };
    for (RouterGroup& group : all_off)
        group.inheritance = 2;

    EXPECT_EQ(refused_with(all_off),
              (QSet<QString>{ QStringLiteral("workspace:1"), QStringLiteral("12"),
                              QStringLiteral("11") }));

    // The leaf back on: the middle is the cut now. The leaf and the middle keep their
    // defaults, the root above them and the workspace are refused.
    all_off.last().inheritance = 0;
    EXPECT_EQ(refused_with(all_off),
              (QSet<QString>{ QStringLiteral("workspace:1"), QStringLiteral("11") }));

    // Everything enabled: nothing is refused at all.
    for (RouterGroup& group : all_off)
        group.inheritance = 1;
    EXPECT_TRUE(refused_with(all_off).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A folder takes what its hosts would: its own defaults, then the defaults of the folders
// above it, then the ones of its workspace - and a non-default assignment of a folder is not
// taken, the way the resolution ignores it.
TEST(RouterProfileParamsTest, AFolderTakesTheChainOfItsParents)
{
    const QJsonArray profiles = {
        profileRecord("cred-a", "credentials", "office"),
        profileRecord("cred-b", "credentials", "branch"),
        profileRecord("cfg-a", "host_config", "servers")
    };

    const QJsonArray assignments = {
        assignmentRow("cred-a", "space", "g2", true),
        assignmentRow("cred-b", "space", "g1", true),
        // A folder can hold a row that is not a default - it never reaches the column.
        assignmentRow("cfg-a", "space", "g2", false),
        assignmentRow("cfg-a", "workspace", "w1", true)
    };

    const QList<RouterProfileParams::EffectiveProfile> in_effect =
        RouterProfileParams::effectiveProfiles(assignments, profiles, "space", "g2",
                                               { "g2", "g1" }, { "w1" }, "credentials");

    EXPECT_EQ(drawnNames(in_effect), QStringList({ "office", "*branch" }));
    EXPECT_TRUE(in_effect.at(0).own);
    EXPECT_EQ(in_effect.at(1).source_id, QStringLiteral("g1"));

    const QList<RouterProfileParams::EffectiveProfile> settings =
        RouterProfileParams::effectiveProfiles(assignments, profiles, "space", "g2",
                                               { "g2", "g1" }, { "w1" }, "host_config");

    EXPECT_EQ(drawnNames(settings), QStringList({ "*servers" }));
}

//--------------------------------------------------------------------------------------------------
// The chains the resolution walks, the way the router builds them: the folders of a host
// nearest first and then their parents, every membership's workspace - and a host the router
// reported no membership for gets no chain at all, the way the server's spaceChain does.
TEST(RouterProfileParamsTest, ChainsWalkTheFoldersUpTheRootAndEveryMembership)
{
    const QList<RouterGroup> groups = {
        makeGroup(11, 1, 0, "root"),
        makeGroup(12, 1, 11, "middle"),
        makeGroup(13, 1, 12, "leaf")
    };

    RouterHost member;
    member.host_id = 42;
    member.workspace_id = 1;
    member.memberships.append(QPair<qint64, qint64>(1, 13));
    member.memberships.append(QPair<qint64, qint64>(2, 0));

    EXPECT_EQ(RouterProfileParams::spaceChainForHost(groups, member),
              QStringList({ "13", "12", "11" }));
    EXPECT_EQ(RouterProfileParams::workspaceChainForHost(member),
              QStringList({ "1", "2" }));

    // The folder chain of a folder is the folder itself and then its parents.
    EXPECT_EQ(RouterProfileParams::spaceChainForFolder(groups, 13),
              QStringList({ "13", "12", "11" }));
    EXPECT_EQ(RouterProfileParams::spaceChainForFolder(groups, 11), QStringList({ "11" }));

    // The router reported no membership: no folder reaches the host and no workspace does -
    // the server walks the memberships and gives such a host an empty chain, and the mirror
    // gives the same. The scalar workspace the tree draws it under is a drawing matter.
    RouterHost root;
    root.host_id = 43;
    root.workspace_id = 7;

    EXPECT_TRUE(RouterProfileParams::spaceChainForHost(groups, root).isEmpty());
    EXPECT_TRUE(RouterProfileParams::workspaceChainForHost(root).isEmpty());

    root.workspace_id = 0;
    EXPECT_TRUE(RouterProfileParams::workspaceChainForHost(root).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The checks of the change-password pair, in the order the add-user dialog makes them:
// matching first, then the length the host accepts, then the safety requirements.
TEST(RouterProfileParamsTest, PasswordPairChecksMirrorTheUserDialog)
{
    using Issue = RouterProfileParams::PasswordIssue;

    EXPECT_EQ(RouterProfileParams::checkPasswordPair(SecureString("Abcdefgh1234"),
                                                     SecureString("Abcdefgh12345")),
              Issue::MISMATCH);
    EXPECT_EQ(RouterProfileParams::checkPasswordPair(SecureString("Ab1!"),
                                                     SecureString("Ab1!")),
              Issue::TOO_SHORT);
    EXPECT_EQ(RouterProfileParams::checkPasswordPair(
                  SecureString(QString(65, QLatin1Char('a'))),
                  SecureString(QString(65, QLatin1Char('a')))),
              Issue::TOO_LONG);
    // Long enough (8) but below the safe length and without upper-case or digits.
    EXPECT_EQ(RouterProfileParams::checkPasswordPair(SecureString("abcdefgh"),
                                                     SecureString("abcdefgh")),
              Issue::UNSAFE);
    EXPECT_EQ(RouterProfileParams::checkPasswordPair(SecureString("abcdefghij"),
                                                     SecureString("abcdefghij")),
              Issue::UNSAFE);
    EXPECT_EQ(RouterProfileParams::checkPasswordPair(SecureString("Abcdefgh1234"),
                                                     SecureString("Abcdefgh1234")),
              Issue::NONE);
}

//--------------------------------------------------------------------------------------------------
// The validation of the form settings mirrors the host: the frequency only 1/7/30, numbers
// non-negative, a lifetime included at zero refused.
TEST(RouterProfileParamsTest, FormSettingsValidationMirrorsTheHost)
{
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(QJsonObject()));

    EXPECT_TRUE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "update_check_frequency", 1 } }));
    EXPECT_TRUE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "update_check_frequency", 7 } }));
    EXPECT_TRUE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "update_check_frequency", 30 } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "update_check_frequency", 5 } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "one_time_password_length", -1 } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "one_time_password_expire", 0 } }));
    EXPECT_TRUE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "one_time_password_expire", 1 } }));

    // The unlock pair: together or not at all; both empty is the clear; sizes are the host's.
    const QString hash_hex = QString(64, QLatin1Char('a'));
    const QString salt_hex = QString(512, QLatin1Char('b'));
    EXPECT_TRUE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "password_hash", hash_hex }, { "password_hash_salt", salt_hex } }));
    EXPECT_TRUE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "password_hash", "" }, { "password_hash_salt", "" } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "password_hash", hash_hex } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "password_hash", hash_hex }, { "password_hash_salt", "" } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "password_hash", "zz" }, { "password_hash_salt", salt_hex } }));
    EXPECT_FALSE(RouterProfileParams::hostConfigSettingsValid(
        QJsonObject{ { "password_hash", hash_hex },
                     { "password_hash_salt", QString(64, QLatin1Char('b')) } }));
}
