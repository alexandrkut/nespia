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

#include "router/profile_reconcile.h"

#include <algorithm>

#include <QSet>
#include <QTemporaryDir>
#include <QString>

#include <gtest/gtest.h>

#include "proto/router_constants.h"
#include "router/router_test_base.h"
#include "router/storage/profile_storage.h"

class ProfileReconcileTest : public RouterTestBase
{
protected:
    void SetUp() override
    {
        RouterTestBase::SetUp();

        ASSERT_TRUE(profile_temp_.isValid());
        ASSERT_TRUE(profiles_.open(profile_temp_.path() + "/profiles.db3"));
    }

    // A profile in the storage, the way the command layer stores one.
    std::string addProfile(const char* kind = ProfileStorage::kKindHostConfig,
                           const char* name = "cfg",
                           const char* payload = R"({"system":{"update_channel":"stable"}})")
    {
        ProfileStorage::Profile profile;
        profile.kind = kind;
        profile.name = name;
        profile.payload = payload;
        EXPECT_EQ(profiles_.add(&profile), proto::router::kErrorOk);
        return profile.id;
    }

    void assign(const std::string& profile_id, const char* scope, const std::string& scope_id,
                bool is_default = false)
    {
        ProfileStorage::Assignment assignment;
        assignment.profile_id = profile_id;
        assignment.scope = scope;
        assignment.scope_id = scope_id;
        assignment.is_default = is_default;
        EXPECT_EQ(profiles_.assign(assignment), proto::router::kErrorOk);
    }

    void unassign(const std::string& profile_id, const char* scope, const std::string& scope_id)
    {
        EXPECT_EQ(profiles_.unassign(profile_id, scope, scope_id), proto::router::kErrorOk);
    }

    QList<ProfileStorage::ApplyState> statesOf(const std::string& host_id)
    {
        QList<ProfileStorage::ApplyState> rows;
        EXPECT_EQ(profiles_.statesForHost(host_id, &rows), proto::router::kErrorOk);
        return rows;
    }

    // A group of |parent_id| (0 - at the root of the workspace) with its own id out.
    qint64 addGroup(qint64 workspace_id, qint64 parent_id, const char* name)
    {
        qint64 entry_id = -1;
        EXPECT_EQ(groups_.add(workspace_id, parent_id, name, std::string_view(), &entry_id),
                  proto::router::kErrorOk);
        return entry_id;
    }

    ProfileReconcile& reconcile() { return reconcile_; }

    // The refusal set the way noDefaultPlaces answers it: a workspace id carries the mark of
    // ProfileStorage::kNoDefaultsWorkspacePrefix, a folder id stays bare - the ids of the two
    // tables are counted separately and can come out equal.
    static QSet<QString> expectedRefused(const QStringList& workspace_ids,
                                         const QStringList& folder_ids = {})
    {
        QSet<QString> result;
        for (const QString& id : workspace_ids)
            result.insert(QString(ProfileStorage::kNoDefaultsWorkspacePrefix) + id);
        for (const QString& id : folder_ids)
            result.insert(id);
        return result;
    }

    QTemporaryDir profile_temp_;
    ProfileStorage profiles_;
    ProfileReconcile reconcile_ { db_, profiles_ };
};

//--------------------------------------------------------------------------------------------------
// The chain the resolution walks: the group of the host first, then its parents to the root, one
// chain per membership in the order the memberships were added. A host at the root of a
// workspace sits in no group, so it has no chain and is reached by an assignment of its own only.
TEST_F(ProfileReconcileTest, SpaceChainWalksTheParentsInTheMembershipOrder)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const qint64 parent = addGroup(workspace, 0, "parent");
    const qint64 child = addGroup(workspace, parent, "child");

    const HostId host = addHost("key-1");
    ASSERT_NE(host, kInvalidHostId);
    ASSERT_EQ(moveHost(host, workspace, child), proto::router::kErrorOk);

    EXPECT_EQ(reconcile().spaceChain(host),
              (QStringList{ QString::number(child), QString::number(parent) }));

    // A host at the root of the workspace is in no group.
    const HostId root_host = addHost("key-2");
    ASSERT_NE(root_host, kInvalidHostId);
    ASSERT_EQ(moveHost(root_host, workspace, 0), proto::router::kErrorOk);
    EXPECT_TRUE(reconcile().spaceChain(root_host).isEmpty());

    // A host in two workspaces gets one chain per membership, in the order they were added: the
    // chain of the first membership is walked first, so the nearest folder of the first one wins.
    const qint64 other_workspace = addWorkspace("ws2");
    ASSERT_GT(other_workspace, 0);
    const qint64 other_group = addGroup(other_workspace, 0, "other");

    ASSERT_TRUE(hosts_.addMembership(host, other_workspace, other_group) == proto::router::kErrorOk);

    EXPECT_EQ(reconcile().spaceChain(host),
              (QStringList{ QString::number(child), QString::number(parent),
                            QString::number(other_group) }));
}

//--------------------------------------------------------------------------------------------------
// The second chain: the workspaces of the host in the order its memberships were added, the
// root memberships included - a host at the root of a workspace has no space chain, so this is
// the only chain that reaches it.
TEST_F(ProfileReconcileTest, WorkspaceChainWalksTheMembershipsIncludingTheRoot)
{
    const qint64 workspace = addWorkspace("ws");
    const qint64 other_workspace = addWorkspace("ws2");
    ASSERT_GT(workspace, 0);
    ASSERT_GT(other_workspace, 0);

    const HostId root_host = addHost("key-1");
    ASSERT_NE(root_host, kInvalidHostId);
    ASSERT_EQ(moveHost(root_host, workspace, 0), proto::router::kErrorOk);
    ASSERT_TRUE(hosts_.addMembership(root_host, other_workspace, 0) == proto::router::kErrorOk);

    EXPECT_EQ(reconcile().workspaceChain(root_host),
              (QStringList{ QString::number(workspace), QString::number(other_workspace) }));
    // The companion chain stays empty for a root host, as before.
    EXPECT_TRUE(reconcile().spaceChain(root_host).isEmpty());

    const HostId unassigned = addHost("key-2");
    ASSERT_NE(unassigned, kInvalidHostId);
    EXPECT_TRUE(reconcile().workspaceChain(unassigned).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The workspace default reaches every host of the workspace: the one in a folder (until the
// folder has its own) and the one at its root, which no folder default ever reached.
TEST_F(ProfileReconcileTest, RootHostTakesTheWorkspaceDefault)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 group = addGroup(workspace, 0, "folder");

    const HostId root_host = addHost("key-1");
    const HostId folder_host = addHost("key-2");
    ASSERT_EQ(moveHost(root_host, workspace, 0), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(folder_host, workspace, group), proto::router::kErrorOk);
    const std::string root_text = hostIdToString(root_host).toStdString();
    const std::string folder_text = hostIdToString(folder_host).toStdString();

    const std::string ws_cfg = addProfile(ProfileStorage::kKindHostConfig, "ws-cfg");
    const std::string folder_cfg = addProfile(ProfileStorage::kKindHostConfig, "folder-cfg");
    const std::string ws_users = addProfile(ProfileStorage::kKindCredentials, "ws-users",
                                            R"([{"name":"alice"}])");

    assign(ws_cfg, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(folder_cfg, ProfileStorage::kScopeSpace, std::to_string(group), true);
    assign(ws_users, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    // The hosts a workspace reaches: its root host and its folder host alike.
    const QList<HostId> members = reconcile().hostsOfScope(ProfileStorage::kScopeWorkspace,
                                                           std::to_string(workspace));
    EXPECT_TRUE(members.contains(root_host));
    EXPECT_TRUE(members.contains(folder_host));
    EXPECT_TRUE(reconcile().hostsOfProfile(ws_cfg).contains(root_host));

    reconcile().reconcileHost(root_host);
    reconcile().reconcileHost(folder_host);

    // The root host owes the workspace config and the workspace users; the folder host owes its
    // folder config (the folder beats the workspace) and the same workspace users.
    const QList<ProfileStorage::ApplyState> root_rows = statesOf(root_text);
    ASSERT_EQ(root_rows.size(), 2);
    EXPECT_TRUE(std::any_of(root_rows.begin(), root_rows.end(), [&](const auto& row) {
        return row.profile_id == ws_cfg && row.state == ProfileStorage::kStatePending;
    }));
    EXPECT_TRUE(std::any_of(root_rows.begin(), root_rows.end(), [&](const auto& row) {
        return row.profile_id == ws_users && row.state == ProfileStorage::kStatePending;
    }));

    const QList<ProfileStorage::ApplyState> folder_rows = statesOf(folder_text);
    ASSERT_EQ(folder_rows.size(), 2);
    EXPECT_TRUE(std::any_of(folder_rows.begin(), folder_rows.end(), [&](const auto& row) {
        return row.profile_id == folder_cfg && row.state == ProfileStorage::kStatePending;
    }));
    EXPECT_FALSE(std::any_of(folder_rows.begin(), folder_rows.end(), [&](const auto& row) {
        return row.profile_id == ws_cfg;
    }));

    // And the union source list of the root host is the workspace credentials profile.
    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(root_host);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().id, ws_users);
}

//--------------------------------------------------------------------------------------------------
// Taking the workspace default away is an unassignment like any other: a credentials row becomes
// an unapplication with the users recorded, a config row simply goes.
TEST_F(ProfileReconcileTest, WorkspaceUnassignQueuesTheUnapply)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const HostId root_host = addHost("key-1");
    ASSERT_EQ(moveHost(root_host, workspace, 0), proto::router::kErrorOk);
    const std::string root_text = hostIdToString(root_host).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "ws-users",
                                         R"([{"name":"alice"},{"name":"bob"}])");
    assign(users, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    reconcile().reconcileHost(root_host);
    ASSERT_EQ(statesOf(root_text).size(), 1);

    // The host carries the profile now - it applied the default. Taking the assignment away
    // then owes the removal of its users, which is what queues the unapplication; a row the
    // host never carried goes instead (the take-away-before-it-came case).
    ASSERT_EQ(profiles_.markApplied(root_text, users, 1, "{}"), proto::router::kErrorOk);

    unassign(users, ProfileStorage::kScopeWorkspace, std::to_string(workspace));
    reconcile().reconcileHost(root_host);

    const QList<ProfileStorage::ApplyState> rows = statesOf(root_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, users);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[\"alice\",\"bob\"]");
}

//--------------------------------------------------------------------------------------------------
// The new-host trigger at the reconcile level (the HostWorker reconciles on connect and after a
// host edit, which is what calls this in production): a host that appears in a workspace with a
// default owes it right away, and moving it out again drops the config row.
TEST_F(ProfileReconcileTest, AppearingAndMovingHostsFollowTheWorkspaceDefault)
{
    const qint64 workspace = addWorkspace("ws");
    const qint64 other_workspace = addWorkspace("plain");
    ASSERT_GT(workspace, 0);
    ASSERT_GT(other_workspace, 0);

    const std::string ws_cfg = addProfile();
    assign(ws_cfg, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    // The host appears (registered, then put at the root of the workspace).
    const HostId host = addHost("key-1");
    ASSERT_NE(host, kInvalidHostId);
    const std::string host_text = hostIdToString(host).toStdString();

    reconcile().reconcileHost(host);
    EXPECT_TRUE(statesOf(host_text).isEmpty());

    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, ws_cfg);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);

    // Moved to a workspace without a default: the config row is dropped.
    ASSERT_EQ(moveHost(host, other_workspace, 0), proto::router::kErrorOk);
    reconcile().reconcileHost(host);
    EXPECT_TRUE(statesOf(host_text).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A profile of a folder reaches the hosts of the folders inside it as well - which is what makes
// "a folder inside the hierarchy" work - and the hosts assigned to it by name.
TEST_F(ProfileReconcileTest, HostsOfProfileReachTheSubGroupsAndTheNamedHosts)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const qint64 parent = addGroup(workspace, 0, "parent");
    const qint64 child = addGroup(workspace, parent, "child");

    const HostId in_child = addHost("key-1");
    const HostId in_parent = addHost("key-2");
    const HostId at_root = addHost("key-3");
    ASSERT_EQ(moveHost(in_child, workspace, child), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(in_parent, workspace, parent), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(at_root, workspace, 0), proto::router::kErrorOk);

    const std::string profile_id = addProfile();
    assign(profile_id, ProfileStorage::kScopeSpace, std::to_string(parent), true);

    const QList<HostId> reached = reconcile().hostsOfProfile(profile_id);
    EXPECT_TRUE(reached.contains(in_child));
    EXPECT_TRUE(reached.contains(in_parent));
    // The host at the root of the workspace is in no group of the chain, so a folder does not
    // reach it: it is reached by an assignment of its own.
    EXPECT_FALSE(reached.contains(at_root));

    assign(profile_id, ProfileStorage::kScopeHost, hostIdToString(at_root).toStdString());
    EXPECT_TRUE(reconcile().hostsOfProfile(profile_id).contains(at_root));
}

//--------------------------------------------------------------------------------------------------
// What a mutation does to the queue: a change of the profile queues the new version, an
// assignment queues the hosts it reaches, taking it away drops the rows, and a version that is
// already applied stays applied instead of being sent again.
TEST_F(ProfileReconcileTest, ReconcileQueuesDropsAndKeepsTheRows)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 group = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-1");
    ASSERT_EQ(moveHost(host, workspace, group), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string profile_id = addProfile();

    // Nothing is assigned yet, so nothing is owed.
    reconcile().reconcileHost(host);
    EXPECT_TRUE(statesOf(host_text).isEmpty());

    // An assignment of the folder queues the host of it.
    assign(profile_id, ProfileStorage::kScopeSpace, std::to_string(group), true);
    reconcile().reconcileHost(host);

    QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().version, 1);

    // The answer of the host arrives and the version stays applied through the next reconcile -
    // this is what keeps a profile from being sent again on every change elsewhere.
    ASSERT_EQ(profiles_.markApplied(host_text, profile_id, 1, "{}",
                                    ProfileStorage::kStatePending,
                                    R"({"system":{"update_channel":"stable"}})"),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);
    rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);

    // A change of the profile queues the new version for the same host.
    qint64 version = 0;
    ASSERT_EQ(profiles_.modify(profile_id, 1, std::nullopt,
                               std::string(R"({"system":{"update_channel":"beta"}})"), "admin",
                               &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);

    reconcile().reconcileHost(host);
    rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().version, 2);

    // Taking the assignment away turns the carried row into an unapplication: the settings of
    // the applied snapshot are owed a reset, not silently left behind.
    unassign(profile_id, ProfileStorage::kScopeSpace, std::to_string(group));
    reconcile().reconcileHost(host);

    rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, profile_id);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[]");
    EXPECT_EQ(rows.constFirst().applied_payload,
              R"({"system":{"update_channel":"stable"}})");
}

//--------------------------------------------------------------------------------------------------
// The re-queue a reconcile makes after the profile changed keeps the flag that says the host
// carries it - re-queueing says nothing about what is on the host. Deleting the profile then
// turns that pending row into the removal it owes instead of dropping it, which is the path
// the users of the version the host still holds would otherwise be lost on.
TEST_F(ProfileReconcileTest, ARequeuedApplicationStillKnowsTheHostCarriesTheProfile)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const HostId host = addHost("key-1");
    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string profile_id = addProfile(ProfileStorage::kKindCredentials, "users",
                                              R"([{"name":"alice"}])");
    assign(profile_id, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);
    ASSERT_EQ(profiles_.markApplied(host_text, profile_id, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(statesOf(host_text).size(), 1);
    ASSERT_TRUE(statesOf(host_text).constFirst().host_has_profile);

    // The profile is edited: the reconcile queues the new version for the same host.
    qint64 version = 0;
    ASSERT_EQ(profiles_.modify(profile_id, 1, std::nullopt,
                               std::string(R"([{"name":"alice"},{"name":"bob"}])"), "admin",
                               &version),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    const QList<ProfileStorage::ApplyState> queued = statesOf(host_text);
    ASSERT_EQ(queued.size(), 1);
    EXPECT_EQ(queued.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_TRUE(queued.constFirst().host_has_profile);

    // Deleting the profile turns that row into the removal it owes, with the names recorded.
    ASSERT_EQ(profiles_.remove(profile_id), proto::router::kErrorOk);

    const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_TRUE(rows.constFirst().host_has_profile);
    EXPECT_EQ(rows.constFirst().detail, "[\"alice\",\"bob\"]");
}

//--------------------------------------------------------------------------------------------------
// An assignment on the host itself wins over the folder, and the queue follows the winner: when
// the assignment of the host goes, the host falls back to the folder and owes it again.
TEST_F(ProfileReconcileTest, ReconcileFollowsTheWinnerOfTheResolution)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 group = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-1");
    ASSERT_EQ(moveHost(host, workspace, group), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string folder_profile = addProfile(ProfileStorage::kKindHostConfig, "folder");
    const std::string own_profile = addProfile(ProfileStorage::kKindHostConfig, "own");

    assign(folder_profile, ProfileStorage::kScopeSpace, std::to_string(group), true);
    assign(own_profile, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);

    QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, own_profile);

    // The assignment of the host goes: the folder is what is left, and it takes over.
    unassign(own_profile, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);

    rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, folder_profile);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
}

//--------------------------------------------------------------------------------------------------
// Deleting a profile is read for the hosts it reaches before it goes, and the reconcile of those
// hosts is what clears their rows - the assignments that would tell them apart are gone by then.
TEST_F(ProfileReconcileTest, DeletingAProfileClearsTheRowsOfItsHosts)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 group = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-1");
    ASSERT_EQ(moveHost(host, workspace, group), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string profile_id = addProfile();
    assign(profile_id, ProfileStorage::kScopeSpace, std::to_string(group), true);
    reconcile().reconcileHost(host);
    ASSERT_EQ(statesOf(host_text).size(), 1);

    // The order the command layer uses: the hosts first, then the delete, then the reconcile.
    const QList<HostId> affected = reconcile().hostsOfProfile(profile_id);
    ASSERT_EQ(affected.size(), 1);

    ASSERT_EQ(profiles_.remove(profile_id), proto::router::kErrorOk);
    reconcile().reconcileHosts(affected);

    EXPECT_TRUE(statesOf(host_text).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The kinds do not stand in each other's way: a host can owe a config of one kind and the users
// of another at the same time, and losing one leaves the other alone.
TEST_F(ProfileReconcileTest, EveryKindIsReconciledOnItsOwn)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 group = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-1");
    ASSERT_EQ(moveHost(host, workspace, group), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string config = addProfile(ProfileStorage::kKindHostConfig, "cfg");
    const std::string users =
        addProfile(ProfileStorage::kKindCredentials, "users", R"([{"name":"alice"}])");

    assign(config, ProfileStorage::kScopeSpace, std::to_string(group), true);
    assign(users, ProfileStorage::kScopeSpace, std::to_string(group), true);
    reconcile().reconcileHost(host);

    const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 2);

    // The queue is ordered by profile id, not by the order the profiles were made in.
    QSet<QString> ids;
    for (const ProfileStorage::ApplyState& row : rows)
        ids.insert(QString::fromStdString(row.profile_id));

    EXPECT_TRUE(ids.contains(QString::fromStdString(config)));
    EXPECT_TRUE(ids.contains(QString::fromStdString(users)));
}

//--------------------------------------------------------------------------------------------------
// The credentials of a host in two folders are the union of both folder profiles - and of its
// own explicit assignment - not the winner of one folder alone. A change of the second folder's
// profile re-queues that profile (the applied rows of the others stay), and turning the
// inheritance of one workspace off freezes the defaults it had applied: they stay applied, they
// stay sources of the union, and nothing is removed.
TEST_F(ProfileReconcileTest, CredentialsUnionQueuesEveryApplicableProfile)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 other_workspace = addWorkspace("ws2");
    ASSERT_GT(other_workspace, 0);
    const qint64 first_folder = addGroup(workspace, 0, "first");
    const qint64 second_folder = addGroup(other_workspace, 0, "second");

    const HostId host = addHost("key-1");
    ASSERT_EQ(moveHost(host, workspace, first_folder), proto::router::kErrorOk);
    ASSERT_EQ(hosts_.addMembership(host, other_workspace, second_folder), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string first_users = addProfile(ProfileStorage::kKindCredentials, "first-users",
                                               R"([{"name":"alice"}])");
    const std::string second_users = addProfile(ProfileStorage::kKindCredentials, "second-users",
                                                R"([{"name":"bob"}])");
    const std::string own_users = addProfile(ProfileStorage::kKindCredentials, "own-users",
                                             R"([{"name":"carol"}])");
    const std::string config = addProfile();

    assign(first_users, ProfileStorage::kScopeSpace, std::to_string(first_folder), true);
    assign(second_users, ProfileStorage::kScopeSpace, std::to_string(second_folder), true);
    assign(config, ProfileStorage::kScopeSpace, std::to_string(first_folder), true);
    reconcile().reconcileHost(host);

    // Both folder profiles are queued - the union takes both, where the resolution alone would
    // have kept only the first folder's. The config is still a single row.
    QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 3);

    QSet<QString> pending;
    for (const ProfileStorage::ApplyState& row : rows)
        pending.insert(QString::fromStdString(row.profile_id));
    EXPECT_TRUE(pending.contains(QString::fromStdString(first_users)));
    EXPECT_TRUE(pending.contains(QString::fromStdString(second_users)));
    EXPECT_TRUE(pending.contains(QString::fromStdString(config)));

    // The union was applied: both credential rows say so at version 1, and a reconcile right
    // after queues nothing new - the config row is spent by the same token.
    ASSERT_EQ(profiles_.markApplied(host_text, first_users, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, second_users, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, config, 1, "{}"), proto::router::kErrorOk);
    reconcile().reconcileHost(host);
    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        EXPECT_EQ(row.state, ProfileStorage::kStateApplied);

    // A change of the second folder's profile - the profile that never "won" - re-queues the
    // host: its new version waits pending while the first folder's stays applied.
    qint64 version = 0;
    ASSERT_EQ(profiles_.modify(second_users, 1, std::nullopt,
                               std::string(R"([{"name":"robert"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    reconcile().reconcileHost(host);

    rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 3);
    for (const ProfileStorage::ApplyState& row : rows)
    {
        if (row.profile_id == second_users)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStatePending);
            EXPECT_EQ(row.version, 2);
        }
        else
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
        }
    }

    // Its own explicit assignment joins the union ahead of the folders.
    assign(own_users, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);

    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 3);
    EXPECT_EQ(sources.at(0).id, own_users);
    EXPECT_EQ(sources.at(1).id, first_users);
    EXPECT_EQ(sources.at(2).id, second_users);

    // Disabling the host's inheritance in its first workspace freezes what it had applied from
    // it: the profile of its folder stays applied - the users it put on the host stay the host's
    // users, so they stay a source of the union too - and nothing is removed. The other
    // membership is untouched.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    bool frozen = false;
    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
    {
        if (row.profile_id == first_users)
        {
            frozen = true;
            EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
            EXPECT_EQ(row.version, 1);
        }
    }
    EXPECT_TRUE(frozen);

    const QList<ProfileStorage::Profile> after_freeze = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(after_freeze.size(), 3);
    EXPECT_EQ(after_freeze.at(0).id, own_users);
    EXPECT_EQ(after_freeze.at(1).id, second_users);
    EXPECT_EQ(after_freeze.at(2).id, first_users);

    // Turning the inheritance back on: the frozen row is wanted again at the version it already
    // carries - an idempotent confirmation, it is not sent again - and the defaults are sources
    // of the union in the resolution order once more.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritEnabled),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    const QList<ProfileStorage::Profile> after_enable = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(after_enable.size(), 3);
    EXPECT_EQ(after_enable.at(0).id, own_users);
    EXPECT_EQ(after_enable.at(1).id, first_users);
    EXPECT_EQ(after_enable.at(2).id, second_users);

    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
    {
        if (row.profile_id == first_users)
            EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
    }
}

//--------------------------------------------------------------------------------------------------
// Taking a folder's default away unapplies its profile on the hosts of the folder - except the
// ones that keep the profile by an assignment of their own, and except the ones whose inheritance
// is off, which were never given it. Deleting the profile afterwards unapplies it everywhere it
// was assigned.
TEST_F(ProfileReconcileTest, FolderUnassignAndDeleteQueueUnapplications)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId plain = addHost("key-plain");
    ASSERT_EQ(moveHost(plain, workspace, folder), proto::router::kErrorOk);
    const HostId own = addHost("key-own");
    ASSERT_EQ(moveHost(own, workspace, folder), proto::router::kErrorOk);
    const HostId refusing = addHost("key-refusing");
    ASSERT_EQ(moveHost(refusing, workspace, folder), proto::router::kErrorOk);

    // The third host turned the inheritance of the whole workspace off: nothing of the folder
    // or the workspace reaches it, only what it is assigned by name.
    ASSERT_EQ(hosts_.setMembershipInheritance(refusing, workspace, kInheritDisabled),
              proto::router::kErrorOk);

    const std::string plain_text = hostIdToString(plain).toStdString();
    const std::string own_text = hostIdToString(own).toStdString();
    const std::string refusing_text = hostIdToString(refusing).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "users",
                                         R"([{"name":"alice"},{"name":"bob"}])");

    assign(users, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(users, ProfileStorage::kScopeHost, own_text);

    for (const HostId host : { plain, own, refusing })
        reconcile().reconcileHost(host);

    // Applied everywhere it applies: plain and own have it, the refusing one never got a row.
    for (const std::string& host_text : { plain_text, own_text })
    {
        ASSERT_EQ(profiles_.markApplied(host_text, users, 1, "{}"), proto::router::kErrorOk);
    }
    EXPECT_TRUE(statesOf(refusing_text).isEmpty());

    // The folder default goes: plain is owed the unapplication (with the profile's user names
    // recorded), own keeps its explicit assignment and stays applied, refusing is untouched.
    unassign(users, ProfileStorage::kScopeSpace, std::to_string(folder));

    reconcile().reconcileHost(plain);
    reconcile().reconcileHost(own);
    reconcile().reconcileHost(refusing);

    const QList<ProfileStorage::ApplyState> plain_rows = statesOf(plain_text);
    ASSERT_EQ(plain_rows.size(), 1);
    EXPECT_EQ(plain_rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(plain_rows.constFirst().detail, "[\"alice\",\"bob\"]");

    const QList<ProfileStorage::ApplyState> own_rows = statesOf(own_text);
    ASSERT_EQ(own_rows.size(), 1);
    EXPECT_EQ(own_rows.constFirst().state, ProfileStorage::kStateApplied);

    EXPECT_TRUE(statesOf(refusing_text).isEmpty());

    // Deleting the profile leaves both removals queued: own's applied row becomes one, and the
    // unapplication plain already owes stays as it is - its flag says the host carries the
    // profile (the folder default went after the host had it), so dropping it would leave alice
    // and bob on that host with nothing left to take them off. Only a row whose host never got
    // the profile is dropped with the profile.
    const QList<HostId> affected = reconcile().hostsOfProfile(users);
    ASSERT_EQ(profiles_.remove(users), proto::router::kErrorOk);
    reconcile().reconcileHosts(affected);

    const QList<ProfileStorage::ApplyState> own_after = statesOf(own_text);
    ASSERT_EQ(own_after.size(), 1);
    EXPECT_EQ(own_after.constFirst().state, ProfileStorage::kStateUnapply);

    const QList<ProfileStorage::ApplyState> plain_after = statesOf(plain_text);
    ASSERT_EQ(plain_after.size(), 1);
    EXPECT_EQ(plain_after.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(plain_after.constFirst().detail, "[\"alice\",\"bob\"]");
    EXPECT_TRUE(plain_after.constFirst().host_has_profile);
}

//--------------------------------------------------------------------------------------------------
// The repro from the stand: a host that carried the workspace defaults is moved into a folder
// with the inheritance off. The defaults of the place it left are cut from it now - the folder
// is the cut, the workspace stands above it - so they come off the host: the credentials row
// becomes an unapplication with the names of its users, the applied config row becomes an
// unapplication resetting the settings of its snapshot. The freeze is a rule about the flags
// and a move is not a flag, so the move reconciles with it off; the same rows left frozen by a
// flag action (the default) is what the flag actions still do.
TEST_F(ProfileReconcileTest, MovingAHostIntoADisabledFolderUnappliesTheWorkspaceDefaults)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    // The folder the host is moved into, with the inheritance off: it cuts the workspace
    // defaults from the host once the host sits in it.
    const qint64 folder = addGroup(workspace, 0, "2");
    ASSERT_GT(folder, 0);
    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);

    const HostId host = addHost("key-1");
    ASSERT_NE(host, kInvalidHostId);
    // The host starts at the root of the workspace: no group, so the workspace defaults reach it.
    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "users",
                                         R"([{"name":"alice"},{"name":"bob"}])");
    const std::string config = addProfile(ProfileStorage::kKindHostConfig, "cfg");

    assign(users, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    // The workspace defaults are queued and applied on the host.
    reconcile().reconcileHost(host);
    ASSERT_EQ(profiles_.markApplied(host_text, users, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, config, 1, "{}",
                                    ProfileStorage::kStatePending,
                                    R"({"system":{"update_channel":"stable"}})"),
              proto::router::kErrorOk);

    // The move: the host goes into the disabled folder. The workspace defaults are cut from it
    // now, but they are still reachable as defaults when the flags are ignored - so a reconcile
    // with the freeze on (the flag actions) leaves the applied rows frozen, exactly as before.
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        EXPECT_EQ(row.state, ProfileStorage::kStateApplied)
            << "a flag action must not take the frozen row off the moved host";

    // The move reconciles with the freeze off: the host owes nothing of the place it left, so
    // the credentials row becomes an unapplication with the names of its users and the carried
    // config row becomes one resetting the settings of its snapshot.
    reconcile().reconcileHost(host, /*allow_freeze=*/false);

    const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 2);
    for (const ProfileStorage::ApplyState& row : rows)
    {
        if (row.profile_id == users)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateUnapply);
            EXPECT_EQ(row.detail, "[\"alice\",\"bob\"]");
        }
        else if (row.profile_id == config)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateUnapply);
            EXPECT_EQ(row.detail, "[]");
            EXPECT_EQ(row.applied_payload, R"({"system":{"update_channel":"stable"}})");
        }
        else
        {
            ADD_FAILURE() << "unexpected row of profile" << row.profile_id;
        }
    }
}

//--------------------------------------------------------------------------------------------------
// The rule, end to end on the database: a host that turned the inheritance off takes only what
// it is assigned by name; one carrying the legacy "enabled" reads as auto and is stopped by a
// disabled folder in its chain like every auto host - and turning the folder back on lets it
// take again. The flag of one workspace says nothing about the host's other workspaces.
TEST_F(ProfileReconcileTest, TheInheritanceRuleDecidesWhatDefaultsReachTheHost)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 parent = addGroup(workspace, 0, "parent");
    const qint64 child = addGroup(workspace, parent, "child");

    const HostId h_off = addHost("key-off");
    const HostId h_on = addHost("key-on");
    const HostId h_auto = addHost("key-auto");
    const HostId h_clean = addHost("key-clean");
    ASSERT_EQ(moveHost(h_off, workspace, child), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(h_on, workspace, child), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(h_auto, workspace, child), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(h_clean, workspace, parent), proto::router::kErrorOk);

    ASSERT_EQ(hosts_.setMembershipInheritance(h_off, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    ASSERT_EQ(hosts_.setMembershipInheritance(h_on, workspace, kInheritEnabled),
              proto::router::kErrorOk);
    // h_auto stays auto - the flag of its folder is what decides for it.

    const std::string off_text = hostIdToString(h_off).toStdString();
    const std::string on_text = hostIdToString(h_on).toStdString();
    const std::string auto_text = hostIdToString(h_auto).toStdString();
    const std::string clean_text = hostIdToString(h_clean).toStdString();

    const std::string cfg = addProfile();
    const std::string users =
        addProfile(ProfileStorage::kKindCredentials, "users", R"([{"name":"alice"}])");
    const std::string own = addProfile(ProfileStorage::kKindHostConfig, "own");

    assign(cfg, ProfileStorage::kScopeSpace, std::to_string(parent), true);
    assign(users, ProfileStorage::kScopeSpace, std::to_string(parent), true);
    assign(own, ProfileStorage::kScopeHost, off_text);

    // The folder the three hosts sit in is disabled: the two auto-reading hosts (h_auto, and
    // h_on with its legacy "enabled" flag) take nothing inherited, the explicit assignment of
    // h_off is queued.
    ASSERT_EQ(groups_.setInheritance(child, kInheritDisabled), proto::router::kErrorOk);

    reconcile().reconcileHost(h_off);
    reconcile().reconcileHost(h_on);
    reconcile().reconcileHost(h_auto);
    reconcile().reconcileHost(h_clean);

    QList<ProfileStorage::ApplyState> off_rows = statesOf(off_text);
    ASSERT_EQ(off_rows.size(), 1);
    EXPECT_EQ(off_rows.constFirst().profile_id, own);
    EXPECT_EQ(off_rows.constFirst().state, ProfileStorage::kStatePending);

    // h_on reads as auto: the cut is the disabled folder under it, nothing is inherited.
    QList<ProfileStorage::ApplyState> on_rows = statesOf(on_text);
    ASSERT_TRUE(on_rows.isEmpty());

    EXPECT_TRUE(statesOf(auto_text).isEmpty());

    QList<ProfileStorage::ApplyState> clean_rows = statesOf(clean_text);
    ASSERT_EQ(clean_rows.size(), 2);

    // The folder is enabled again: the auto host takes the defaults like the clean one, and
    // so does h_on - its legacy "enabled" reads as auto, the folder decides for it now.
    ASSERT_EQ(groups_.setInheritance(child, kInheritEnabled), proto::router::kErrorOk);
    reconcile().reconcileHost(h_auto);
    reconcile().reconcileHost(h_on);

    QList<ProfileStorage::ApplyState> auto_rows = statesOf(auto_text);
    ASSERT_EQ(auto_rows.size(), 2);
    QSet<QString> auto_ids;
    for (const ProfileStorage::ApplyState& row : auto_rows)
        auto_ids.insert(QString::fromStdString(row.profile_id));
    EXPECT_TRUE(auto_ids.contains(QString::fromStdString(cfg)));
    EXPECT_TRUE(auto_ids.contains(QString::fromStdString(users)));

    QList<ProfileStorage::ApplyState> on_rows_back = statesOf(on_text);
    ASSERT_EQ(on_rows_back.size(), 2);
    QSet<QString> on_ids_back;
    for (const ProfileStorage::ApplyState& row : on_rows_back)
        on_ids_back.insert(QString::fromStdString(row.profile_id));
    EXPECT_TRUE(on_ids_back.contains(QString::fromStdString(cfg)));
    EXPECT_TRUE(on_ids_back.contains(QString::fromStdString(users)));

    // And the legacy "enabled" reads as auto under a disabled folder again: the host is cut
    // like every auto one - its explicit assignment still wins the host_config resolution,
    // but the workspace users do not come back.
    ASSERT_EQ(groups_.setInheritance(child, kInheritDisabled), proto::router::kErrorOk);
    ASSERT_EQ(hosts_.setMembershipInheritance(h_off, workspace, kInheritEnabled),
              proto::router::kErrorOk);
    ASSERT_EQ(hosts_.setMembershipInheritance(h_on, workspace, kInheritAuto),
              proto::router::kErrorOk);
    reconcile().reconcileHost(h_off);
    reconcile().reconcileHost(h_on);

    off_rows = statesOf(off_text);
    ASSERT_EQ(off_rows.size(), 1);
    EXPECT_EQ(off_rows.constFirst().profile_id, own);
    EXPECT_EQ(off_rows.constFirst().state, ProfileStorage::kStatePending);

    // h_on is auto now, and the folder is disabled again: the defaults it owed are refused
    // again. It never carried them - the rows were queued and the apply never ran - so they
    // go instead of becoming unapplications: there are no users on the host to take off.
    on_rows = statesOf(on_text);
    ASSERT_TRUE(on_rows.isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The rule from the stand, end to end on the database: a folder with the inheritance off keeps
// passing its own default profiles down to its hosts and stops only what stands above it - the
// folders over it and the workspace. The host of the folder takes "test" of the folder and not
// "admin" of the workspace.
TEST_F(ProfileReconcileTest, ADisabledFolderStopsOnlyWhatStandsAboveIt)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "2");

    const HostId host = addHost("key-repro");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);

    const std::string folder_default =
        addProfile(ProfileStorage::kKindCredentials, "test", R"([{"name":"alice"}])");
    const std::string workspace_default =
        addProfile(ProfileStorage::kKindCredentials, "admin", R"([{"name":"bob"}])");

    assign(folder_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(workspace_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace),
           true);

    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);

    // The folder is the cut point: the workspace above it is refused, the folder itself is
    // not - that is what keeps its own defaults coming.
    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) }));

    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().name, "test");
}

//--------------------------------------------------------------------------------------------------
// Two disabled folders in one chain: the nearest one to the host is the cut point, and it
// takes the rest of them with everything else above it - a disabled folder higher up does not
// spare the chain below it, and enabling the nearest one hands the cut to the next one up.
TEST_F(ProfileReconcileTest, TheNearestDisabledFolderIsTheCutPoint)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 parent = addGroup(workspace, 0, "parent");
    const qint64 child = addGroup(workspace, parent, "child");

    const HostId host = addHost("key-chain");
    ASSERT_EQ(moveHost(host, workspace, child), proto::router::kErrorOk);

    const std::string leaf_default =
        addProfile(ProfileStorage::kKindCredentials, "leaf", R"([{"name":"leaf"}])");
    const std::string branch_default =
        addProfile(ProfileStorage::kKindCredentials, "branch", R"([{"name":"branch"}])");
    const std::string workspace_default =
        addProfile(ProfileStorage::kKindCredentials, "admin", R"([{"name":"admin"}])");

    assign(leaf_default, ProfileStorage::kScopeSpace, std::to_string(child), true);
    assign(branch_default, ProfileStorage::kScopeSpace, std::to_string(parent), true);
    assign(workspace_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace),
           true);

    // Both folders disabled: the nearest (child) cuts, the parent over it is refused with the
    // workspace, and the child keeps passing its own default on.
    ASSERT_EQ(groups_.setInheritance(parent, kInheritDisabled), proto::router::kErrorOk);
    ASSERT_EQ(groups_.setInheritance(child, kInheritDisabled), proto::router::kErrorOk);

    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) },
                              { QString::number(parent) }));

    QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().name, "leaf");

    // The nearest folder turned back on: the cut moves up to the parent, which keeps its own
    // default as well now - only the workspace is refused.
    ASSERT_EQ(groups_.setInheritance(child, kInheritEnabled), proto::router::kErrorOk);

    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) }));

    sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 2);
    EXPECT_EQ(sources.at(0).name, "leaf");
    EXPECT_EQ(sources.at(1).name, "branch");
}

//--------------------------------------------------------------------------------------------------
// The personal state of the host under the new rule: the legacy "enabled" (1) no longer
// overrides the folders - it reads as auto, the default inheritance, and the cut stands where
// the folders say. Only the personal refusal (2) takes everything away, the defaults of the
// folder it sits in included.
TEST_F(ProfileReconcileTest, ThePersonalEnabledStateReadsAsAuto)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-personal");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);

    const std::string folder_default =
        addProfile(ProfileStorage::kKindCredentials, "test", R"([{"name":"alice"}])");
    const std::string workspace_default =
        addProfile(ProfileStorage::kKindCredentials, "admin", R"([{"name":"bob"}])");

    assign(folder_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(workspace_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace),
           true);

    // auto: the cut is the folder, so its own default comes and the workspace one does not.
    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) }));
    QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().name, "test");

    // The legacy "enabled": it reads as auto - the cut stands at the disabled folder, exactly
    // the answer above. The personal "on" is no longer a choice that overrides the folders.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritEnabled),
              proto::router::kErrorOk);
    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) }));
    sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().name, "test");

    // Disabled: nothing comes, the folder's own default included.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) },
                              { QString::number(folder) }));
    EXPECT_TRUE(reconcile().credentialsProfilesOf(host).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The repro from the stand, end to end on the database: the workspace carries the defaults
// ("admin", "test"), the folder "2" inside it has the inheritance off, and its hosts - one
// with the legacy "enabled" flag, one in auto, one with the personal refusal. The defaults of
// the workspace do not reach any of them (the folder is the cut), the folder's own default
// reaches the two that inherit, and the refusing one takes nothing.
TEST_F(ProfileReconcileTest, AWorkspaceDefaultDoesNotReachThroughADisabledFolder)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "2");

    const HostId h_legacy = addHost("key-repro-legacy");
    const HostId h_auto = addHost("key-repro-auto");
    const HostId h_off = addHost("key-repro-off");
    ASSERT_EQ(moveHost(h_legacy, workspace, folder), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(h_auto, workspace, folder), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(h_off, workspace, folder), proto::router::kErrorOk);

    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);
    ASSERT_EQ(hosts_.setMembershipInheritance(h_legacy, workspace, kInheritEnabled),
              proto::router::kErrorOk);
    ASSERT_EQ(hosts_.setMembershipInheritance(h_off, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    // h_auto stays auto - the flag of the folder is what decides for it.

    const std::string admin =
        addProfile(ProfileStorage::kKindCredentials, "admin", R"([{"name":"bob"}])");
    const std::string test =
        addProfile(ProfileStorage::kKindCredentials, "test", R"([{"name":"alice"}])");
    const std::string folder_default =
        addProfile(ProfileStorage::kKindCredentials, "own", R"([{"name":"carol"}])");

    assign(admin, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(test, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(folder_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);

    // The cut is the folder: the workspace is refused for all three - the legacy flag of
    // h_legacy does not take it back - and the folder itself is not refused. The refusing one
    // is refused the whole chain, the folder included.
    EXPECT_EQ(reconcile().noDefaultPlaces(h_legacy),
              expectedRefused({ QString::number(workspace) }));
    EXPECT_EQ(reconcile().noDefaultPlaces(h_auto),
              expectedRefused({ QString::number(workspace) }));
    EXPECT_EQ(reconcile().noDefaultPlaces(h_off),
              expectedRefused({ QString::number(workspace) },
                              { QString::number(folder) }));

    // The two that inherit take the default of the folder alone - "admin" and "test" of the
    // workspace do not come down through the disabled folder.
    QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(h_legacy);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().name, "own");

    sources = reconcile().credentialsProfilesOf(h_auto);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().name, "own");

    // The refusing one takes nothing of the place - not the folder default included.
    EXPECT_TRUE(reconcile().credentialsProfilesOf(h_off).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// Disabling a folder freezes what it used to hand down from above - the workspace defaults -
// on its hosts: the applied rows stay applied, nothing is removed, while its own defaults stay
// applied as wanted: the cut is above the folder, so nothing of it changes for the hosts
// inside.
TEST_F(ProfileReconcileTest, DisablingAFolderFreezesWhatIsAboveItAndKeepsItsOwn)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-queue");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);

    const std::string folder_default =
        addProfile(ProfileStorage::kKindCredentials, "test", R"([{"name":"alice"}])");
    const std::string workspace_default =
        addProfile(ProfileStorage::kKindCredentials, "admin", R"([{"name":"bob"}])");

    assign(folder_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(workspace_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace),
           true);

    const std::string host_text = hostIdToString(host).toStdString();

    reconcile().reconcileHost(host);
    ASSERT_EQ(statesOf(host_text).size(), 2);
    ASSERT_EQ(profiles_.markApplied(host_text, folder_default, 1, "{}"),
              proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, workspace_default, 1, "{}"),
              proto::router::kErrorOk);

    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    QHash<std::string, ProfileStorage::ApplyState> rows;
    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        rows.insert(row.profile_id, row);

    ASSERT_EQ(rows.size(), 2);
    ASSERT_TRUE(rows.contains(folder_default));
    ASSERT_TRUE(rows.contains(workspace_default));

    // The folder default stays applied - it is still wanted, its own default keeps coming -
    // and the workspace one is frozen: applied, refused by the flag, still reachable as a
    // default of the chains, so it stays applied and nothing is taken back.
    EXPECT_EQ(rows.value(folder_default).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.value(workspace_default).state, ProfileStorage::kStateApplied);

    // A reconcile right after queues nothing: both rows are spent at the version the host has.
    reconcile().reconcileHost(host);
    rows.clear();
    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        rows.insert(row.profile_id, row);

    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.value(folder_default).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.value(workspace_default).state, ProfileStorage::kStateApplied);
}

//--------------------------------------------------------------------------------------------------
// Disabling the inheritance of the host itself - the personal refusal - freezes what the host
// had applied from the place: both defaults stay applied, the config row is not dequeued and
// the credentials row is not turned into an unapplication. The union still carries the frozen
// credentials profile - its users stay sources of the next replace_users.
TEST_F(ProfileReconcileTest, DisablingTheHostFreezesTheAppliedDefaults)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-freeze");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "users",
                                         R"([{"name":"alice"}])");
    const std::string config = addProfile();

    assign(users, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);
    ASSERT_EQ(profiles_.markApplied(host_text, users, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, config, 1, "{}"), proto::router::kErrorOk);

    // The personal refusal: nothing of the place reaches the host any more.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    QHash<std::string, ProfileStorage::ApplyState> rows;
    for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        rows.insert(row.profile_id, row);

    // Both rows stay applied - frozen, not removed: no unapplication, no dequeue.
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows.value(users).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.value(config).state, ProfileStorage::kStateApplied);

    // And the union still carries the frozen credentials profile.
    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 1);
    EXPECT_EQ(sources.constFirst().id, users);
}

//--------------------------------------------------------------------------------------------------
// The freeze does not stop the versions: a profile edited while it is frozen does not re-queue
// its row - the host keeps the version it has until the inheritance comes back - and the edit
// that waited during the freeze turns the row into a normal update when the flag is turned back
// on. The default of the disabled folder itself is the other side of the rule: it is still
// wanted (the cut is above the folder), so editing it re-queues right away.
TEST_F(ProfileReconcileTest, EditWhileFrozenWaitsForTheUnfreeze)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-edit-freeze");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string own_default =
        addProfile(ProfileStorage::kKindCredentials, "own", R"([{"name":"alice"}])");
    const std::string above_default =
        addProfile(ProfileStorage::kKindCredentials, "above", R"([{"name":"bob"}])");

    assign(own_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(above_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);
    ASSERT_EQ(profiles_.markApplied(host_text, own_default, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, above_default, 1, "{}"), proto::router::kErrorOk);

    const auto state_of = [&](const std::string& profile_id)
    {
        for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        {
            if (row.profile_id == profile_id)
                return row;
        }
        return ProfileStorage::ApplyState();
    };

    // The folder is disabled: the cut is at the folder - its own default keeps flowing (still
    // wanted), the workspace default above it is refused and frozen. Both rows applied.
    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    EXPECT_EQ(state_of(own_default).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(state_of(above_default).state, ProfileStorage::kStateApplied);

    // The refused profile is edited during the freeze: the row is not re-queued - the host
    // keeps the version it has.
    qint64 version = 0;
    ASSERT_EQ(profiles_.modify(above_default, 1, std::nullopt,
                               std::string(R"([{"name":"robert"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    reconcile().reconcileHost(host);

    EXPECT_EQ(state_of(above_default).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(state_of(above_default).version, 1);

    // The folder's own default is edited during the freeze too: it is still wanted, so the
    // edit re-queues right away.
    ASSERT_EQ(profiles_.modify(own_default, 1, std::nullopt,
                               std::string(R"([{"name":"alicia"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    reconcile().reconcileHost(host);

    EXPECT_EQ(state_of(own_default).state, ProfileStorage::kStatePending);
    EXPECT_EQ(state_of(own_default).version, 2);

    // The inheritance is back: the frozen row is owed the version that waited - a normal
    // update now, the one the edit during the freeze left behind.
    ASSERT_EQ(groups_.setInheritance(folder, kInheritEnabled), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    EXPECT_EQ(state_of(above_default).state, ProfileStorage::kStatePending);
    EXPECT_EQ(state_of(above_default).version, 2);
    EXPECT_EQ(state_of(own_default).state, ProfileStorage::kStatePending);
    EXPECT_EQ(state_of(own_default).version, 2);

    // And the new versions apply like any other.
    ASSERT_EQ(profiles_.markApplied(host_text, above_default, 2, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, own_default, 2, "{}"), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    EXPECT_EQ(state_of(above_default).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(state_of(above_default).version, 2);
    EXPECT_EQ(state_of(own_default).state, ProfileStorage::kStateApplied);
    EXPECT_EQ(state_of(own_default).version, 2);
}

//--------------------------------------------------------------------------------------------------
// The freeze of the credentials and the edit: the union carries the users of the version the
// host has - the snapshot the row kept at the application - not the edited profile, a newer
// version the host never got. Sent from the edited profile, replace_users would take the frozen
// users off the host while the row still says the old version is applied. When the flag comes
// back the owed version is queued and applied, and the snapshot moves to it with the answer.
TEST_F(ProfileReconcileTest, TheFrozenUnionCarriesTheSnapshotNotTheEditedVersion)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-snapshot");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string own_default =
        addProfile(ProfileStorage::kKindCredentials, "own", R"([{"name":"alice"}])");
    const std::string above_default =
        addProfile(ProfileStorage::kKindCredentials, "above", R"([{"name":"bob"}])");

    assign(own_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(above_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);

    // Both applied, the row keeping the payload of the applied version - the snapshot the
    // application writes on a successful answer.
    ASSERT_EQ(profiles_.markApplied(host_text, own_default, 1, "ok",
                                    ProfileStorage::kStatePending,
                                    std::string(R"([{"name":"alice"}])")),
              proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, above_default, 1, "ok",
                                    ProfileStorage::kStatePending,
                                    std::string(R"([{"name":"bob"}])")),
              proto::router::kErrorOk);

    // The folder is disabled: the cut is at the folder - its own default keeps flowing (still
    // wanted), the workspace default above it is refused and frozen.
    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    // Both profiles are edited during the freeze: the refused one keeps the old version in its
    // row (the edit of a freeze does not re-queue), the wanted one is re-queued at once.
    qint64 version = 0;
    ASSERT_EQ(profiles_.modify(above_default, 1, std::nullopt,
                               std::string(R"([{"name":"robert"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    ASSERT_EQ(profiles_.modify(own_default, 1, std::nullopt,
                               std::string(R"([{"name":"alicia"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    reconcile().reconcileHost(host);

    // The union replace_users is built from: the own profile as it stands (alicia, v2 - still
    // wanted), the frozen one as the snapshot keeps it (bob, v1) - not robert, the edited
    // version the host never got.
    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 2);

    for (const ProfileStorage::Profile& source : std::as_const(sources))
    {
        if (source.id == own_default)
        {
            EXPECT_EQ(source.payload, R"([{"name":"alicia"}])");
            EXPECT_EQ(source.version, 2);
        }
        else if (source.id == above_default)
        {
            EXPECT_EQ(source.payload, R"([{"name":"bob"}])");
            EXPECT_EQ(source.version, 1);
        }
        else
        {
            ADD_FAILURE() << "An unexpected profile in the union: " << source.id;
        }
    }

    // The frozen row keeps the version it is applied at and its snapshot.
    {
        bool found = false;
        for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        {
            if (row.profile_id == above_default)
            {
                found = true;
                EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
                EXPECT_EQ(row.version, 1);
                EXPECT_EQ(row.applied_payload, R"([{"name":"bob"}])");
            }
        }
        EXPECT_TRUE(found);
    }

    // The inheritance comes back: the refused profile is owed the version that waited - a
    // normal update now, queued - and applied at it, the snapshot moves to the new version.
    ASSERT_EQ(groups_.setInheritance(folder, kInheritEnabled), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    {
        bool found = false;
        for (const ProfileStorage::ApplyState& row : statesOf(host_text))
        {
            if (row.profile_id == above_default)
            {
                found = true;
                EXPECT_EQ(row.state, ProfileStorage::kStatePending);
                EXPECT_EQ(row.version, 2);
            }
        }
        EXPECT_TRUE(found);
    }

    ASSERT_EQ(profiles_.markApplied(host_text, above_default, 2, "ok",
                                    ProfileStorage::kStatePending,
                                    std::string(R"([{"name":"robert"}])")),
              proto::router::kErrorOk);

    const QList<ProfileStorage::Profile> after = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(after.size(), 2);
    for (const ProfileStorage::Profile& source : std::as_const(after))
    {
        if (source.id == above_default)
        {
            EXPECT_EQ(source.payload, R"([{"name":"robert"}])");
            EXPECT_EQ(source.version, 2);
        }
    }
}

//--------------------------------------------------------------------------------------------------
// A row written before the snapshot existed keeps none: the union falls back to the profile as
// the storage carries it - the way it was read before the snapshot - so a freeze of an old row
// keeps working, and the edited version flows again when the flag comes back.
TEST_F(ProfileReconcileTest, TheFrozenUnionFallsBackToTheCurrentProfileWithoutASnapshot)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-no-snapshot");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string own_default =
        addProfile(ProfileStorage::kKindCredentials, "own", R"([{"name":"alice"}])");
    const std::string above_default =
        addProfile(ProfileStorage::kKindCredentials, "above", R"([{"name":"bob"}])");

    assign(own_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(above_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);

    // Applied without a snapshot - the way a row written before the column existed looks.
    ASSERT_EQ(profiles_.markApplied(host_text, own_default, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, above_default, 1, "ok"), proto::router::kErrorOk);

    ASSERT_EQ(groups_.setInheritance(folder, kInheritDisabled), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    qint64 version = 0;
    ASSERT_EQ(profiles_.modify(above_default, 1, std::nullopt,
                               std::string(R"([{"name":"robert"}])"), "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    reconcile().reconcileHost(host);

    // The frozen one carries the current profile - there is no snapshot to read: the
    // compatibility reading, the profile as the storage holds it.
    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 2);

    for (const ProfileStorage::Profile& source : std::as_const(sources))
    {
        if (source.id == above_default)
        {
            EXPECT_EQ(source.payload, R"([{"name":"robert"}])");
            EXPECT_EQ(source.version, 2);
        }
        else if (source.id == own_default)
        {
            EXPECT_EQ(source.payload, R"([{"name":"alice"}])");
            EXPECT_EQ(source.version, 1);
        }
    }
}

//--------------------------------------------------------------------------------------------------
// The one-config invariant across the freeze: while the host was on the second config - the
// winner after the first workspace's flag went off - the applied row of the first config went
// with its application, the invariant the answer keeps. When the flag comes back the first is
// owed again - queued as a normal update, not skipped as "applied, same version" - and applying
// it takes the second's row: the host is back on the first config. Before the invariant the
// first row stood frozen at the same version, the re-apply was skipped, and the host stayed on
// the second config.
TEST_F(ProfileReconcileTest, ARefrozenConfigIsQueuedAgainWhenTheFlagComesBack)
{
    const qint64 workspace = addWorkspace("ws");
    const qint64 other_workspace = addWorkspace("ws2");
    ASSERT_GT(workspace, 0);
    ASSERT_GT(other_workspace, 0);

    const HostId host = addHost("key-refreeze");
    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    ASSERT_TRUE(hosts_.addMembership(host, other_workspace, 0) == proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    // The config of the first workspace wins while its flag is on - the memberships walk in
    // the order they were added; the config of the second workspace is the one that wins when
    // the first is refused.
    const std::string first_config = addProfile(ProfileStorage::kKindHostConfig, "first");
    const std::string second_config = addProfile(ProfileStorage::kKindHostConfig, "second");
    assign(first_config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(second_config, ProfileStorage::kScopeWorkspace, std::to_string(other_workspace), true);

    reconcile().reconcileHost(host);

    // The first config wins and is applied - the host carries it.
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, first_config);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    }
    ASSERT_EQ(profiles_.markApplied(host_text, first_config, 1, "ok"), proto::router::kErrorOk);

    // The first workspace's flag goes off: its default is refused, the second becomes the
    // winner and is queued - the first row frozen, still applied.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
        ASSERT_EQ(rows.size(), 2);
        for (const ProfileStorage::ApplyState& row : rows)
        {
            if (row.profile_id == first_config)
                EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
            else if (row.profile_id == second_config)
                EXPECT_EQ(row.state, ProfileStorage::kStatePending);
        }
    }

    // Applying the second takes the stale applied row of the first with it - the one-config
    // invariant, what the application answer keeps on a successful application.
    ASSERT_EQ(profiles_.markApplied(host_text, second_config, 1, "ok"), proto::router::kErrorOk);
    qint64 dropped = 0;
    ASSERT_EQ(profiles_.dropOtherApplied(host_text, second_config,
                                         ProfileStorage::kKindHostConfig, &dropped),
              proto::router::kErrorOk);
    EXPECT_EQ(dropped, 1);

    // The flag comes back: the first is owed again - a normal update now, queued, not skipped
    // as "applied, same version"; the second row is frozen.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritEnabled),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
        ASSERT_EQ(rows.size(), 2);
        for (const ProfileStorage::ApplyState& row : rows)
        {
            if (row.profile_id == first_config)
            {
                EXPECT_EQ(row.state, ProfileStorage::kStatePending);
                EXPECT_EQ(row.version, 1);
            }
            else if (row.profile_id == second_config)
                EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
        }
    }

    // And applying the first takes the second's row with it: the host is back on the first
    // config, and only its row stands.
    ASSERT_EQ(profiles_.markApplied(host_text, first_config, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.dropOtherApplied(host_text, first_config,
                                         ProfileStorage::kKindHostConfig, &dropped),
              proto::router::kErrorOk);
    EXPECT_EQ(dropped, 1);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
        ASSERT_EQ(rows.size(), 1);
        EXPECT_EQ(rows.constFirst().profile_id, first_config);
        EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    }
}

//--------------------------------------------------------------------------------------------------
// The same invariant with an explicit assignment over a default: the default is applied, the
// explicit config wins and is applied - the applied row of the default goes with it, the
// freeze keeping it until then; when the explicit assignment is taken off, the default is owed
// again - queued fresh, not skipped.
TEST_F(ProfileReconcileTest, AnExplicitConfigIsQueuedAgainWhenTheExplicitOneIsTakenOff)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const HostId host = addHost("key-explicit");
    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string default_config = addProfile(ProfileStorage::kKindHostConfig, "default");
    const std::string explicit_config = addProfile(ProfileStorage::kKindHostConfig, "explicit",
                                                   R"({"system":{"update_channel":"beta"}})");

    // The default is assigned and applied - the host carries it.
    assign(default_config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    reconcile().reconcileHost(host);
    ASSERT_EQ(profiles_.markApplied(host_text, default_config, 1, "ok",
                                    ProfileStorage::kStatePending,
                                    R"({"system":{"update_channel":"stable"}})"),
              proto::router::kErrorOk);

    // The explicit assignment comes over the default: it wins, the default row is frozen -
    // reachable as a default, refused by nothing but the closer assignment.
    assign(explicit_config, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
        ASSERT_EQ(rows.size(), 2);
        for (const ProfileStorage::ApplyState& row : rows)
        {
            if (row.profile_id == explicit_config)
                EXPECT_EQ(row.state, ProfileStorage::kStatePending);
            else if (row.profile_id == default_config)
                EXPECT_EQ(row.state, ProfileStorage::kStateApplied);
        }
    }

    // Applying the explicit config takes the applied row of the default with it.
    ASSERT_EQ(profiles_.markApplied(host_text, explicit_config, 1, "ok",
                                    ProfileStorage::kStatePending,
                                    R"({"system":{"update_channel":"beta"}})"),
              proto::router::kErrorOk);
    qint64 dropped = 0;
    ASSERT_EQ(profiles_.dropOtherApplied(host_text, explicit_config,
                                         ProfileStorage::kKindHostConfig, &dropped),
              proto::router::kErrorOk);
    EXPECT_EQ(dropped, 1);

    // The explicit assignment is taken off: the default is owed again - queued fresh, its row
    // gone with the application that replaced it; the carried row of the explicit config is
    // not reachable any more and becomes an unapplication (its settings are reset), not dropped.
    unassign(explicit_config, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);
    {
        const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
        ASSERT_EQ(rows.size(), 2);
        for (const ProfileStorage::ApplyState& row : rows)
        {
            if (row.profile_id == default_config)
            {
                EXPECT_EQ(row.state, ProfileStorage::kStatePending);
                EXPECT_EQ(row.version, 1);
            }
            else if (row.profile_id == explicit_config)
            {
                EXPECT_EQ(row.state, ProfileStorage::kStateUnapply);
                EXPECT_EQ(row.detail, "[]");
                EXPECT_EQ(row.applied_payload,
                          R"({"system":{"update_channel":"beta"}})");
            }
            else
            {
                ADD_FAILURE() << "unexpected row of profile" << row.profile_id;
            }
        }
    }
}

//--------------------------------------------------------------------------------------------------
// The move is the one refusal the freeze does not cover: the old defaults are no longer
// reachable through the chains of the host at all, so the rows fall through as before - the
// credentials row becomes an unapplication with the users recorded, the carried config row
// becomes an unapplication resetting the settings of its snapshot.
TEST_F(ProfileReconcileTest, MovingTheHostUnappliesTheOldDefaults)
{
    const qint64 workspace = addWorkspace("ws");
    const qint64 other_workspace = addWorkspace("plain");
    ASSERT_GT(workspace, 0);
    ASSERT_GT(other_workspace, 0);

    const HostId host = addHost("key-move");
    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "users",
                                         R"([{"name":"alice"}])");
    const std::string config = addProfile();

    assign(users, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);
    ASSERT_EQ(profiles_.markApplied(host_text, users, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(profiles_.markApplied(host_text, config, 1, "{}",
                                    ProfileStorage::kStatePending,
                                    R"({"system":{"update_channel":"stable"}})"),
              proto::router::kErrorOk);

    // The host moves to a workspace without defaults: the old ones are unreachable through its
    // chains now - not frozen, the rows fall through.
    ASSERT_EQ(moveHost(host, other_workspace, 0), proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    const QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 2);
    for (const ProfileStorage::ApplyState& row : rows)
    {
        if (row.profile_id == users)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateUnapply);
            EXPECT_EQ(row.detail, "[\"alice\"]");
        }
        else if (row.profile_id == config)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateUnapply);
            EXPECT_EQ(row.detail, "[]");
            EXPECT_EQ(row.applied_payload, R"({"system":{"update_channel":"stable"}})");
        }
        else
        {
            ADD_FAILURE() << "unexpected row of profile" << row.profile_id;
        }
    }
}

//--------------------------------------------------------------------------------------------------
// The freeze concerns applied rows only: a row that was never applied is not frozen. On a
// refusal its rows go the way the delete of the profile sends them - the flag says what the
// host owes: a row the host never carried (it was created from scratch and never applied)
// goes, config and credentials alike. There is nothing to take off, and an unapplication of
// the credentials row would send the removal of users the host may carry by hand.
TEST_F(ProfileReconcileTest, PendingRowsOnRefusalAreNotFrozen)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-pending");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "users",
                                         R"([{"name":"alice"}])");
    const std::string config = addProfile();

    assign(users, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);
    assign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(host);

    QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 2);
    for (const ProfileStorage::ApplyState& row : rows)
        EXPECT_EQ(row.state, ProfileStorage::kStatePending);

    // The host refuses the place before either row was ever sent.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    reconcile().reconcileHost(host);

    EXPECT_TRUE(statesOf(host_text).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A profile assigned and taken away before the host ever came owes nothing: the row the
// reconcile created for it goes instead of becoming an unapplication. The host never carried
// the profile - the flag says so - so there is nothing to take off, and the removal of the
// users would reach users the host may carry by hand. The same rule the delete of the profile
// follows for its flagless rows.
TEST_F(ProfileReconcileTest, AProfileTakenAwayBeforeTheHostCameGoesInsteadOfAnUnapplication)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const HostId host = addHost("key-taken-away");
    ASSERT_EQ(moveHost(host, workspace, 0), proto::router::kErrorOk);
    const std::string host_text = hostIdToString(host).toStdString();

    const std::string users = addProfile(ProfileStorage::kKindCredentials, "users",
                                         R"([{"name":"alice"}])");

    // Assigned while the host is away: the reconcile queues it for the host.
    assign(users, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);

    QList<ProfileStorage::ApplyState> rows = statesOf(host_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_FALSE(rows.constFirst().host_has_profile);

    // Taken away again before the host ever came: the row goes, it does not become an
    // unapplication - when the host comes, its user list is left as it is.
    unassign(users, ProfileStorage::kScopeHost, host_text);
    reconcile().reconcileHost(host);

    EXPECT_TRUE(statesOf(host_text).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A state the column should never hold - written by hand, the column carries no CHECK -
// reads as auto on the router too: the folders of the chain decide, the same reading the
// client's mirror gives an unknown state. A refusal would cut the whole membership of the
// host; the auto reading cuts at the nearest disabled folder instead.
TEST_F(ProfileReconcileTest, AnUnknownInheritanceStateReadsAsAuto)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 parent = addGroup(workspace, 0, "parent");
    const qint64 child = addGroup(workspace, parent, "child");

    const HostId host = addHost("key-unknown-state");
    ASSERT_EQ(moveHost(host, workspace, child), proto::router::kErrorOk);

    // The parent turned the inheritance off above the folder the host sits in.
    ASSERT_EQ(groups_.setInheritance(parent, kInheritDisabled), proto::router::kErrorOk);

    // The row of the host written to a state the storage never writes - the fixture's raw
    // doctor, a second connection to the same file (the database runs in WAL mode): the
    // column carries no CHECK, and the storage only ever writes the three states it knows.
    ASSERT_TRUE(execRaw(QStringLiteral("UPDATE host_workspaces SET inherit_state=7 "
                                       "WHERE host_id=%1 AND workspace_id=%2")
                             .arg(host)
                             .arg(workspace)));

    // Auto: the cut stands at the parent - the workspace is refused, the child keeps its
    // defaults. A refusal would have refused the whole chain, the child included.
    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) }));
}

//--------------------------------------------------------------------------------------------------
// The personal choice taken back: the flag goes to auto and the folders decide for the host
// again - the same thing the Enable button of the section stages now.
TEST_F(ProfileReconcileTest, ThePersonalChoiceGoesBackToAuto)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);
    const qint64 folder = addGroup(workspace, 0, "folder");

    const HostId host = addHost("key-back-to-auto");
    ASSERT_EQ(moveHost(host, workspace, folder), proto::router::kErrorOk);

    const std::string folder_default =
        addProfile(ProfileStorage::kKindCredentials, "test", R"([{"name":"alice"}])");
    const std::string workspace_default =
        addProfile(ProfileStorage::kKindCredentials, "admin", R"([{"name":"bob"}])");

    assign(folder_default, ProfileStorage::kScopeSpace, std::to_string(folder), true);
    assign(workspace_default, ProfileStorage::kScopeWorkspace, std::to_string(workspace),
           true);

    // The host turned the inheritance off by hand: nothing of the place reaches it.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritDisabled),
              proto::router::kErrorOk);
    EXPECT_EQ(reconcile().noDefaultPlaces(host),
              expectedRefused({ QString::number(workspace) },
                              { QString::number(folder) }));
    EXPECT_TRUE(reconcile().credentialsProfilesOf(host).isEmpty());

    // Back to auto - the flag reads 0 again and the folders are what decides: the folder is
    // enabled, so both defaults come.
    ASSERT_EQ(hosts_.setMembershipInheritance(host, workspace, kInheritAuto),
              proto::router::kErrorOk);
    EXPECT_TRUE(reconcile().noDefaultPlaces(host).isEmpty());

    const QList<ProfileStorage::Profile> sources = reconcile().credentialsProfilesOf(host);
    ASSERT_EQ(sources.size(), 2);
    EXPECT_EQ(sources.at(0).name, "test");
    EXPECT_EQ(sources.at(1).name, "admin");
}

//--------------------------------------------------------------------------------------------------
// Unassigning a carried host_config profile queues the reset: the applied row becomes an
// unapplication with the applied snapshot kept (the run builds the reset from it). A row the
// host never got still goes, since there is nothing to reset.
TEST_F(ProfileReconcileTest, UnassigningAnAppliedHostConfigQueuesTheReset)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const HostId applied = addHost("key-applied");
    const HostId never = addHost("key-never");
    ASSERT_EQ(moveHost(applied, workspace, 0), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(never, workspace, 0), proto::router::kErrorOk);
    const std::string applied_text = hostIdToString(applied).toStdString();
    const std::string never_text = hostIdToString(never).toStdString();

    const std::string payload = R"({"database":{"connect_confirmation":true}})";
    const std::string config = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());
    assign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(applied);
    reconcile().reconcileHost(never);
    ASSERT_EQ(profiles_.markApplied(applied_text, config, 1, "ok",
                                    ProfileStorage::kStatePending, payload),
              proto::router::kErrorOk);

    unassign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace));
    reconcile().reconcileHost(applied);
    reconcile().reconcileHost(never);

    const QList<ProfileStorage::ApplyState> rows = statesOf(applied_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, config);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[]");
    EXPECT_EQ(rows.constFirst().applied_payload, payload);
    EXPECT_TRUE(rows.constFirst().host_has_profile);

    // The host that never got the profile has nothing to reset: its row goes.
    EXPECT_TRUE(statesOf(never_text).isEmpty());
}

//--------------------------------------------------------------------------------------------------
// Deleting a host_config profile does not lose the applied rows: the hosts that carry it get an
// unapplication with the snapshot kept for the reset, while the hosts that never got it lose
// their rows with the profile. The reconcile that follows leaves the queued resets in place.
TEST_F(ProfileReconcileTest, DeletingAHostConfigProfileQueuesTheResetOnAppliedHosts)
{
    const qint64 workspace = addWorkspace("ws");
    ASSERT_GT(workspace, 0);

    const HostId applied = addHost("key-applied-delete");
    const HostId never = addHost("key-never-delete");
    ASSERT_EQ(moveHost(applied, workspace, 0), proto::router::kErrorOk);
    ASSERT_EQ(moveHost(never, workspace, 0), proto::router::kErrorOk);
    const std::string applied_text = hostIdToString(applied).toStdString();
    const std::string never_text = hostIdToString(never).toStdString();

    const std::string payload = R"({"system":{"update_channel":"beta"}})";
    const std::string config = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());
    assign(config, ProfileStorage::kScopeWorkspace, std::to_string(workspace), true);

    reconcile().reconcileHost(applied);
    reconcile().reconcileHost(never);
    ASSERT_EQ(profiles_.markApplied(applied_text, config, 1, "ok",
                                    ProfileStorage::kStatePending, payload),
              proto::router::kErrorOk);

    const QList<HostId> affected = reconcile().hostsOfProfile(config);
    ASSERT_EQ(affected.size(), 2);
    ASSERT_EQ(profiles_.remove(config), proto::router::kErrorOk);
    reconcile().reconcileHosts(affected);

    const QList<ProfileStorage::ApplyState> rows = statesOf(applied_text);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, config);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[]");
    EXPECT_EQ(rows.constFirst().applied_payload, payload);
    EXPECT_TRUE(rows.constFirst().host_has_profile);

    EXPECT_TRUE(statesOf(never_text).isEmpty());
}
