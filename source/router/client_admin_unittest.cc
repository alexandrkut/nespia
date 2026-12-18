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
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include "base/peer/host_id.h"
#include "proto/router_constants.h"
#include "router/router_test_base.h"
#include "router/storage/profile_storage.h"

namespace {

QJsonObject parse(const std::string& params)
{
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(params));
    EXPECT_TRUE(doc.isObject());
    return doc.object();
}

} // namespace

//--------------------------------------------------------------------------------------------------
// The router stamps the name of the authenticated session. A client that claims to be somebody
// else must not be able to put its own name in the host's audit trail.
TEST(ClientAdminTest, InitiatorReplacesTheClientSuppliedValue)
{
    const QJsonObject object = parse(ClientAdmin::paramsWithInitiator(
        R"({"initiator":"spoofed","channel":"beta"})", "real-admin"));

    EXPECT_EQ(object.value("initiator").toString(), QStringLiteral("real-admin"));
    EXPECT_EQ(object.value("channel").toString(), QStringLiteral("beta"));
}

//--------------------------------------------------------------------------------------------------
// A command with no params at all still carries the author of the change.
TEST(ClientAdminTest, InitiatorIsAddedToEmptyParams)
{
    const QJsonObject object = parse(ClientAdmin::paramsWithInitiator("", "admin-2"));

    EXPECT_EQ(object.value("initiator").toString(), QStringLiteral("admin-2"));
}

//--------------------------------------------------------------------------------------------------
// Garbage in the params field is not a reason to lose the author of the command.
TEST(ClientAdminTest, InitiatorIsAddedToInvalidJson)
{
    const QJsonObject object = parse(ClientAdmin::paramsWithInitiator("not json", "admin-3"));

    EXPECT_EQ(object.value("initiator").toString(), QStringLiteral("admin-3"));
}

//--------------------------------------------------------------------------------------------------
// The clear of the apply state rows of one host: the work a live host never received, every row
// of a host the router has deleted. The fixture keeps a database of its own with the hosts the
// router knows in it, beside a profile storage with the rows - the way the command layer has
// them: the hosts in router.db3, the queue and the journal in profiles.db3.
class ClearApplyProfilesTest : public RouterTestBase
{
protected:
    void SetUp() override
    {
        RouterTestBase::SetUp();

        ASSERT_TRUE(profile_temp_.isValid());
        ASSERT_TRUE(profiles_.open(profile_temp_.path() + "/profiles.db3"));
    }

    // A profile in the storage, the way the command layer stores one.
    std::string addProfile(const char* kind, const char* name)
    {
        ProfileStorage::Profile profile;
        profile.kind = kind;
        profile.name = name;
        profile.payload = R"({"system":{"update_channel":"stable"}})";
        profile.updated_by = "admin";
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
// An id that is not a host id is refused before anything is read or dropped: the command never
// reaches the storage with a host that cannot be named.
TEST_F(ClearApplyProfilesTest, AnIdThatIsNotAHostIsRefused)
{
    EXPECT_EQ(clearApplyProfiles(db_, profiles_, QJsonObject()).error_code,
              proto::router::kErrorInvalidData);

    EXPECT_EQ(clearApplyProfiles(db_, profiles_, QJsonObject{ { "host_id", "not-a-host" } })
                  .error_code,
              proto::router::kErrorInvalidData);
}

//--------------------------------------------------------------------------------------------------
// The clear of a live host takes the work the host never received and leaves everything the host
// carries: the applied row stays, the newer-version row queued while the host still has the old
// profile stays - its flag says the host carries the profile - and the removal a profile
// deletion queued also stays. The answer names what went and says the applied rows were kept.
TEST_F(ClearApplyProfilesTest, ALiveHostKeepsWhatItCarriesAndTakesWhatItNeverReceived)
{
    const HostId live_host = addHost("hash-clear-live");
    ASSERT_NE(live_host, kInvalidHostId);
    const std::string live = hostIdToString(live_host).toStdString();

    const std::string cfg = addProfile(ProfileStorage::kKindCredentials, "office");

    // The applied row: the host carries the profile, with the snapshot of the applied version.
    ASSERT_EQ(profiles_.enqueue(live, cfg, 1), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(live, cfg, 1, "ok", ProfileStorage::kStatePending,
                                    R"({"users":1})"),
              proto::router::kErrorOk);

    // The newer version queued while the host still has the old one: the flag stays with the
    // row - the clear must not take it.
    ASSERT_EQ(profiles_.enqueue(live, cfg, 2), proto::router::kErrorOk);

    // The work the host never received: a pending row with no profile on the host.
    const std::string never = addProfile(ProfileStorage::kKindCredentials, "guest");
    ASSERT_EQ(profiles_.enqueue(live, never, 1), proto::router::kErrorOk);

    // The removal the host is owed: queued because it carries the profile, so the flag says so
    // and the clear leaves it with the host.
    const std::string owed = addProfile(ProfileStorage::kKindCredentials, "leaver");
    ASSERT_EQ(profiles_.enqueueUnapply(live, owed, 1, QStringList{ "ghost" }),
              proto::router::kErrorOk);

    ASSERT_EQ(statesOf(live).size(), 3);

    const ProfileCommands::Result result = clearApplyProfiles(
        db_, profiles_, QJsonObject{ { "host_id", QString::fromStdString(live) } });
    ASSERT_EQ(result.error_code, proto::router::kErrorOk);

    // One row goes - the never-received pending one. The answer names the host, the count and
    // that the applied rows were kept.
    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(result.result)).object();
    EXPECT_EQ(answer.value("host_id").toString().toStdString(), live);
    EXPECT_EQ(answer.value("removed").toInt(), 1);
    EXPECT_FALSE(answer.value("clear_applied").toBool());

    // What is left: the carried newer version, still pending over the profile the host has, and
    // the owed removal.
    const QList<ProfileStorage::ApplyState> rows = statesOf(live);
    ASSERT_EQ(rows.size(), 2);

    const ProfileStorage::ApplyState* carried = nullptr;
    const ProfileStorage::ApplyState* removal = nullptr;
    for (const ProfileStorage::ApplyState& row : rows)
    {
        if (row.profile_id == cfg)
            carried = &row;
        else if (row.profile_id == owed)
            removal = &row;
    }

    ASSERT_NE(carried, nullptr);
    EXPECT_EQ(carried->state, ProfileStorage::kStatePending);
    EXPECT_EQ(carried->version, 2);
    EXPECT_TRUE(carried->host_has_profile);
    EXPECT_EQ(carried->applied_payload, R"({"users":1})");

    ASSERT_NE(removal, nullptr);
    EXPECT_EQ(removal->state, ProfileStorage::kStateUnapply);
    EXPECT_TRUE(removal->host_has_profile);
}

//--------------------------------------------------------------------------------------------------
// A host the router does not know - deleted, or an id that is nobody's - takes every row with
// it: the applied one included. There is no host left that could carry the profile, so nothing
// is owed on the name any more. The answer says the applied rows were cleared.
TEST_F(ClearApplyProfilesTest, AHostTheRouterDoesNotKnowTakesEveryRow)
{
    const std::string cfg = addProfile(ProfileStorage::kKindCredentials, "office");
    const std::string other = addProfile(ProfileStorage::kKindCredentials, "guest");

    // The rows of a host the router's list has no entry for: applied with a snapshot, a pending
    // row, and a removal queued on the pending row's place.
    const std::string gone = "987654321";
    ASSERT_EQ(profiles_.enqueue(gone, cfg, 1), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(gone, cfg, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.enqueue(gone, other, 2), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.enqueueUnapply(gone, other, 2, QStringList()),
              proto::router::kErrorOk);

    ASSERT_EQ(statesOf(gone).size(), 2);

    const ProfileCommands::Result result = clearApplyProfiles(
        db_, profiles_, QJsonObject{ { "host_id", QString::fromStdString(gone) } });
    ASSERT_EQ(result.error_code, proto::router::kErrorOk);

    const QJsonObject answer =
        QJsonDocument::fromJson(QByteArray::fromStdString(result.result)).object();
    EXPECT_EQ(answer.value("removed").toInt(), 2);
    EXPECT_TRUE(answer.value("clear_applied").toBool());

    EXPECT_TRUE(statesOf(gone).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A storage that cannot be read: the command drops nothing - a read that fails is not a set of
// rows that may go, and the queue it serves stays intact.
TEST_F(ClearApplyProfilesTest, AClosedStorageDropsNothing)
{
    const std::string cfg = addProfile(ProfileStorage::kKindCredentials, "office");
    ASSERT_EQ(profiles_.enqueue("987654321", cfg, 1), proto::router::kErrorOk);

    ProfileStorage closed; // not open: the rows cannot be read from it
    EXPECT_EQ(clearApplyProfiles(db_, closed,
                                 QJsonObject{ { "host_id", "987654321" } })
                  .error_code,
              proto::router::kErrorInternalError);

    EXPECT_EQ(statesOf("987654321").size(), 1);
}
