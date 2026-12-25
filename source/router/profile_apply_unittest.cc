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

#include "router/profile_apply.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QTemporaryDir>

#include <utility>

#include <gtest/gtest.h>

#include "proto/router_constants.h"
#include "router/storage/profile_storage.h"

namespace {

std::string paramsOf(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

QJsonObject configOf(const ProfileApply::Command& command)
{
    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command.params)).object();
    return QJsonDocument::fromJson(params.value("config_json").toString().toUtf8()).object();
}

} // namespace

class ProfileApplyTest : public testing::Test
{
protected:
    // What the transport of the router is asked to send and what it answers. The answers are
    // taken from |replies| in order; an empty list answers "ok" to everything, so a test that
    // only cares about the sends does not have to spell the answers out.
    struct Reply
    {
        std::string error_code;
        std::string detail;
    };

    struct Transport
    {
        QList<ProfileApply::Command> sent;
        QList<Reply> replies;
        bool answer_now = true;

        // The answer the run is waiting for, when the test answers it itself.
        std::function<void(const std::string&, const std::string&)> waiting;

        ProfileApply::SendFn fn()
        {
            return [this](const std::string& /* host_id */, const ProfileApply::Command& command,
                          const std::function<void(const std::string&, const std::string&)>& answer)
            {
                sent.append(command);

                if (!answer_now)
                {
                    waiting = answer;
                    return;
                }

                if (replies.isEmpty())
                {
                    answer(proto::router::kErrorOk, "{}");
                }
                else
                {
                    const Reply reply = replies.takeFirst();
                    answer(reply.error_code, reply.detail);
                }
            };
        }
    };

    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());
        ASSERT_TRUE(storage_.open(temp_dir_.path() + "/profiles.db3"));
    }

    std::string addProfile(const char* kind = ProfileStorage::kKindHostConfig,
                           const char* name = "cfg",
                           const char* payload = R"({"system":{"update_channel":"stable"}})")
    {
        ProfileStorage::Profile profile;
        profile.kind = kind;
        profile.name = name;
        profile.payload = payload;
        profile.updated_by = "admin";
        EXPECT_EQ(storage_.add(&profile), proto::router::kErrorOk);
        return profile.id;
    }

    std::string addHostConfigWithId(const std::string& id, const char* name, const char* payload)
    {
        ProfileStorage::Profile profile;
        profile.id = id;
        profile.kind = ProfileStorage::kKindHostConfig;
        profile.name = name;
        profile.payload = payload;
        profile.updated_by = "admin";
        EXPECT_EQ(storage_.add(&profile), proto::router::kErrorOk);
        return profile.id;
    }

    void enqueue(const std::string& host_id, const std::string& profile_id, qint64 version)
    {
        EXPECT_EQ(storage_.enqueue(host_id, profile_id, version), proto::router::kErrorOk);
    }

    QList<ProfileStorage::ApplyState> statesOf(const std::string& host_id)
    {
        QList<ProfileStorage::ApplyState> rows;
        EXPECT_EQ(storage_.statesForHost(host_id, &rows), proto::router::kErrorOk);
        return rows;
    }

    QTemporaryDir temp_dir_;
    ProfileStorage storage_;
};

//--------------------------------------------------------------------------------------------------
// The command for a host config: the config as it is stored, nothing kept back, and the author of
// the profile as the initiator the host logs.
TEST_F(ProfileApplyTest, CommandForHostConfigCarriesTheConfigAndTheAuthor)
{
    const std::string payload = R"({"database":{"tcp_port":8060},"system":{"update_channel":"beta"}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    ProfileStorage::Profile profile;
    ASSERT_EQ(storage_.find(id, &profile), proto::router::kErrorOk);

    const std::optional<ProfileApply::Command> command = ProfileApply::commandFor(profile);
    ASSERT_TRUE(command.has_value());
    EXPECT_EQ(command->command_name, proto::router::kCommandHostApplyFullConfig);

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command->params)).object();

    EXPECT_EQ(params.value("config_json").toString().toStdString(), payload);
    EXPECT_TRUE(params.value("keep_local").toArray().isEmpty());
    EXPECT_FALSE(params.value("dry_run").toBool());
    EXPECT_EQ(params.value("initiator").toString().toStdString(), "admin");
}

//--------------------------------------------------------------------------------------------------
// The command for credentials: the list of users the profile holds, handed to the host as the
// list it should have.
TEST_F(ProfileApplyTest, CommandForCredentialsCarriesTheUsers)
{
    const std::string payload =
        R"([{"name":"alice","group":"8192","salt":"aa","verifier":"bb","sessions":31,"flags":1}])";
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users", payload.c_str());

    ProfileStorage::Profile profile;
    ASSERT_EQ(storage_.find(id, &profile), proto::router::kErrorOk);

    const std::optional<ProfileApply::Command> command = ProfileApply::commandFor(profile);
    ASSERT_TRUE(command.has_value());
    EXPECT_EQ(command->command_name, proto::router::kCommandHostReplaceUsers);

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command->params)).object();
    const QJsonArray users = params.value("users").toArray();

    ASSERT_EQ(users.size(), 1);
    EXPECT_EQ(users.first().toObject().value("name").toString(), "alice");
    EXPECT_EQ(users.first().toObject().value("salt").toString(), "aa");
    EXPECT_FALSE(params.value("dry_run").toBool());
    EXPECT_EQ(params.value("initiator").toString().toStdString(), "admin");
}

//--------------------------------------------------------------------------------------------------
TEST_F(ProfileApplyTest, AKindThisBuildDoesNotKnowHasNoCommand)
{
    ProfileStorage::Profile profile;
    profile.kind = "everything";
    profile.payload = "{}";

    EXPECT_FALSE(ProfileApply::commandFor(profile).has_value());
}

//--------------------------------------------------------------------------------------------------
// The queued profiles of a host are read in the order of the queue; when the first host_config
// applies it takes every other host_config row of the host with it, so the stale queue snapshot
// sends nothing more and only the applied first config stands.
TEST_F(ProfileApplyTest, SendsTheQueueInOrderAndRecordsTheAnswers)
{
    const std::string first = addProfile(ProfileStorage::kKindHostConfig, "a");
    const std::string second = addProfile(ProfileStorage::kKindHostConfig, "b");

    // The queue is ordered by profile id, not by the order the profiles were made in.
    std::string order[2] = { first, second };
    if (order[1] < order[0])
        std::swap(order[0], order[1]);

    enqueue("h1", first, 1);
    enqueue("h1", second, 1);

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    EXPECT_FALSE(apply.isRunning("h1"));
    apply.run("h1");
    EXPECT_FALSE(apply.isRunning("h1"));

    ASSERT_EQ(transport.sent.size(), 1);
    EXPECT_EQ(transport.sent.at(0).command_name, proto::router::kCommandHostApplyFullConfig);

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    // The one-config invariant: a host carries one config, and the successful application of
    // the first config of the queue drops the other host_config row of the host - the second
    // queued row is gone and the stale queue snapshot does not send it.
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.at(0).profile_id, order[0]);
    EXPECT_EQ(rows.at(0).state, ProfileStorage::kStateApplied);

    // Nothing is queued any more, so a second run sends nothing.
    apply.run("h1");
    EXPECT_EQ(transport.sent.size(), 1);
}

//--------------------------------------------------------------------------------------------------
// Another configuration command is on its way to the host: the run stops, the rows stay pending
// and the next event - the host reconnecting, another change - sends them. There is no retry of
// its own.
TEST_F(ProfileApplyTest, ConflictLeavesTheRowsPending)
{
    const std::string first = addProfile(ProfileStorage::kKindHostConfig, "a");
    const std::string second = addProfile(ProfileStorage::kKindHostConfig, "b");

    enqueue("h1", first, 1);
    enqueue("h1", second, 1);

    Transport transport;
    transport.replies.append(Reply{ proto::router::kErrorConflict, std::string() });

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");

    // The run stops at the first conflict: the transport takes one command at a time anyway.
    EXPECT_EQ(transport.sent.size(), 1);
    EXPECT_FALSE(apply.isRunning("h1"));

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.at(1).state, ProfileStorage::kStatePending);
}

//--------------------------------------------------------------------------------------------------
// An answer the host refused with a reason of its own is recorded on the row and the run goes on
// with the rest of the queue: one profile that a host will not take must not hold up the others.
// Once the next host_config applies, the refused config row is cleaned up with the whole config
// queue of the host.
TEST_F(ProfileApplyTest, AFailedProfileIsRecordedAndTheRunCarriesOn)
{
    const std::string first = addProfile(ProfileStorage::kKindHostConfig, "a");
    const std::string second = addProfile(ProfileStorage::kKindHostConfig, "b");

    std::string order[2] = { first, second };
    if (order[1] < order[0])
        std::swap(order[0], order[1]);

    enqueue("h1", first, 1);
    enqueue("h1", second, 1);

    Transport transport;
    transport.answer_now = false;

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    ASSERT_TRUE(transport.waiting);

    // The host refuses the first config: its reason is recorded and the run goes on to the
    // second config right away.
    const auto answer_first = transport.waiting;
    answer_first(proto::router::kErrorInvalidData, "the value is out of range");

    ASSERT_EQ(transport.sent.size(), 2);
    ASSERT_TRUE(transport.waiting);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        const ProfileStorage::ApplyState* failed = nullptr;
        for (const ProfileStorage::ApplyState& row : rows)
        {
            if (row.profile_id == order[0])
                failed = &row;
        }
        ASSERT_NE(failed, nullptr);
        EXPECT_EQ(failed->state, ProfileStorage::kStateError);
        // The reason of the host is kept with the code of the answer, cut short after it: the
        // answer of a refused command is the snapshot of the configuration of the host, which
        // is both long and carries the credential material of the host.
        EXPECT_EQ(failed->detail, "invalid_data: the value is out of range");
    }

    const auto answer_second = transport.waiting;
    answer_second(proto::router::kErrorOk, "{}");

    EXPECT_FALSE(apply.isRunning("h1"));
    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, order[1]);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
}

//--------------------------------------------------------------------------------------------------
// The profile is changed while its command is on its way: the answer of the older version says
// nothing about the version the queue waits for now, so it is dropped - and the new version,
// queued under the run, is sent by the same run when its snapshot is spent.
TEST_F(ProfileApplyTest, AnAnswerOfAnOlderVersionIsDropped)
{
    const std::string id = addProfile();
    enqueue("h1", id, 1);

    Transport transport;
    transport.answer_now = false;

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    ASSERT_TRUE(transport.waiting);

    // The profile gets a new version before the answer comes back.
    qint64 version = 0;
    ASSERT_EQ(storage_.modify(id, 1, std::nullopt,
                              std::string(R"({"system":{"update_channel":"beta"}})"), "admin",
                              &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    ASSERT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);

    transport.waiting(proto::router::kErrorOk, "{}");

    // The dropped answer left the new version queued - and the run picks it up on its own
    // instead of waiting for the next event, because the queue is re-read when the snapshot
    // this run started from is spent.
    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_TRUE(apply.isRunning("h1"));

    transport.waiting(proto::router::kErrorOk, "{}");

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().version, 2);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_FALSE(apply.isRunning("h1"));
}

//--------------------------------------------------------------------------------------------------
// Deleting a profile takes its queue rows with it, so the run of the host has nothing left to
// send for it.
TEST_F(ProfileApplyTest, AProfileThatWentAwayLeavesNothingToSend)
{
    const std::string id = addProfile();
    enqueue("h1", id, 1);

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);
    apply.run("h1");

    EXPECT_TRUE(transport.sent.isEmpty());
    EXPECT_TRUE(statesOf("h1").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The union command: the users of every profile in the order given, a name met twice kept from
// the first occurrence (the data predates the uniqueness rule), and no command at all for an
// empty list or a payload that is not a list of users.
TEST_F(ProfileApplyTest, CommandForUnionAssemblesTheUsersInOrder)
{
    const std::string first = addProfile(ProfileStorage::kKindCredentials, "a",
        R"([{"name":"alice","salt":"a1"},{"name":"bob","salt":"b1"}])");
    const std::string second = addProfile(ProfileStorage::kKindCredentials, "b",
        R"([{"name":"bob","salt":"b2"},{"name":"carol","salt":"c1"}])");

    ProfileStorage::Profile first_profile;
    ProfileStorage::Profile second_profile;
    ASSERT_EQ(storage_.find(first, &first_profile), proto::router::kErrorOk);
    ASSERT_EQ(storage_.find(second, &second_profile), proto::router::kErrorOk);

    const std::optional<ProfileApply::Command> command =
        ProfileApply::commandForUnion({ first_profile, second_profile });
    ASSERT_TRUE(command.has_value());
    EXPECT_EQ(command->command_name, proto::router::kCommandHostReplaceUsers);

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command->params)).object();
    const QJsonArray users = params.value("users").toArray();

    ASSERT_EQ(users.size(), 3);
    EXPECT_EQ(users.at(0).toObject().value("name").toString(), "alice");
    EXPECT_EQ(users.at(1).toObject().value("salt").toString(), "b1");
    EXPECT_EQ(users.at(2).toObject().value("name").toString(), "carol");
    EXPECT_EQ(params.value("initiator").toString().toStdString(), "admin");

    ProfileStorage::Profile broken;
    broken.kind = ProfileStorage::kKindCredentials;
    broken.payload = R"({"name":"alice"})";
    EXPECT_FALSE(ProfileApply::commandForUnion({ broken }).has_value());
    EXPECT_FALSE(ProfileApply::commandForUnion({}).has_value());
}

//--------------------------------------------------------------------------------------------------
// Two credentials profiles queued for one host go out as one replace_users with the union - in
// the order the sources are given (the explicit assignment first) - and the one answer marks
// every participating row applied at its own version.
TEST_F(ProfileApplyTest, AUnionIsSentOnceAndMarksEverySource)
{
    const std::string first = addProfile(ProfileStorage::kKindCredentials, "a",
                                         R"([{"name":"alice"}])");
    const std::string second = addProfile(ProfileStorage::kKindCredentials, "b",
                                          R"([{"name":"bob"}])");

    enqueue("h1", first, 1);
    enqueue("h1", second, 1);

    Transport transport;
    ProfileApply apply(storage_, transport.fn(),
        [this, first, second](const std::string&)
    {
        QList<ProfileStorage::Profile> sources;
        for (const std::string& id : { second, first })
        {
            ProfileStorage::Profile profile;
            EXPECT_EQ(storage_.find(id, &profile), proto::router::kErrorOk);
            sources.append(profile);
        }
        return sources;
    });

    apply.run("h1");

    ASSERT_EQ(transport.sent.size(), 1);
    EXPECT_EQ(transport.sent.constFirst().command_name, proto::router::kCommandHostReplaceUsers);

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(transport.sent.constFirst().params))
            .object();
    const QJsonArray users = params.value("users").toArray();
    ASSERT_EQ(users.size(), 2);
    EXPECT_EQ(users.at(0).toObject().value("name").toString(), "bob");
    EXPECT_EQ(users.at(1).toObject().value("name").toString(), "alice");

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 2);
    for (const ProfileStorage::ApplyState& row : rows)
        EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
}

//--------------------------------------------------------------------------------------------------
// The second profile of the union changes while the first stays applied: the re-application
// carries the whole union again - the new user of the changed profile and the unchanged users
// of the other - because replace_users replaces the list, it does not add to it.
TEST_F(ProfileApplyTest, AChangedSourceResendsTheWholeUnion)
{
    const std::string first = addProfile(ProfileStorage::kKindCredentials, "a",
                                         R"([{"name":"alice"}])");
    const std::string second = addProfile(ProfileStorage::kKindCredentials, "b",
                                          R"([{"name":"bob"}])");

    enqueue("h1", first, 1);
    enqueue("h1", second, 1);

    Transport transport;
    const auto sources_of = [this, first, second]()
    {
        QList<ProfileStorage::Profile> sources;
        for (const std::string& id : { first, second })
        {
            ProfileStorage::Profile profile;
            EXPECT_EQ(storage_.find(id, &profile), proto::router::kErrorOk);
            sources.append(profile);
        }
        return sources;
    };
    ProfileApply apply(storage_, transport.fn(),
                       [&sources_of](const std::string&) { return sources_of(); });

    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);

    qint64 version = 0;
    ASSERT_EQ(storage_.modify(second, 1, std::nullopt,
                              std::string(R"([{"name":"robert"}])"), "admin", &version),
              proto::router::kErrorOk);
    enqueue("h1", second, version);

    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 2);

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(transport.sent.at(1).params)).object();
    const QJsonArray users = params.value("users").toArray();
    ASSERT_EQ(users.size(), 2);
    EXPECT_EQ(users.at(0).toObject().value("name").toString(), "alice");
    EXPECT_EQ(users.at(1).toObject().value("name").toString(), "robert");

    for (const ProfileStorage::ApplyState& row : statesOf("h1"))
    {
        EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
        EXPECT_EQ(row.version, row.profile_id == second ? 2 : 1);
    }
}

//--------------------------------------------------------------------------------------------------
// A union the host refuses marks every source row with the error, and a run another command
// holds up leaves every source row pending - the same answers as for one profile, per row.
TEST_F(ProfileApplyTest, ARefusedUnionMarksEverySource)
{
    const std::string first = addProfile(ProfileStorage::kKindCredentials, "a",
                                         R"([{"name":"alice"}])");
    const std::string second = addProfile(ProfileStorage::kKindCredentials, "b",
                                          R"([{"name":"bob"}])");

    enqueue("h1", first, 1);
    enqueue("h1", second, 1);

    Transport transport;
    transport.replies.append(Reply{ proto::router::kErrorInvalidData, "no" });

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");

    EXPECT_EQ(transport.sent.size(), 1);
    for (const ProfileStorage::ApplyState& row : statesOf("h1"))
        EXPECT_EQ(row.state, ProfileStorage::kStateError);
}

//--------------------------------------------------------------------------------------------------
// An unapplication reads the users the host actually has, then replaces them with the remainder
// - the current users minus the ones recorded for the profile. The row is gone afterwards.
TEST_F(ProfileApplyTest, UnapplyReplacesTheHostUsersWithTheRemainder)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"},{"name":"bob"}])");
    enqueue("h1", id, 1);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice", "bob" }), proto::router::kErrorOk);

    Transport transport;
    transport.replies.append(Reply{ proto::router::kErrorOk,
        R"([{"entry_id":1,"name":"alice","group":"8192","salt":"a","verifier":"v1","sessions":63,"flags":1},)"
        R"({"entry_id":2,"name":"bob","group":"8192","salt":"b","verifier":"v2","sessions":63,"flags":1},)"
        R"({"entry_id":3,"name":"carol","group":"8192","salt":"c","verifier":"v3","sessions":31,"flags":1}])" });
    transport.replies.append(Reply{ proto::router::kErrorOk, "{}" });

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");

    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(transport.sent.at(0).command_name, proto::router::kCommandHostGetUsers);

    EXPECT_EQ(transport.sent.at(1).command_name, proto::router::kCommandHostReplaceUsers);
    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(transport.sent.at(1).params)).object();
    const QJsonArray users = params.value("users").toArray();
    ASSERT_EQ(users.size(), 1);
    EXPECT_EQ(users.first().toObject().value("name").toString(), "carol");
    EXPECT_EQ(users.first().toObject().value("salt").toString(), "c");

    EXPECT_TRUE(statesOf("h1").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// Nothing of the host's users is outside the profile: the remainder is the empty list, and it
// is sent as such - whether the host takes an empty list is the host's own guard, not ours to
// soften here.
TEST_F(ProfileApplyTest, UnapplyOfTheLastUsersSendsAnEmptyRemainder)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "gone",
                                      R"([{"name":"alice"}])");
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice" }), proto::router::kErrorOk);

    Transport transport;
    transport.replies.append(Reply{ proto::router::kErrorOk,
        R"([{"entry_id":1,"name":"alice","group":"8192","salt":"a","verifier":"v","sessions":63,"flags":1}])" });
    transport.replies.append(Reply{ proto::router::kErrorOk, "{}" });

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");

    ASSERT_EQ(transport.sent.size(), 2);
    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(transport.sent.at(1).params)).object();
    EXPECT_TRUE(params.value("users").toArray().isEmpty());
    EXPECT_TRUE(statesOf("h1").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// While another command is on its way to the host, the unapplication stays queued - it is not
// read, not sent and not lost.
TEST_F(ProfileApplyTest, AWaitingUnapplyStaysQueued)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "gone",
                                      R"([{"name":"alice"}])");
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice" }), proto::router::kErrorOk);

    Transport transport;
    transport.replies.append(Reply{ proto::router::kErrorConflict, std::string() });

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");

    EXPECT_EQ(transport.sent.size(), 1);
    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
}

//--------------------------------------------------------------------------------------------------
// The answer of a removal that finds the row re-queued must not touch it: the profile was
// assigned again while the removal was on its way, and the row is a pending application now.
// The stale removal is not sent over it at all - the row no longer carries that decision -
// and the run goes straight to the application the row owes. The row survives the whole
// exchange: it is not dropped and not marked by the answer of the removal.
TEST_F(ProfileApplyTest, AnUnapplicationAnswerDoesNotDropARequeuedRow)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"}])");
    enqueue("h1", id, 1);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice" }), proto::router::kErrorOk);

    Transport transport;
    transport.answer_now = false;

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1); // the read of what the host has
    ASSERT_TRUE(transport.waiting);

    // The profile is assigned again under the run: the row becomes pending, same version.
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    {
        const QList<ProfileStorage::ApplyState> queued = statesOf("h1");
        ASSERT_EQ(queued.size(), 1);
        EXPECT_EQ(queued.constFirst().state, ProfileStorage::kStatePending);
        EXPECT_TRUE(queued.constFirst().host_has_profile);
    }

    // The removal answers with the users the host carries: the row is no longer the
    // unapplication the removal was sent from, so no stale replacement goes out - the run
    // picks the re-queued row up on its own and sends the application the host is owed,
    // alice back on it.
    const auto answer_users = transport.waiting;
    answer_users(proto::router::kErrorOk,
                 R"([{"entry_id":1,"name":"alice","group":"8192","salt":"a",)"
                 R"("verifier":"v","sessions":63,"flags":1}])");

    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(transport.sent.at(1).command_name, proto::router::kCommandHostReplaceUsers);
    const QJsonObject reapply =
        QJsonDocument::fromJson(QByteArray::fromStdString(transport.sent.at(1).params)).object();
    const QJsonArray reapply_users = reapply.value("users").toArray();
    ASSERT_EQ(reapply_users.size(), 1);
    EXPECT_EQ(reapply_users.first().toObject().value("name").toString(), "alice");

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().version, 1);
    EXPECT_TRUE(rows.constFirst().host_has_profile);

    // The answer of that application marks it applied, the flag saying the host has it.
    const auto answer_apply = transport.waiting;
    answer_apply(proto::router::kErrorOk, "{}");

    const QList<ProfileStorage::ApplyState> after = statesOf("h1");
    ASSERT_EQ(after.size(), 1);
    EXPECT_EQ(after.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_TRUE(after.constFirst().host_has_profile);
    EXPECT_FALSE(apply.isRunning("h1"));
}

//--------------------------------------------------------------------------------------------------
// A disabled user inside a union passes through the builder as it stands - the flags are the
// profile's business, and the builder does not rewrite them.
TEST_F(ProfileApplyTest, CommandForUnionKeepsDisabledUsersAsTheyAre)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
        R"([{"name":"alice","group":"8192","salt":"aa","verifier":"bb","sessions":31,"flags":1},)"
        R"({"name":"off","group":"8192","salt":"cc","verifier":"dd","sessions":31,"flags":0}])");

    ProfileStorage::Profile profile;
    ASSERT_EQ(storage_.find(id, &profile), proto::router::kErrorOk);

    const std::optional<ProfileApply::Command> command = ProfileApply::commandForUnion({ profile });
    ASSERT_TRUE(command.has_value());

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command->params)).object();
    const QJsonArray users = params.value("users").toArray();
    ASSERT_EQ(users.size(), 2);
    EXPECT_EQ(users.at(1).toObject().value("flags").toInteger(), 0);
}

//--------------------------------------------------------------------------------------------------
// The one-config invariant at the application: a host carries one config - the one applied
// last. A config that wins takes the applied row of the config it replaced with it, or the
// replaced one would stand frozen at the same version and the re-apply of the winner would be
// skipped ("applied, same version"), leaving the host on the config that lost. The round trip
// of a place that changes and comes back: the first applies, the second replaces it, the first
// comes back and replaces the second - the host ends on the first config, and only its row
// stands.
TEST_F(ProfileApplyTest, ApplyingAConfigTakesTheStaleAppliedConfigsOfTheHost)
{
    const std::string first = addProfile(ProfileStorage::kKindHostConfig, "first");
    const std::string second = addProfile(ProfileStorage::kKindHostConfig, "second");

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    // The host carries the first config.
    enqueue("h1", first, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, first);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    }

    // The second config wins - the place changed; applying it takes the applied row of the
    // first with it.
    enqueue("h1", second, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 2);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, second);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    }

    // The place comes back: the first is owed again - queued fresh, its row gone with the
    // application that replaced it - and applying it takes the second's row: the host is back
    // on the first config.
    enqueue("h1", first, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 3);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, first);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    }
}

//--------------------------------------------------------------------------------------------------
// The invariant is about configs only: a credentials union marks every source applied and
// takes nothing else with it - the other credentials rows of the union stand beside it, and
// the config the host carries is none of its business.
TEST_F(ProfileApplyTest, ApplyingCredentialsLeavesTheOtherRowsAlone)
{
    const std::string config = addProfile(ProfileStorage::kKindHostConfig, "cfg");
    const std::string users_a = addProfile(ProfileStorage::kKindCredentials, "a",
                                           R"([{"name":"alice"}])");
    const std::string users_b = addProfile(ProfileStorage::kKindCredentials, "b",
                                           R"([{"name":"bob"}])");

    // The host carries a config.
    enqueue("h1", config, 1);
    Transport transport;
    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);

    // Two credentials profiles are queued: they go as one replace_users with the union, and
    // the one answer marks every source row.
    enqueue("h1", users_a, 1);
    enqueue("h1", users_b, 1);

    ProfileApply apply2(storage_, transport.fn(), [this, users_a, users_b](const std::string&)
    {
        QList<ProfileStorage::Profile> sources;
        for (const std::string& id : { users_a, users_b })
        {
            ProfileStorage::Profile profile;
            EXPECT_EQ(storage_.find(id, &profile), proto::router::kErrorOk);
            sources.append(profile);
        }
        return sources;
    });
    apply2.run("h1");

    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(transport.sent.at(1).command_name, proto::router::kCommandHostReplaceUsers);

    // All three rows stand applied - the union left the config alone, and the two
    // credentials rows stand beside each other.
    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 3);
    for (const ProfileStorage::ApplyState& row : rows)
        EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
}

//--------------------------------------------------------------------------------------------------
// The frozen source of a union: the answer re-confirms it at the version and the payload the
// snapshot keeps - not at the edited version the host never got. The edited payload went out
// would take the frozen users off the host while the row still says the old version is
// applied; the re-confirm writes the very snapshot back and the row stays where it is.
TEST_F(ProfileApplyTest, AUnionReconfirmsAFrozenSourceAtItsOwnVersionAndSnapshot)
{
    const std::string own = addProfile(ProfileStorage::kKindCredentials, "own",
                                       R"([{"name":"alice"}])");
    const std::string frozen = addProfile(ProfileStorage::kKindCredentials, "frozen",
                                          R"([{"name":"bob"}])");

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    // The frozen profile is applied at v1 first - the row keeps the snapshot of that version.
    enqueue("h1", frozen, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
        EXPECT_EQ(rows.constFirst().version, 1);
        EXPECT_EQ(rows.constFirst().applied_payload, R"([{"name":"bob"}])");
    }

    // The profile is edited during the freeze: v2, a version the host never got - the row
    // stays at v1 with its snapshot.
    qint64 version = 0;
    ASSERT_EQ(storage_.modify(frozen, 1, std::nullopt,
                              std::string(R"([{"name":"robert"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);

    // The own profile is edited and queued too - it is what starts the run.
    ASSERT_EQ(storage_.modify(own, 1, std::nullopt,
                              std::string(R"([{"name":"alicia"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    enqueue("h1", own, 2);

    // The run: the union is built by the provider the way the reconcile builds it - the own
    // profile as it stands (alicia, v2), the frozen one as its snapshot keeps it (bob, v1).
    ProfileApply apply2(storage_, transport.fn(),
                        [this, own, frozen](const std::string&)
    {
        QList<ProfileStorage::Profile> sources;

        ProfileStorage::Profile own_profile;
        EXPECT_EQ(storage_.find(own, &own_profile), proto::router::kErrorOk);
        sources.append(own_profile);

        ProfileStorage::Profile frozen_profile;
        EXPECT_EQ(storage_.find(frozen, &frozen_profile), proto::router::kErrorOk);
        frozen_profile.payload = R"([{"name":"bob"}])";
        frozen_profile.version = 1;
        sources.append(frozen_profile);

        return sources;
    });
    apply2.run("h1");

    // One replace_users with the union: alicia and bob - not robert, the edited version the
    // host never got.
    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(transport.sent.at(1).command_name, proto::router::kCommandHostReplaceUsers);
    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(transport.sent.at(1).params)).object();
    const QJsonArray users = params.value("users").toArray();
    ASSERT_EQ(users.size(), 2);
    EXPECT_EQ(users.at(0).toObject().value("name").toString(), "alicia");
    EXPECT_EQ(users.at(1).toObject().value("name").toString(), "bob");

    // The rows: the own profile applied at the new version with the new snapshot; the frozen
    // one stays applied at v1 - the re-confirm wrote the very snapshot back.
    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 2);
    for (const ProfileStorage::ApplyState& row : rows)
    {
        if (row.profile_id == own)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
            EXPECT_EQ(row.version, 2);
            EXPECT_EQ(row.applied_payload, R"([{"name":"alicia"}])");
        }
        else if (row.profile_id == frozen)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
            EXPECT_EQ(row.version, 1);
            EXPECT_EQ(row.applied_payload, R"([{"name":"bob"}])");
        }
    }
}

//--------------------------------------------------------------------------------------------------
// The option a profile no longer carries is reset to its default on the host: v1 set
// connect_confirmation to true, v2 drops it and changes something else - the v2 command carries
// the reset alongside the v2 keys. The snapshot of the row stays the original payload of v2 (not
// the effective config with the inserted reset), so the next application does not think the
// option is carried by the profile still.
TEST_F(ProfileApplyTest, RemovingAnOptionResetsItToTheDefaultOnTheHost)
{
    const std::string v1_payload =
        R"({"database":{"connect_confirmation":true,"one_time_password":false}})";
    const std::string v2_payload = R"({"database":{"one_time_password":false}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", v1_payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    EXPECT_EQ(configOf(transport.sent.at(0)),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", true },
                                                        { "one_time_password", false } } } }));
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
        EXPECT_EQ(rows.constFirst().applied_payload, v1_payload);
    }

    qint64 version = 0;
    ASSERT_EQ(storage_.modify(id, 1, std::nullopt, v2_payload, "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    enqueue("h1", id, version);

    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(configOf(transport.sent.at(1)),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", false },
                                                        { "one_time_password", false } } } }));

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().version, 2);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.constFirst().applied_payload, v2_payload);
}

//--------------------------------------------------------------------------------------------------
// A field the profile never applied is not reset: changing one_time_password does not add
// connect_confirmation to the command when no applied payload ever carried it.
TEST_F(ProfileApplyTest, AnOptionTheProfileNeverAppliedIsNotReset)
{
    const std::string v1_payload = R"({"database":{"one_time_password":true}})";
    const std::string v2_payload = R"({"database":{"one_time_password":false}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", v1_payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);

    qint64 version = 0;
    ASSERT_EQ(storage_.modify(id, 1, std::nullopt, v2_payload, "admin", &version),
              proto::router::kErrorOk);
    enqueue("h1", id, version);

    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(configOf(transport.sent.at(1)),
              (QJsonObject{ { "database", QJsonObject{ { "one_time_password", false } } } }));
}

//--------------------------------------------------------------------------------------------------
// The winning host_config profile changed: the new profile's command carries its own settings
// and the defaults of the settings the previous winner applied and the new one does not carry.
// The stale applied row of the previous winner is dropped by the successful answer, and the new
// row keeps the new profile's own payload as its snapshot.
TEST_F(ProfileApplyTest, ApplyingANewConfigResetsWhatThePreviousOneSet)
{
    const std::string payload_a = R"({"system":{"update_channel":"beta"}})";
    const std::string payload_b = R"({"database":{"connect_confirmation":true}})";
    const std::string a = addProfile(ProfileStorage::kKindHostConfig, "a", payload_a.c_str());
    const std::string b = addProfile(ProfileStorage::kKindHostConfig, "b", payload_b.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());

    enqueue("h1", a, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, a);
        EXPECT_EQ(rows.constFirst().applied_payload, payload_a);
    }

    enqueue("h1", b, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 2);

    const QJsonObject config = configOf(transport.sent.at(1));
    const QJsonObject system = config.value("system").toObject();
    const QJsonObject database = config.value("database").toObject();
    EXPECT_EQ(database.value("connect_confirmation").toBool(), true);
    EXPECT_EQ(system.value("update_channel").toString(), "stable");

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, b);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.constFirst().applied_payload, payload_b);
}

//--------------------------------------------------------------------------------------------------
// The unapplication of a host_config profile resets the settings its applied snapshot carries to
// their defaults: keys outside the default table (tcp_port) are left alone, a table key absent
// from the snapshot is not added, and the initiator of the reset is the author of the profile.
// The row is gone after the host answers "ok".
TEST_F(ProfileApplyTest, UnapplyOfAHostConfigResetsTheAppliedOptions)
{
    const std::string payload =
        R"({"database":{"connect_confirmation":true,"tcp_port":8060},)"
        R"("system":{"update_channel":"beta"}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());
    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    ASSERT_EQ(transport.sent.at(0).command_name, proto::router::kCommandHostApplyFullConfig);

    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, QStringList()), proto::router::kErrorOk);

    Transport reset_transport;
    ProfileApply reset_apply(storage_, reset_transport.fn());
    reset_apply.run("h1");

    ASSERT_EQ(reset_transport.sent.size(), 1);
    const ProfileApply::Command& command = reset_transport.sent.constFirst();
    EXPECT_EQ(command.command_name, proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(configOf(command),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", false } } },
                            { "system", QJsonObject{ { "update_channel", "stable" } } } }));

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command.params)).object();
    EXPECT_EQ(params.value("initiator").toString().toStdString(), "admin");
    EXPECT_TRUE(params.value("keep_local").toArray().isEmpty());
    EXPECT_FALSE(params.value("dry_run").toBool());

    EXPECT_TRUE(statesOf("h1").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A host_config reset that the host cannot take now - it is offline or another command holds the
// host - leaves the row queued as an unapplication for the next run.
TEST_F(ProfileApplyTest, AHostConfigUnapplyThatIsLeftPendingStaysQueued)
{
    const std::string payload = R"({"database":{"connect_confirmation":true}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());
    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, QStringList()), proto::router::kErrorOk);

    Transport reset_transport;
    reset_transport.replies.append(Reply{ proto::router::kErrorHostOffline, std::string() });
    reset_transport.replies.append(Reply{ "timeout", std::string() });

    ProfileApply reset_apply(storage_, reset_transport.fn());
    reset_apply.run("h1");
    ASSERT_EQ(reset_transport.sent.size(), 1);
    EXPECT_FALSE(reset_apply.isRunning("h1"));
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
        EXPECT_EQ(rows.constFirst().applied_payload, payload);
    }

    reset_apply.run("h1");
    ASSERT_EQ(reset_transport.sent.size(), 2);
    EXPECT_FALSE(reset_apply.isRunning("h1"));
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    }
}

//--------------------------------------------------------------------------------------------------
// A host_config reset the host refused is recorded on the row as an error with the detail of
// the answer; the applied snapshot stays for the retry.
TEST_F(ProfileApplyTest, AHostConfigUnapplyFailureIsRecorded)
{
    const std::string payload = R"({"database":{"connect_confirmation":true}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());
    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, QStringList()), proto::router::kErrorOk);

    Transport reset_transport;
    reset_transport.replies.append(Reply{ proto::router::kErrorInvalidData, "refused" });

    ProfileApply reset_apply(storage_, reset_transport.fn());
    reset_apply.run("h1");
    ASSERT_EQ(reset_transport.sent.size(), 1);

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateError);
    EXPECT_EQ(rows.constFirst().detail, "invalid_data: refused");
    EXPECT_EQ(rows.constFirst().applied_payload, payload);
}

//--------------------------------------------------------------------------------------------------
// The profile is gone, but the unapplication row keeps the object snapshot: the reset is built
// from it and still goes out (without an initiator - there is no author left to name).
TEST_F(ProfileApplyTest, AHostConfigUnapplyAfterProfileDeletionStillResets)
{
    const std::string payload = R"({"database":{"connect_confirmation":true}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());
    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
        EXPECT_EQ(rows.constFirst().applied_payload, payload);
    }

    Transport reset_transport;
    ProfileApply reset_apply(storage_, reset_transport.fn());
    reset_apply.run("h1");
    ASSERT_EQ(reset_transport.sent.size(), 1);

    const ProfileApply::Command& command = reset_transport.sent.constFirst();
    EXPECT_EQ(command.command_name, proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(configOf(command),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", false } } } }));

    const QJsonObject params =
        QJsonDocument::fromJson(QByteArray::fromStdString(command.params)).object();
    EXPECT_FALSE(params.contains("initiator"));

    EXPECT_TRUE(statesOf("h1").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// Nothing of the applied snapshot is resettable (only keys outside the default table): there is
// no command to send and the unapplication row is completed straight away.
TEST_F(ProfileApplyTest, AHostConfigUnapplyWithNothingToResetCompletesWithoutACommand)
{
    const std::string payload = R"({"database":{"tcp_port":8060}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    Transport transport;
    ProfileApply apply(storage_, transport.fn());
    enqueue("h1", id, 1);
    apply.run("h1");
    ASSERT_EQ(transport.sent.size(), 1);

    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, QStringList()), proto::router::kErrorOk);

    Transport reset_transport;
    ProfileApply reset_apply(storage_, reset_transport.fn());
    reset_apply.run("h1");

    EXPECT_TRUE(reset_transport.sent.isEmpty());
    EXPECT_TRUE(statesOf("h1").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The new config sorts before the unapplication reset of the old one: the new applies first and
// carries both its own settings and the defaults of the fields of the old applied snapshot it
// does not have; its success drops the queued reset of the old profile, so no second command
// goes out and the old reset cannot overwrite what the new config has just set.
TEST_F(ProfileApplyTest, ANewConfigBeforeTheResetOfTheOldOneCarriesTheResetsAndCleansItUp)
{
    const std::string old_payload =
        R"({"database":{"connect_confirmation":true},"system":{"update_channel":"beta"}})";
    const std::string new_payload = R"({"database":{"one_time_password":false}})";
    const std::string old_id = addHostConfigWithId("z-old", "old", old_payload.c_str());
    const std::string new_id = addHostConfigWithId("a-new", "new", new_payload.c_str());

    Transport apply_transport;
    ProfileApply apply(storage_, apply_transport.fn());
    enqueue("h1", old_id, 1);
    apply.run("h1");
    ASSERT_EQ(apply_transport.sent.size(), 1);

    ASSERT_EQ(storage_.enqueueUnapply("h1", old_id, 1, QStringList()), proto::router::kErrorOk);
    enqueue("h1", new_id, 1);

    Transport transport;
    ProfileApply next(storage_, transport.fn());
    next.run("h1");

    ASSERT_EQ(transport.sent.size(), 1);
    EXPECT_EQ(transport.sent.constFirst().command_name,
              proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(configOf(transport.sent.constFirst()),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", false },
                                                        { "one_time_password", false } } },
                            { "system", QJsonObject{ { "update_channel", "stable" } } } }));

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, new_id);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.constFirst().applied_payload, new_payload);
}

//--------------------------------------------------------------------------------------------------
// The unapplication reset of the old config sorts before the new config: the reset goes first
// (only the defaults of the old applied fields) and completes its row; the new config follows
// with its own payload and no resets, because the old snapshot is already gone.
TEST_F(ProfileApplyTest, TheResetOfTheOldConfigGoesFirstAndTheNewConfigFollowsWithoutResets)
{
    const std::string old_payload =
        R"({"database":{"connect_confirmation":true},"system":{"update_channel":"beta"}})";
    const std::string new_payload = R"({"database":{"one_time_password":false}})";
    const std::string old_id = addHostConfigWithId("a-old", "old", old_payload.c_str());
    const std::string new_id = addHostConfigWithId("z-new", "new", new_payload.c_str());

    Transport apply_transport;
    ProfileApply apply(storage_, apply_transport.fn());
    enqueue("h1", old_id, 1);
    apply.run("h1");
    ASSERT_EQ(apply_transport.sent.size(), 1);

    ASSERT_EQ(storage_.enqueueUnapply("h1", old_id, 1, QStringList()), proto::router::kErrorOk);
    enqueue("h1", new_id, 1);

    Transport transport;
    ProfileApply next(storage_, transport.fn());
    next.run("h1");

    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(transport.sent.at(0).command_name, proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(configOf(transport.sent.at(0)),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", false } } },
                            { "system", QJsonObject{ { "update_channel", "stable" } } } }));
    EXPECT_EQ(transport.sent.at(1).command_name, proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(configOf(transport.sent.at(1)),
              (QJsonObject{ { "database", QJsonObject{ { "one_time_password", false } } } }));

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, new_id);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.constFirst().applied_payload, new_payload);
}

//--------------------------------------------------------------------------------------------------
// The old profile is deleted already, its row is an unapplication keeping the object snapshot,
// and the new config sorts before it: the new config still sees the snapshot of the deleted
// profile, builds the resets from it and, on success, removes the queued reset row; no second
// command goes out.
TEST_F(ProfileApplyTest, ANewConfigResetsTheFieldsOfADeletedProfileAndDropsItsResetRow)
{
    const std::string old_payload =
        R"({"database":{"connect_confirmation":true},"system":{"update_channel":"beta"}})";
    const std::string new_payload = R"({"database":{"one_time_password":false}})";
    const std::string old_id = addHostConfigWithId("z-deleted-old", "old", old_payload.c_str());
    const std::string new_id =
        addHostConfigWithId("a-new-after-delete", "new", new_payload.c_str());

    Transport apply_transport;
    ProfileApply apply(storage_, apply_transport.fn());
    enqueue("h1", old_id, 1);
    apply.run("h1");
    ASSERT_EQ(apply_transport.sent.size(), 1);

    ASSERT_EQ(storage_.remove(old_id), proto::router::kErrorOk);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, old_id);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
        EXPECT_EQ(rows.constFirst().applied_payload, old_payload);
    }

    enqueue("h1", new_id, 1);

    Transport transport;
    ProfileApply next(storage_, transport.fn());
    next.run("h1");

    ASSERT_EQ(transport.sent.size(), 1);
    EXPECT_EQ(transport.sent.constFirst().command_name,
              proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(configOf(transport.sent.constFirst()),
              (QJsonObject{ { "database", QJsonObject{ { "connect_confirmation", false },
                                                        { "one_time_password", false } } },
                            { "system", QJsonObject{ { "update_channel", "stable" } } } }));

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, new_id);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.constFirst().applied_payload, new_payload);
}
