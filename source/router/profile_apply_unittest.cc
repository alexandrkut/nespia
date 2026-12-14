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
// The queued profiles of a host go out one after another, in the order of the queue, and every
// answer that comes back "ok" marks its row as applied.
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

    ASSERT_EQ(transport.sent.size(), 2);
    EXPECT_EQ(transport.sent.at(0).command_name, proto::router::kCommandHostApplyFullConfig);
    EXPECT_EQ(transport.sent.at(1).command_name, proto::router::kCommandHostApplyFullConfig);

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).profile_id, order[0]);
    EXPECT_EQ(rows.at(1).profile_id, order[1]);
    EXPECT_EQ(rows.at(0).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.at(1).state, ProfileStorage::kStateApplied);

    // Nothing is queued any more, so a second run sends nothing.
    apply.run("h1");
    EXPECT_EQ(transport.sent.size(), 2);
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
    transport.replies.append(
        Reply{ proto::router::kErrorInvalidData, "the value is out of range" });

    ProfileApply apply(storage_, transport.fn());
    apply.run("h1");

    EXPECT_EQ(transport.sent.size(), 2);

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.at(0).profile_id, order[0]);
    EXPECT_EQ(rows.at(0).state, ProfileStorage::kStateError);
    // The reason of the host is kept with the code of the answer, cut short after it: the answer
    // of a refused command is the snapshot of the configuration of the host, which is both long
    // and carries the credential material of the host.
    EXPECT_EQ(rows.at(0).detail, "invalid_data: the value is out of range");
    EXPECT_EQ(rows.at(1).state, ProfileStorage::kStateApplied);
}

//--------------------------------------------------------------------------------------------------
// The profile is changed while its command is on its way: the answer of the older version says
// nothing about the version the queue waits for now, so it is dropped and the row stays pending.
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

    const QList<ProfileStorage::ApplyState> rows = statesOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().version, 2);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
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
