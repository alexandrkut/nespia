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

#include "router/storage/profile_storage.h"

#include <utility>

#include <QHash>
#include <QSet>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include "base/sql/sql_database.h"
#include "proto/router_constants.h"

namespace {

// The payload of a host_config profile: one of the two sections the host reads.
constexpr char kConfigPayload[] =
    R"({"database":{"tcp_port":8060},"system":{"update_channel":"stable"}})";

// |id| is left empty for the profiles that go into the database - the storage assigns those -
// and filled in for the lists the pure resolution is fed with, where the id is what the
// assignments point at.
ProfileStorage::Profile makeProfile(const char* kind, const char* name, const char* payload,
                                    const char* id = "")
{
    ProfileStorage::Profile profile;
    profile.id = id;
    profile.kind = kind;
    profile.name = name;
    profile.payload = payload;
    return profile;
}

ProfileStorage::Assignment makeAssignment(const char* profile_id, const char* scope,
                                          const char* scope_id, bool is_default = false)
{
    ProfileStorage::Assignment assignment;
    assignment.profile_id = profile_id;
    assignment.scope = scope;
    assignment.scope_id = scope_id;
    assignment.is_default = is_default;
    return assignment;
}

} // namespace

class ProfileStorageTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());
        ASSERT_TRUE(storage_.open(temp_dir_.path() + "/profiles.db3"));
    }

    std::string addProfile(const char* kind = ProfileStorage::kKindHostConfig,
                           const char* name = "first",
                           const char* payload = kConfigPayload)
    {
        ProfileStorage::Profile profile = makeProfile(kind, name, payload);
        EXPECT_EQ(storage_.add(&profile), proto::router::kErrorOk);
        return profile.id;
    }

    void assign(const ProfileStorage::Assignment& assignment)
    {
        EXPECT_EQ(storage_.assign(assignment), proto::router::kErrorOk);
    }

    QList<ProfileStorage::Profile> profiles()
    {
        QList<ProfileStorage::Profile> list;
        EXPECT_EQ(storage_.list(&list), proto::router::kErrorOk);
        return list;
    }

    QList<ProfileStorage::Assignment> assignments()
    {
        QList<ProfileStorage::Assignment> list;
        EXPECT_EQ(storage_.assignments(&list), proto::router::kErrorOk);
        return list;
    }

    // The rows of one host, the queue and the journal together.
    QList<ProfileStorage::ApplyState> rowsOf(const std::string& host_id)
    {
        QList<ProfileStorage::ApplyState> rows;
        EXPECT_EQ(storage_.statesForHost(host_id, &rows), proto::router::kErrorOk);
        return rows;
    }

    // The row of one host and profile, or a defaulted one - with the failure the test then
    // reports - when there is none.
    ProfileStorage::ApplyState rowOf(const std::string& host_id, const std::string& profile_id)
    {
        const QList<ProfileStorage::ApplyState> rows = rowsOf(host_id);
        for (const ProfileStorage::ApplyState& row : rows)
        {
            if (row.profile_id == profile_id)
                return row;
        }

        ADD_FAILURE() << "no queue row of host " << host_id << " for profile " << profile_id;
        return ProfileStorage::ApplyState();
    }

    QTemporaryDir temp_dir_;
    ProfileStorage storage_;
};

//--------------------------------------------------------------------------------------------------
// The whole life of a profile: it is created with the version 1, the change of the payload raises
// the version and names the author, and the delete takes it out of the list.
TEST_F(ProfileStorageTest, AddListModifyAndDelete)
{
    const std::string id = addProfile();
    ASSERT_FALSE(id.empty());

    const QList<ProfileStorage::Profile> added = profiles();
    ASSERT_EQ(added.size(), 1);
    EXPECT_EQ(added.constFirst().id, id);
    EXPECT_EQ(added.constFirst().kind, ProfileStorage::kKindHostConfig);
    EXPECT_EQ(added.constFirst().name, "first");
    EXPECT_EQ(added.constFirst().payload, kConfigPayload);
    EXPECT_EQ(added.constFirst().version, 1);

    qint64 version = 0;
    const std::string_view changed = storage_.modify(
        id, 1, std::nullopt, std::string(R"({"system":{"update_channel":"beta"}})"), "admin-1",
        &version);
    ASSERT_EQ(changed, proto::router::kErrorOk);
    EXPECT_EQ(version, 2);

    const QList<ProfileStorage::Profile> modified = profiles();
    ASSERT_EQ(modified.size(), 1);
    EXPECT_EQ(modified.constFirst().version, 2);
    EXPECT_EQ(modified.constFirst().payload, R"({"system":{"update_channel":"beta"}})");
    EXPECT_EQ(modified.constFirst().name, "first"); // The name was not part of the change
    EXPECT_EQ(modified.constFirst().updated_by, "admin-1");

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);
    EXPECT_TRUE(profiles().isEmpty());

    // Removing it again is not a silent success: the caller asked for a profile that is not
    // there and deserves to hear it.
    EXPECT_EQ(storage_.remove(id), proto::router::kErrorNotFound);
}

//--------------------------------------------------------------------------------------------------
// An edit built on a snapshot somebody has already changed answers conflict and writes nothing,
// so the change of the first edit is not undone by the second.
TEST_F(ProfileStorageTest, StaleBaseVersionIsRefused)
{
    const std::string id = addProfile();

    qint64 version = 0;
    ASSERT_EQ(storage_.modify(id, 1, std::string("second"), std::nullopt, "admin-1", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);

    qint64 ignored = 0;
    EXPECT_EQ(storage_.modify(id, 1, std::string("third"), std::nullopt, "admin-2", &ignored),
              proto::router::kErrorConflict);

    const QList<ProfileStorage::Profile> stored = profiles();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.constFirst().name, "second");
    EXPECT_EQ(stored.constFirst().version, 2);
    EXPECT_EQ(stored.constFirst().updated_by, "admin-1");
}

//--------------------------------------------------------------------------------------------------
// The name of a profile is unique whatever its kind, the way user names are unique across the
// address book: a create or a rename into a name another profile holds - in the same or in a
// different case - is refused, while the profile's own name is not a conflict against itself.
// The rule is for what comes next: duplicates the file already holds are left alone.
TEST_F(ProfileStorageTest, DuplicateProfileNameIsAlreadyExists)
{
    const std::string first = addProfile(ProfileStorage::kKindHostConfig, "office");
    ASSERT_FALSE(first.empty());

    // The same name in another kind is still the same name.
    {
        ProfileStorage::Profile profile =
            makeProfile(ProfileStorage::kKindCredentials, "office", "[]");
        EXPECT_EQ(storage_.add(&profile), proto::router::kErrorAlreadyExists);
    }

    // The case does not tell two names apart either.
    {
        ProfileStorage::Profile profile =
            makeProfile(ProfileStorage::kKindHostConfig, "OFFICE", kConfigPayload);
        EXPECT_EQ(storage_.add(&profile), proto::router::kErrorAlreadyExists);
    }

    // Neither refusal wrote anything.
    EXPECT_EQ(profiles().size(), 1);

    // Renaming a profile into its own name is not a conflict - the check excludes the row
    // being modified.
    qint64 version = 0;
    EXPECT_EQ(storage_.modify(first, 1, std::string("office"), std::nullopt, "admin-1", &version),
              proto::router::kErrorOk);
    EXPECT_EQ(version, 2);

    // Renaming it into the name of another profile is refused, and the other profile keeps the
    // name it has.
    const std::string second = addProfile(ProfileStorage::kKindHostConfig, "branch");
    ASSERT_FALSE(second.empty());

    qint64 ignored = 0;
    EXPECT_EQ(storage_.modify(second, 1, std::string("Office"), std::nullopt, "admin-2", &ignored),
              proto::router::kErrorAlreadyExists);

    const QList<ProfileStorage::Profile> kept = profiles();
    ASSERT_EQ(kept.size(), 2);
    for (const ProfileStorage::Profile& profile : kept)
    {
        if (profile.id == second)
            EXPECT_EQ(profile.name, "branch");
        else
            EXPECT_EQ(profile.name, "office");
    }
}

//--------------------------------------------------------------------------------------------------
// The resolution is a pure function of the assignments: a host of a space takes the default
// profile of that space, and a profile of another kind is not in the way.
TEST_F(ProfileStorageTest, HostTakesTheDefaultOfItsSpace)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "cfg", kConfigPayload, "cfg"),
        makeProfile(ProfileStorage::kKindCredentials, "users", "[]", "users")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("cfg", ProfileStorage::kScopeSpace, "g1", true)
    };

    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1" }, {},
                                      ProfileStorage::kKindHostConfig),
              "cfg");
    // The credentials profile of the same space is not assigned, so it resolves to nothing.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1" }, {},
                                      ProfileStorage::kKindCredentials),
              std::string());
    // A host of no space at all takes nothing.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h2", {}, {}, ProfileStorage::kKindHostConfig),
              std::string());
}

//--------------------------------------------------------------------------------------------------
// The decision the caller works out from the inheritance flags: a workspace the host does not
// take defaults from contributes nothing - not its own default, not the defaults of the folders
// of it - while the hosts next to it still take them. This is the resolveAll side of the rule;
// the side that reads the flags of the database is ProfileReconcile::noDefaultPlaces.
TEST_F(ProfileStorageTest, AWorkspaceTheHostRefusesContributesNoDefaults)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "folder", kConfigPayload, "folder"),
        makeProfile(ProfileStorage::kKindHostConfig, "ws", kConfigPayload, "ws-cfg")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("folder", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("ws-cfg", ProfileStorage::kScopeWorkspace, "w1", true)
    };

    // The host refuses the defaults of the workspace: both passes give nothing. The workspace
    // id carries the mark of the refusal set, the folder id does not.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1" }, { "w1" },
                                      ProfileStorage::kKindHostConfig,
                                      { "workspace:w1", "g1" }),
              std::string());

    // The host next to it, with no refusal, takes them as before.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h2", { "g1" }, { "w1" },
                                      ProfileStorage::kKindHostConfig),
              "folder");

    // An explicit assignment of the host is never touched by the refusal.
    QList<ProfileStorage::Assignment> with_own = assignments;
    with_own.append(makeAssignment("folder", ProfileStorage::kScopeHost, "h1"));

    EXPECT_EQ(ProfileStorage::resolve(profiles, with_own, "h1", { "g1" }, { "w1" },
                                      ProfileStorage::kKindHostConfig,
                                      { "workspace:w1", "g1" }),
              "folder");
}

//--------------------------------------------------------------------------------------------------
// An assignment of the host itself wins over the folder it sits in.
TEST_F(ProfileStorageTest, ExplicitHostAssignmentBeatsTheSpace)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "folder", kConfigPayload, "folder"),
        makeProfile(ProfileStorage::kKindHostConfig, "own", kConfigPayload, "own")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("folder", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("own", ProfileStorage::kScopeHost, "h1")
    };

    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1" }, {},
                                      ProfileStorage::kKindHostConfig),
              "own");
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h2", { "g1" }, {},
                                      ProfileStorage::kKindHostConfig),
              "folder");
}

//--------------------------------------------------------------------------------------------------
// A host in several folders takes the default of the first folder of the chain that has one: the
// order of the chain is what makes the choice reproducible, not the order the rows are read in.
TEST_F(ProfileStorageTest, TwoSpacesResolveInTheOrderOfTheChain)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "cfg-a", kConfigPayload, "cfg-a"),
        makeProfile(ProfileStorage::kKindHostConfig, "cfg-b", kConfigPayload, "cfg-b")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("cfg-a", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("cfg-b", ProfileStorage::kScopeSpace, "g2", true)
    };

    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1", "g2" }, {},
                                      ProfileStorage::kKindHostConfig),
              "cfg-a");
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g2", "g1" }, {},
                                      ProfileStorage::kKindHostConfig),
              "cfg-b");
    // A folder without a default is stepped over, not treated as an answer of "nothing".
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g0", "g2" }, {},
                                      ProfileStorage::kKindHostConfig),
              "cfg-b");
}

//--------------------------------------------------------------------------------------------------
// Two defaults of one folder still have to resolve the same way every time: the id of the profile
// decides, so the answer does not depend on the order the rows come back in.
TEST_F(ProfileStorageTest, TwoDefaultsOfOneSpaceResolveByProfileId)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "zeta", kConfigPayload, "zeta"),
        makeProfile(ProfileStorage::kKindHostConfig, "alpha", kConfigPayload, "alpha")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("zeta", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("alpha", ProfileStorage::kScopeSpace, "g1", true)
    };

    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1" }, {},
                                      ProfileStorage::kKindHostConfig),
              "alpha");
}

//--------------------------------------------------------------------------------------------------
// The union of a credentials application: every profile that applies to the host, explicit
// assignment first, then the folders in the order of the chain.
TEST_F(ProfileStorageTest, ResolveAllCollectsTheUnionInOrder)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindCredentials, "a", "[]", "cred-a"),
        makeProfile(ProfileStorage::kKindCredentials, "b", "[]", "cred-b"),
        makeProfile(ProfileStorage::kKindCredentials, "own", "[]", "cred-own"),
        makeProfile(ProfileStorage::kKindCredentials, "off", "[]", "cred-off"),
        makeProfile(ProfileStorage::kKindHostConfig, "cfg", kConfigPayload, "cfg-a")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("cred-b", ProfileStorage::kScopeSpace, "g2", true),
        makeAssignment("cred-a", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("cred-own", ProfileStorage::kScopeHost, "h1"),
        makeAssignment("cred-off", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("cfg-a", ProfileStorage::kScopeSpace, "g1", true)
    };

    EXPECT_EQ(ProfileStorage::resolveAll(profiles, assignments, "h1", { "g1", "g2" }, {},
                                         ProfileStorage::kKindCredentials),
              (QList<std::string>{ "cred-own", "cred-a", "cred-off", "cred-b" }));

    // The order follows the chain: with the memberships the other way round the folders swap.
    EXPECT_EQ(ProfileStorage::resolveAll(profiles, assignments, "h1", { "g2", "g1" }, {},
                                         ProfileStorage::kKindCredentials),
              (QList<std::string>{ "cred-own", "cred-b", "cred-a", "cred-off" }));

    // The host that refuses the defaults of its workspaces takes the explicit one alone - the
    // caller passed the refusal, the resolution only follows it.
    EXPECT_EQ(ProfileStorage::resolveAll(profiles, assignments, "h1", { "g1", "g2" }, {},
                                         ProfileStorage::kKindCredentials, { "g1", "g2" }),
              (QList<std::string>{ "cred-own" }));

    // Without the explicit assignment the union is the folders alone.
    EXPECT_EQ(ProfileStorage::resolveAll(profiles, assignments, "h2", { "g1", "g2" }, {},
                                         ProfileStorage::kKindCredentials),
              (QList<std::string>{ "cred-a", "cred-off", "cred-b" }));

    // One profile reached twice - explicitly and by its folder - stands once, at the explicit
    // place.
    const QList<ProfileStorage::Assignment> twice = {
        makeAssignment("cred-a", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("cred-a", ProfileStorage::kScopeHost, "h1")
    };
    EXPECT_EQ(ProfileStorage::resolveAll(profiles, twice, "h1", { "g1" }, {},
                                         ProfileStorage::kKindCredentials),
              (QList<std::string>{ "cred-a" }));

    // The single-winner resolution is the head of the same list - what host_config keeps taking.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1", "g2" }, {},
                                      ProfileStorage::kKindCredentials),
              "cred-own");
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1", "g2" }, {},
                                      ProfileStorage::kKindHostConfig),
              "cfg-a");
}

//--------------------------------------------------------------------------------------------------
// The priority the whole feature stands on: an explicit assignment of the host beats the default
// of its folder, which beats the default of its workspace - and a host at the root of the
// workspace, in no folder at all, is reached by the workspace default alone.
TEST_F(ProfileStorageTest, WorkspaceDefaultLosesToFolderAndHost)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "folder", kConfigPayload, "folder"),
        makeProfile(ProfileStorage::kKindHostConfig, "ws", kConfigPayload, "ws-cfg"),
        makeProfile(ProfileStorage::kKindHostConfig, "own", kConfigPayload, "own"),
        makeProfile(ProfileStorage::kKindCredentials, "cred-folder", "[]", "cred-folder"),
        makeProfile(ProfileStorage::kKindCredentials, "cred-ws", "[]", "cred-ws")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("folder", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("ws-cfg", ProfileStorage::kScopeWorkspace, "w1", true),
        makeAssignment("own", ProfileStorage::kScopeHost, "h1"),
        makeAssignment("cred-folder", ProfileStorage::kScopeSpace, "g1", true),
        makeAssignment("cred-ws", ProfileStorage::kScopeWorkspace, "w1", true)
    };

    // Explicit host, then folder, then workspace.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", { "g1" }, { "w1" },
                                       ProfileStorage::kKindHostConfig),
              "own");
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h2", { "g1" }, { "w1" },
                                       ProfileStorage::kKindHostConfig),
              "folder");

    // At the root of the workspace there is no folder, so the workspace default is the answer.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h2", {}, { "w1" },
                                       ProfileStorage::kKindHostConfig),
              "ws-cfg");

    // No memberships at all: nothing reaches the host.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h2", {}, {},
                                       ProfileStorage::kKindHostConfig),
              std::string());

    // The credentials union keeps the same order: folder defaults before workspace defaults, and
    // a root host takes the workspace one alone.
    EXPECT_EQ(ProfileStorage::resolveAll(profiles, assignments, "h2", { "g1" }, { "w1" },
                                          ProfileStorage::kKindCredentials),
              (QList<std::string>{ "cred-folder", "cred-ws" }));
    EXPECT_EQ(ProfileStorage::resolveAll(profiles, assignments, "h2", {}, { "w1" },
                                          ProfileStorage::kKindCredentials),
              (QList<std::string>{ "cred-ws" }));
}

//--------------------------------------------------------------------------------------------------
// A host in several workspaces takes the default of the first workspace of the chain that has
// one - the membership order, exactly as with folders.
TEST_F(ProfileStorageTest, TwoWorkspacesResolveInTheOrderOfTheChain)
{
    const QList<ProfileStorage::Profile> profiles = {
        makeProfile(ProfileStorage::kKindHostConfig, "cfg-a", kConfigPayload, "cfg-a"),
        makeProfile(ProfileStorage::kKindHostConfig, "cfg-b", kConfigPayload, "cfg-b")
    };
    const QList<ProfileStorage::Assignment> assignments = {
        makeAssignment("cfg-a", ProfileStorage::kScopeWorkspace, "w1", true),
        makeAssignment("cfg-b", ProfileStorage::kScopeWorkspace, "w2", true)
    };

    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", {}, { "w1", "w2" },
                                       ProfileStorage::kKindHostConfig),
              "cfg-a");
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", {}, { "w2", "w1" },
                                       ProfileStorage::kKindHostConfig),
              "cfg-b");
    // A workspace without a default is stepped over.
    EXPECT_EQ(ProfileStorage::resolve(profiles, assignments, "h1", {}, { "w0", "w2" },
                                       ProfileStorage::kKindHostConfig),
              "cfg-b");
}

//--------------------------------------------------------------------------------------------------
// A workspace assignment is a default by definition: without the flag it would quietly mean
// nothing - refused, the default itself stored.
TEST_F(ProfileStorageTest, WorkspaceAssignmentsAreValidated)
{
    const std::string id = addProfile();

    EXPECT_EQ(storage_.assign(makeAssignment(id.c_str(), ProfileStorage::kScopeWorkspace, "w1")),
              proto::router::kErrorInvalidData);

    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeWorkspace, "w1", true));

    const QList<ProfileStorage::Assignment> stored = assignments();
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.constFirst().scope, ProfileStorage::kScopeWorkspace);
    EXPECT_EQ(stored.constFirst().scope_id, "w1");
    EXPECT_TRUE(stored.constFirst().is_default);

    // And the database read resolves through the workspace chain (the root host: no spaces).
    EXPECT_EQ(storage_.resolveForHost("h1", {}, { "w1" }, ProfileStorage::kKindHostConfig), id);
    EXPECT_EQ(storage_.resolveForHost("h1", {}, {}, ProfileStorage::kKindHostConfig),
              std::string());
}

//--------------------------------------------------------------------------------------------------
// Deleting a profile takes its assignments with it: an assignment pointing at nothing would make
// a later profile with the same id inherit somebody else's folder.
TEST_F(ProfileStorageTest, DeletingAProfileDropsItsAssignments)
{
    const std::string id = addProfile();
    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeSpace, "g1", true));
    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeHost, "h1"));
    ASSERT_EQ(assignments().size(), 2);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);
    EXPECT_TRUE(assignments().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The assignment is read back from the database the same way the pure function reads it from a
// list - this is the path phase 2 will call.
TEST_F(ProfileStorageTest, ResolveReadsTheAssignmentsFromTheDatabase)
{
    const std::string id = addProfile();
    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeSpace, "g1", true));

    EXPECT_EQ(storage_.resolveForHost("h1", { "g1" }, {}, ProfileStorage::kKindHostConfig), id);
    EXPECT_EQ(storage_.resolveForHost("h2", { "g1" }, {}, ProfileStorage::kKindCredentials),
              std::string());
    EXPECT_EQ(storage_.resolveForHost("h1", {}, {}, ProfileStorage::kKindHostConfig), std::string());
}

//--------------------------------------------------------------------------------------------------
// An assignment can only point at a profile that exists, and the is_default flag belongs to the
// places that have defaults, to none of the others.
TEST_F(ProfileStorageTest, AssignmentsAreValidated)
{
    EXPECT_EQ(storage_.assign(makeAssignment("missing", ProfileStorage::kScopeSpace, "g1", true)),
              proto::router::kErrorNotFound);

    const std::string id = addProfile();

    EXPECT_EQ(storage_.assign(makeAssignment(id.c_str(), ProfileStorage::kScopeHost, "h1", true)),
              proto::router::kErrorInvalidData);
    EXPECT_EQ(storage_.assign(makeAssignment(id.c_str(), "somewhere", "g1")),
              proto::router::kErrorInvalidData);

    // The two flags of the scopes that are allowed do go through, and the assignment of a place
    // replaces the one that was already there.
    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeSpace, "g1", true));
    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeSpace, "g1", false));
    EXPECT_EQ(assignments().size(), 1);
    EXPECT_FALSE(assignments().constFirst().is_default);
}

//--------------------------------------------------------------------------------------------------
// Dropping an assignment that is not there leaves the caller with what it asked for: gone.
TEST_F(ProfileStorageTest, UnassignIsIdempotent)
{
    const std::string id = addProfile();
    assign(makeAssignment(id.c_str(), ProfileStorage::kScopeSpace, "g1", true));

    EXPECT_EQ(storage_.unassign(id, ProfileStorage::kScopeSpace, "g1"), proto::router::kErrorOk);
    EXPECT_TRUE(assignments().isEmpty());
    EXPECT_EQ(storage_.unassign(id, ProfileStorage::kScopeSpace, "g1"), proto::router::kErrorOk);

    EXPECT_EQ(storage_.unassign(id, "somewhere", "g1"), proto::router::kErrorInvalidData);
}

//--------------------------------------------------------------------------------------------------
// A profile of an unknown kind or without a name is refused at the door: the storage is the last
// place that can tell, and a row nothing can apply is worse than no row.
TEST_F(ProfileStorageTest, AddValidatesKindAndName)
{
    ProfileStorage::Profile unknown_kind = makeProfile("everything", "name", "{}");
    EXPECT_EQ(storage_.add(&unknown_kind), proto::router::kErrorInvalidData);

    ProfileStorage::Profile no_name = makeProfile(ProfileStorage::kKindHostConfig, "", kConfigPayload);
    EXPECT_EQ(storage_.add(&no_name), proto::router::kErrorInvalidData);

    ProfileStorage::Profile twice = makeProfile(ProfileStorage::kKindHostConfig, "same",
                                                kConfigPayload);
    ASSERT_EQ(storage_.add(&twice), proto::router::kErrorOk);

    ProfileStorage::Profile same_id = twice;
    EXPECT_EQ(storage_.add(&same_id), proto::router::kErrorAlreadyExists);

    // The refused second add did not leave a copy behind.
    EXPECT_EQ(profiles().size(), 1);
}

//--------------------------------------------------------------------------------------------------
// The queue of what a host owes: queued, answered, and re-queued only when something changed.
TEST_F(ProfileStorageTest, QueueIsQueuedAndAnswered)
{
    const std::string id = addProfile();

    EXPECT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().version, 1);
    EXPECT_EQ(rows.constFirst().last_attempt, 0);

    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);

    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    EXPECT_TRUE(rows.isEmpty());

    QList<ProfileStorage::ApplyState> all;
    ASSERT_EQ(storage_.statesForHost("h1", &all), proto::router::kErrorOk);
    ASSERT_EQ(all.size(), 1);
    EXPECT_EQ(all.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(all.constFirst().detail, "{}");
    EXPECT_GT(all.constFirst().last_attempt, 0);

    // The same version that is applied is not queued again: the host has it.
    EXPECT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.statesForHost("h1", &all), proto::router::kErrorOk);
    ASSERT_EQ(all.size(), 1);
    EXPECT_EQ(all.constFirst().state, ProfileStorage::kStateApplied);

    // A newer version is, and so is an error of the same one.
    EXPECT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);
    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().version, 2);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().detail, std::string()); // the answer of the last try went

    ASSERT_EQ(storage_.markError("h1", id, 2, "invalid_data"), proto::router::kErrorOk);
    EXPECT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);
    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);

    EXPECT_EQ(storage_.dequeue("h1", id), proto::router::kErrorOk);
    EXPECT_EQ(storage_.statesForHost("h1", &all), proto::router::kErrorOk);
    EXPECT_TRUE(all.isEmpty());
}

 //--------------------------------------------------------------------------------------------------
// The clear of a host: dequeueHost takes the rows of the host and reports how many went, and the
// rows of the other hosts stay. With clear_applied every row goes - the queue and the journal
// together; without it only the work the host never received goes - the rows whose flag says the
// host does not carry the profile - and everything the flag says it carries stays: the applied
// row, and the unapplication queued because it did. A host that had none to drop is not an
// error: the count is simply zero. An empty host id is invalid data.
TEST_F(ProfileStorageTest, DequeueHostDropsTheRowsOfTheHostAlone)
{
    const std::string applied_id = addProfile("host_config", "applied");
    const std::string pending_id = addProfile("host_config", "pending");
    const std::string unapply_id = addProfile("host_config", "unapply");
    const std::string error_id = addProfile("host_config", "error");

    ASSERT_EQ(storage_.enqueue("h1", pending_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h1", applied_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", applied_id, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h1", unapply_id, 1, QStringList()),
              proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h1", error_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h1", error_id, 1, "boom"), proto::router::kErrorOk);

    ASSERT_EQ(storage_.enqueue("h2", pending_id, 1), proto::router::kErrorOk);

    ASSERT_EQ(rowsOf("h1").size(), 4);
    ASSERT_EQ(rowsOf("h2").size(), 1);

    // Without clear_applied: the rows the host never received go - the pending one and the error
    // one, both without the flag - and the applied row stays with the unapplication queued on
    // top of it (the unapplication is created with the flag: a removal is queued because the
    // host carries the profile), the other host untouched.
    qint64 removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h1", false, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 2);

    const QList<ProfileStorage::ApplyState> h1_rows = rowsOf("h1");
    ASSERT_EQ(h1_rows.size(), 2);
    {
        QSet<std::string> left;
        for (const ProfileStorage::ApplyState& row : h1_rows)
            left.insert(row.profile_id);
        EXPECT_TRUE(left.contains(applied_id));
        EXPECT_TRUE(left.contains(unapply_id));
    }

    const QList<ProfileStorage::ApplyState> h2_rows = rowsOf("h2");
    ASSERT_EQ(h2_rows.size(), 1);
    EXPECT_EQ(h2_rows.constFirst().profile_id, pending_id);

    // With clear_applied: everything of the host goes - the applied one and the unapplication
    // with it - and the other host is still untouched.
    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h1", true, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 2);
    EXPECT_TRUE(rowsOf("h1").isEmpty());

    const QList<ProfileStorage::ApplyState> h2_rows_after = rowsOf("h2");
    ASSERT_EQ(h2_rows_after.size(), 1);
    EXPECT_EQ(h2_rows_after.constFirst().profile_id, pending_id);

    // A host that had none to drop is not an error - the count is simply zero.
    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h3", false, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 0);

    // An empty host id is invalid data and takes nothing with it.
    EXPECT_EQ(storage_.dequeueHost(std::string(), false, &removed),
              proto::router::kErrorInvalidData);
    EXPECT_EQ(storage_.dequeueHost(std::string(), true, &removed),
              proto::router::kErrorInvalidData);
    ASSERT_EQ(rowsOf("h2").size(), 1);
}

 //--------------------------------------------------------------------------------------------------
// The clear of a known host and the flag: the rows that carry the profile stay with the host -
// the applied row, the pending and error rows of a newer version queued while it still has the
// old one - because the unapplication owed by a profile removal is sent on that knowledge, and
// the clear must not take it away. The rows the flag says the host never received go: the clear
// takes the work the host never got, and only that.
TEST_F(ProfileStorageTest, DequeueHostKeepsTheRowsTheFlagSaysTheHostCarries)
{
    // (а) applied v1, the profile edited to v2 and re-queued: the pending v2 row carries the
    // flag of the v1 the host has - the clear leaves it, and the delete of the profile still
    // turns it into the unapplication owed on the v1.
    const std::string users_id = addProfile(
        ProfileStorage::kKindCredentials, "users", R"([{"name":"alice"}])");

    ASSERT_EQ(storage_.enqueue("h1", users_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", users_id, 1, "ok", ProfileStorage::kStatePending,
                                   R"([{"name":"alice"}])"),
              proto::router::kErrorOk);

    qint64 version = 0;
    ASSERT_EQ(storage_.modify(users_id, 1, std::nullopt, R"([{"name":"carol"}])", "admin",
                              &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);

    ASSERT_EQ(storage_.enqueue("h1", users_id, 2), proto::router::kErrorOk);
    ASSERT_EQ(rowOf("h1", users_id).state, ProfileStorage::kStatePending);
    ASSERT_TRUE(rowOf("h1", users_id).host_has_profile);

    // The clear of the known host takes nothing: the only row carries the profile.
    qint64 removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h1", false, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 0);
    EXPECT_EQ(rowOf("h1", users_id).state, ProfileStorage::kStatePending);
    EXPECT_TRUE(rowOf("h1", users_id).host_has_profile);

    // The delete of the profile still owes the removal: the pending row with the flag becomes
    // the unapplication carrying the names of the profile as it is now.
    ASSERT_EQ(storage_.remove(users_id), proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", users_id).state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rowOf("h1", users_id).detail, "[\"carol\"]");

    // (б) the work the host never received goes: a pending row and an error row, both without
    // the flag.
    const std::string never_id = addProfile("host_config", "never");
    const std::string failed_id = addProfile("host_config", "failed");

    ASSERT_EQ(storage_.enqueue("h2", never_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h2", failed_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h2", failed_id, 1, "boom"), proto::router::kErrorOk);

    ASSERT_FALSE(rowOf("h2", never_id).host_has_profile);
    ASSERT_FALSE(rowOf("h2", failed_id).host_has_profile);

    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h2", false, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 2);
    EXPECT_TRUE(rowsOf("h2").isEmpty());

    // (в) an error row of a version queued over an application the host has carries the flag:
    // the clear leaves it, the host still owes the removal the flag stands for.
    const std::string carried_id = addProfile(
        ProfileStorage::kKindCredentials, "carried", R"([{"name":"bob"}])");

    ASSERT_EQ(storage_.enqueue("h3", carried_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h3", carried_id, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h3", carried_id, 2), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h3", carried_id, 2, "boom"), proto::router::kErrorOk);
    ASSERT_TRUE(rowOf("h3", carried_id).host_has_profile);

    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h3", false, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 0);
    EXPECT_EQ(rowOf("h3", carried_id).state, ProfileStorage::kStateError);
    EXPECT_TRUE(rowOf("h3", carried_id).host_has_profile);

    // The unapplication queued over an application the host has carries the flag too - the
    // clear leaves it, the removal it owes stays owed.
    const std::string removal_id = addProfile(
        ProfileStorage::kKindCredentials, "removal", R"([{"name":"dave"}])");

    ASSERT_EQ(storage_.enqueue("h4", removal_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h4", removal_id, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h4", removal_id, 1, { "dave" }),
              proto::router::kErrorOk);
    ASSERT_TRUE(rowOf("h4", removal_id).host_has_profile);

    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h4", false, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 0);
    EXPECT_EQ(rowOf("h4", removal_id).state, ProfileStorage::kStateUnapply);

    // (г) the host the router does not know takes every row with it, the flagful ones included:
    // the host is gone, and nothing is owed on its name any more.
    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h3", true, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 1);
    EXPECT_TRUE(rowsOf("h3").isEmpty());

    removed = -1;
    EXPECT_EQ(storage_.dequeueHost("h4", true, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 1);
    EXPECT_TRUE(rowsOf("h4").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The one-config invariant at the storage level: the applied rows of the other host_config
// profiles of a host go with a successful application of its config, the applied row itself
// stays, and the rows that are not applied - and the rows of the other kind, the credentials
// the union carries all at once - stay with the host. The rows of another host are none of it.
TEST_F(ProfileStorageTest, DropOtherAppliedTakesTheStaleConfigsOfTheHost)
{
    const std::string config_a = addProfile("host_config", "a");
    const std::string config_b = addProfile("host_config", "b");
    const std::string config_c = addProfile("host_config", "c");
    const std::string config_d = addProfile("host_config", "d");
    const std::string users_a = addProfile(ProfileStorage::kKindCredentials, "users-a",
                                           R"([{"name":"alice"}])");

    // The applied config the new one replaces, an applied config of the other kind, a pending
    // and an unapplication of the same kind - the work in progress, not the stale journal.
    ASSERT_EQ(storage_.enqueue("h1", config_a, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", config_a, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h1", users_a, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", users_a, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h1", config_c, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h1", config_d, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h1", config_d, 1, QStringList()),
              proto::router::kErrorOk);

    // The row of another host - the same profile, applied there.
    ASSERT_EQ(storage_.enqueue("h2", config_a, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h2", config_a, 1, "ok"), proto::router::kErrorOk);

    qint64 removed = -1;
    EXPECT_EQ(
        storage_.dropOtherApplied("h1", config_b, ProfileStorage::kKindHostConfig, &removed),
        proto::router::kErrorOk);
    EXPECT_EQ(removed, 1);

    // The stale applied row of config_a is gone; the credentials of the union, the pending row
    // and the unapplication row stay - they are not applied rows of the kind - and the other
    // host stays.
    {
        const QList<ProfileStorage::ApplyState> h1_rows = rowsOf("h1");
        ASSERT_EQ(h1_rows.size(), 3);

        QSet<std::string> left;
        for (const ProfileStorage::ApplyState& row : h1_rows)
            left.insert(row.profile_id);
        EXPECT_TRUE(left.contains(users_a));
        EXPECT_TRUE(left.contains(config_c));
        EXPECT_TRUE(left.contains(config_d));
        EXPECT_FALSE(left.contains(config_a));
    }

    ASSERT_EQ(rowsOf("h2").size(), 1);

    // The row of the applied profile itself is never taken: a config applied over the host
    // drops every other applied config of the host, and keeps its own.
    removed = -1;
    EXPECT_EQ(
        storage_.dropOtherApplied("h2", config_a, ProfileStorage::kKindHostConfig, &removed),
        proto::router::kErrorOk);
    EXPECT_EQ(removed, 0);
    ASSERT_EQ(rowsOf("h2").size(), 1);

    // A kind the storage does not know is refused and takes nothing with it.
    removed = -1;
    EXPECT_EQ(storage_.dropOtherApplied("h1", config_b, "no-such-kind", &removed),
              proto::router::kErrorInvalidData);
    EXPECT_EQ(removed, 0);
    ASSERT_EQ(rowsOf("h1").size(), 3);
}

//--------------------------------------------------------------------------------------------------
// The snapshot of the applied version: the answer writes the payload it applied into the row,
// a re-confirm writes the snapshot back as it stands, and a failure - which decides nothing
// about what the host holds - leaves the snapshot alone. The readers carry it with the row.
TEST_F(ProfileStorageTest, TheAppliedPayloadIsTheSnapshotOfTheAppliedVersion)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"}])");

    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);

    ASSERT_EQ(storage_.markApplied("h1", id, 1, "ok", ProfileStorage::kStatePending,
                                   R"([{"name":"alice"}])"),
              proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", id).applied_payload, R"([{"name":"alice"}])");

    // The idempotent re-confirm of the same version writes the very snapshot back.
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "ok", ProfileStorage::kStateApplied,
                                   R"([{"name":"alice"}])"),
              proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", id).applied_payload, R"([{"name":"alice"}])");

    // A newer version fails: the host holds the old one, and the snapshot says so still.
    ASSERT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h1", id, 2, "boom"), proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", id).applied_payload, R"([{"name":"alice"}])");

    // The newer version applies: the snapshot moves to the version the host carries now.
    ASSERT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 2, "ok", ProfileStorage::kStatePending,
                                   R"([{"name":"bob"}])"),
              proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", id).applied_payload, R"([{"name":"bob"}])");

    // The list the journal is built from carries the snapshot with the row.
    QList<ProfileStorage::ApplyState> all;
    ASSERT_EQ(storage_.applyStates(&all), proto::router::kErrorOk);
    ASSERT_EQ(all.size(), 1);
    EXPECT_EQ(all.constFirst().applied_payload, R"([{"name":"bob"}])");
}

//--------------------------------------------------------------------------------------------------
// The snapshot column of a file written before it existed: CREATE TABLE IF NOT EXISTS does not
// add columns to a table that is already there, so opening such a file has to. Nothing is
// backfilled - the rows written before the column existed keep the empty default, and the
// reader that needs the snapshot falls back to the current profile for them - while a new
// application writes the snapshot of its version.
TEST_F(ProfileStorageTest, TheSnapshotColumnIsAddedToAFileWrittenBeforeItExisted)
{
    const QString path = temp_dir_.path() + "/old-snapshot-profiles.db3";

    {
        SqlDatabase old_db;
        ASSERT_TRUE(old_db.open(path));
        ASSERT_TRUE(old_db.exec(
            "CREATE TABLE \"profile_apply_state\" ("
            "\"host_id\" TEXT NOT NULL,"
            "\"profile_id\" TEXT NOT NULL,"
            "\"version\" INTEGER NOT NULL,"
            "\"state\" TEXT NOT NULL,"
            "\"last_attempt\" INTEGER NOT NULL,"
            "\"detail\" TEXT NOT NULL,"
            "\"host_has_profile\" INTEGER NOT NULL DEFAULT 0,"
            "PRIMARY KEY (\"host_id\", \"profile_id\"))"));
        ASSERT_TRUE(old_db.exec(
            "INSERT INTO \"profile_apply_state\" VALUES "
            "('h1','applied',1,'applied',0,'{}',1)"));
        old_db.close();
    }

    ProfileStorage storage;
    ASSERT_TRUE(storage.open(path));

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_TRUE(rows.constFirst().host_has_profile);
    EXPECT_TRUE(rows.constFirst().applied_payload.empty());

    // A new application writes the snapshot of its version.
    ASSERT_EQ(storage.enqueue("h1", "fresh", 1), proto::router::kErrorOk);
    ASSERT_EQ(storage.markApplied("h1", "fresh", 1, "ok", ProfileStorage::kStatePending, "snap"),
              proto::router::kErrorOk);
    ASSERT_EQ(storage.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 2);

    for (const ProfileStorage::ApplyState& row : std::as_const(rows))
    {
        if (row.profile_id == "fresh")
            EXPECT_EQ(row.applied_payload, "snap");
        else
            EXPECT_TRUE(row.applied_payload.empty());
    }
}

//--------------------------------------------------------------------------------------------------
// The prune of the rows of the hosts the router has deleted: every row of every listed host
// goes in one transaction, or none of them - a list that carries an empty id refuses the whole
// prune and rolls the rows of the hosts before it back, and an empty list takes nothing and is
// not an error.
TEST_F(ProfileStorageTest, DequeueHostsTakesTheRowsOfAllTheHostsOrNone)
{
    const std::string id = addProfile("host_config", "cfg");

    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "ok"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h2", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h3", id, 1), proto::router::kErrorOk);

    qint64 removed = -1;
    EXPECT_EQ(storage_.dequeueHosts({ "h1", "h2" }, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 2);
    EXPECT_TRUE(rowsOf("h1").isEmpty());
    EXPECT_TRUE(rowsOf("h2").isEmpty());
    ASSERT_EQ(rowsOf("h3").size(), 1); // the host the list does not name stays

    // An empty id in the list refuses the whole prune: the rows of the hosts before it stay,
    // the transaction rolls back with it.
    ASSERT_EQ(storage_.enqueue("h4", id, 1), proto::router::kErrorOk);
    removed = -1;
    EXPECT_EQ(storage_.dequeueHosts({ "h3", std::string() }, &removed),
              proto::router::kErrorInvalidData);
    EXPECT_EQ(removed, 0);
    ASSERT_EQ(rowsOf("h3").size(), 1);
    ASSERT_EQ(rowsOf("h4").size(), 1);

    // An empty list takes nothing and is not an error.
    removed = -1;
    EXPECT_EQ(storage_.dequeueHosts({}, &removed), proto::router::kErrorOk);
    EXPECT_EQ(removed, 0);
}

//--------------------------------------------------------------------------------------------------
// The re-queue of the force apply: the applied and the errored rows of the listed profiles go
// back to pending with their answers gone, the pending and the unapplication rows are left
// alone, the flag that says the host carries the profile stays - and the count says how many
// rows actually went back, so a second call over the same profiles answers zero.
TEST_F(ProfileStorageTest, RequeueBringsBackTheAppliedAndTheErroredRows)
{
    const std::string applied_id = addProfile("host_config", "applied");
    const std::string error_id = addProfile("host_config", "error");
    const std::string pending_id = addProfile("host_config", "pending");
    const std::string unapply_id = addProfile("host_config", "unapply");
    const std::string missing_id = addProfile("host_config", "missing");

    ASSERT_EQ(storage_.enqueue("h1", applied_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", applied_id, 1, "ok"), proto::router::kErrorOk);

    ASSERT_EQ(storage_.enqueue("h1", error_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h1", error_id, 1, "boom"), proto::router::kErrorOk);

    ASSERT_EQ(storage_.enqueue("h1", pending_id, 1), proto::router::kErrorOk);

    ASSERT_EQ(storage_.enqueueUnapply("h1", unapply_id, 1, QStringList()),
              proto::router::kErrorOk);

    qint64 requeued = -1;
    EXPECT_EQ(storage_.requeue(
                  "h1",
                  { applied_id, error_id, pending_id, unapply_id, missing_id, std::string() },
                  &requeued),
              proto::router::kErrorOk);
    EXPECT_EQ(requeued, 2);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 4); // missing_id has no row of the host: there is nothing for it

    for (const ProfileStorage::ApplyState& row : std::as_const(rows))
    {
        if (row.profile_id == applied_id)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStatePending);
            EXPECT_TRUE(row.detail.empty());       // the answer of the host went with it
            EXPECT_TRUE(row.host_has_profile);     // re-queueing says nothing about the host
            EXPECT_EQ(row.version, 1);
        }
        else if (row.profile_id == error_id)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStatePending);
            EXPECT_TRUE(row.detail.empty());
            EXPECT_FALSE(row.host_has_profile);
        }
        else if (row.profile_id == pending_id)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStatePending);
        }
        else if (row.profile_id == unapply_id)
        {
            EXPECT_EQ(row.state, ProfileStorage::kStateUnapply);
            EXPECT_FALSE(row.detail.empty()); // the names to take off stay recorded
        }
        else
        {
            ADD_FAILURE() << "unexpected row of profile" << row.profile_id;
        }
    }

    // The second call over the same profiles finds nothing left to bring back.
    requeued = -1;
    EXPECT_EQ(storage_.requeue("h1", { applied_id, error_id, pending_id }, &requeued),
              proto::router::kErrorOk);
    EXPECT_EQ(requeued, 0);

    // An empty host id is invalid data; a list without a row of the host is a plain zero.
    EXPECT_EQ(storage_.requeue("", { applied_id }, &requeued), proto::router::kErrorInvalidData);
    EXPECT_EQ(storage_.requeue("h2", { applied_id }, &requeued), proto::router::kErrorOk);
    EXPECT_EQ(requeued, 0);
}

//--------------------------------------------------------------------------------------------------
// An answer about a version the queue has already moved past says nothing about the version it
// is waiting for now, so it is dropped instead of marking the newer one as sent.
TEST_F(ProfileStorageTest, StaleAnswerIsDropped)
{
    const std::string id = addProfile();

    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    // The profile is changed while the command of version 1 is on its way to the host.
    ASSERT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);

    EXPECT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorConflict);
    EXPECT_EQ(storage_.markError("h1", id, 1, "failed"), proto::router::kErrorConflict);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().version, 2);

    // An answer for a row that is not there at all is refused rather than invented.
    EXPECT_EQ(storage_.markApplied("h2", id, 1, "{}"), proto::router::kErrorNotFound);

    // The answer that does belong to the row goes through.
    EXPECT_EQ(storage_.markApplied("h1", id, 2, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateApplied);
    EXPECT_EQ(rows.constFirst().version, 2);
}

//--------------------------------------------------------------------------------------------------
// An answer is taken only from the row in the state its command was sent from: an apply that
// was on its way when the row became an unapplication must not overwrite the removal the row
// owes now - the same version does not make the answer belong to the new state.
TEST_F(ProfileStorageTest, AnswerFromAnotherStateIsRefused)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"}])");

    // The apply command goes out from pending...
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);

    // ...and while it is on its way the profile stops applying: the row owes a removal now,
    // under the same version the answer still carries.
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice" }), proto::router::kErrorOk);

    // The late answers of the apply are refused - neither the success nor the failure may turn
    // the unapplication into something else.
    EXPECT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorConflict);
    EXPECT_EQ(storage_.markError("h1", id, 1, "failed"), proto::router::kErrorConflict);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[\"alice\"]");

    // The refused answers left the row where it was - and it stays in the queue the run reads:
    // an unapplication is work to send exactly like a pending one.
    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);

    // The answer to the unapplication itself - sent from the unapply state - is taken.
    EXPECT_EQ(storage_.markError("h1", id, 1, "host refused", ProfileStorage::kStateUnapply),
              proto::router::kErrorOk);
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateError);

    // After a refused answer the row is not stuck: the reconcile queues it again (an error row
    // is overwritten by the next enqueue, the way any answer that is not "applied" is).
    EXPECT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.pendingForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
}

//--------------------------------------------------------------------------------------------------
// Deleting a profile takes its queue rows with it: a row pointing at nothing would never be
// drained and would show up in the list of the rollout forever.
TEST_F(ProfileStorageTest, DeletingAProfileDropsItsQueueRows)
{
    const std::string id = addProfile();
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);

    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    EXPECT_TRUE(rows.isEmpty());
}

//--------------------------------------------------------------------------------------------------
// An unapplication row waits in the same queue as a pending application, with the user names
// to take off recorded in its detail; applying the profile again overwrites it back to pending.
TEST_F(ProfileStorageTest, UnapplyIsQueuedWithItsUserNames)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"},{"name":"bob"}])");
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);

    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice", "bob" }), proto::router::kErrorOk);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[\"alice\",\"bob\"]");

    QList<ProfileStorage::ApplyState> pending;
    ASSERT_EQ(storage_.pendingForHost("h1", &pending), proto::router::kErrorOk);
    ASSERT_EQ(pending.size(), 1);

    // The profile applies again before the host comes back: the unapplication is superseded.
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStatePending);
    EXPECT_EQ(rows.constFirst().detail, "");
}

//--------------------------------------------------------------------------------------------------
// Deleting a credentials profile queues removals only where they are owed: a host the profile
// was applied to gets an unapplication with the user names recorded, while a host that only
// had the profile queued - it never reached it - keeps no row at all: there is nothing to take
// off, and its names could belong to the manual users of that host.
TEST_F(ProfileStorageTest, DeletingACredentialsProfileQueuesOnlyTheRemovalsItOwed)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"},{"name":"bob"}])");
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueue("h2", id, 1), proto::router::kErrorOk);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(rows.constFirst().detail, "[\"alice\",\"bob\"]");

    // The pending row of h2 - the profile never reached that host - is gone with the profile.
    ASSERT_EQ(storage_.statesForHost("h2", &rows), proto::router::kErrorOk);
    EXPECT_TRUE(rows.isEmpty());
}

//--------------------------------------------------------------------------------------------------
// An error row's content is unknown - the profile may or may not have reached the host - so the
// delete leaves it as it is instead of turning it into a removal nobody can justify; a row that
// is already an unapplication is dropped with the rest of the unsent work, its detail no longer
// backed by a profile that could say what was really applied.
TEST_F(ProfileStorageTest, DeletingAProfileLeavesErrorRowsAndDropsUnapplications)
{
    const std::string error_id = addProfile(ProfileStorage::kKindCredentials, "users",
                                            R"([{"name":"alice"}])");
    ASSERT_EQ(storage_.enqueue("h1", error_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h1", error_id, 1, "invalid_data"), proto::router::kErrorOk);

    // The name is unique whatever the kind now, so the second profile carries a name of its
    // own - the test is about the rows the delete leaves, not about the names.
    const std::string unapply_id = addProfile(ProfileStorage::kKindCredentials, "users-2",
                                              R"([{"name":"bob"}])");
    ASSERT_EQ(storage_.enqueue("h1", unapply_id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h1", unapply_id, 1, { "bob" }), proto::router::kErrorOk);

    ASSERT_EQ(storage_.remove(error_id), proto::router::kErrorOk);
    ASSERT_EQ(storage_.remove(unapply_id), proto::router::kErrorOk);

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage_.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, error_id);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateError);
    EXPECT_EQ(rows.constFirst().detail, "invalid_data");
}

//--------------------------------------------------------------------------------------------------
// The flag column of a file written before it existed: CREATE TABLE IF NOT EXISTS does not add
// columns to a table that is already there, so opening such a file has to. The rows that
// already say the host carries the profile are marked - one that was applied, and one that
// already owes a removal, which exists only because something was applied - while every other
// row starts as one whose host does not: a pending row may never have been sent and an error
// row's content is unknown.
TEST_F(ProfileStorageTest, TheFlagColumnIsAddedToAFileWrittenBeforeItExisted)
{
    const QString path = temp_dir_.path() + "/old-profiles.db3";

    {
        SqlDatabase old_db;
        ASSERT_TRUE(old_db.open(path));
        ASSERT_TRUE(old_db.exec(
            "CREATE TABLE \"profile_apply_state\" ("
            "\"host_id\" TEXT NOT NULL,"
            "\"profile_id\" TEXT NOT NULL,"
            "\"version\" INTEGER NOT NULL,"
            "\"state\" TEXT NOT NULL,"
            "\"last_attempt\" INTEGER NOT NULL,"
            "\"detail\" TEXT NOT NULL,"
            "PRIMARY KEY (\"host_id\", \"profile_id\"))"));
        ASSERT_TRUE(old_db.exec(
            "INSERT INTO \"profile_apply_state\" VALUES "
            "('h1','applied',1,'applied',0,'{}'),"
            "('h1','unapply',1,'unapply',0,'[\"alice\"]'),"
            "('h1','pending',1,'pending',0,''),"
            "('h1','error',1,'error',0,'failed')"));
        old_db.close();
    }

    ProfileStorage storage;
    ASSERT_TRUE(storage.open(path));

    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 4);

    QHash<QString, bool> flag;
    for (const ProfileStorage::ApplyState& row : rows)
        flag.insert(QString::fromStdString(row.profile_id), row.host_has_profile);

    EXPECT_TRUE(flag.value("applied"));
    EXPECT_TRUE(flag.value("unapply"));
    EXPECT_FALSE(flag.value("pending"));
    EXPECT_FALSE(flag.value("error"));

    // A row written after the migration starts as one whose host does not carry the profile.
    ASSERT_EQ(storage.enqueue("h1", "fresh", 1), proto::router::kErrorOk);
    ASSERT_EQ(storage.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 5);

    bool fresh_seen = false;
    for (const ProfileStorage::ApplyState& row : rows)
    {
        if (row.profile_id == "fresh")
        {
            fresh_seen = true;
            EXPECT_FALSE(row.host_has_profile);
        }
    }
    EXPECT_TRUE(fresh_seen);
}

//--------------------------------------------------------------------------------------------------
// The rows of the exclusion a host used to carry: they go when the file is opened, and the
// unapplication rows they queued go with them - the exclusion reads as "the host inherits
// again" now, and a queued removal would have taken the users off right before the next
// reconcile queued the profile again. An unapplication of a pair that never was an exclusion
// stays.
TEST_F(ProfileStorageTest, TheRowsOfTheExclusionAreRemovedByTheMigration)
{
    const QString path = temp_dir_.path() + "/exclusion-profiles.db3";

    {
        SqlDatabase old_db;
        ASSERT_TRUE(old_db.open(path));
        ASSERT_TRUE(old_db.exec(
            "CREATE TABLE \"profiles\" ("
            "\"id\" TEXT PRIMARY KEY,"
            "\"kind\" TEXT NOT NULL,"
            "\"name\" TEXT NOT NULL,"
            "\"payload\" TEXT NOT NULL,"
            "\"version\" INTEGER NOT NULL,"
            "\"updated_by\" TEXT NOT NULL,"
            "\"updated_at\" INTEGER NOT NULL)"));
        ASSERT_TRUE(old_db.exec(
            "CREATE TABLE \"profile_assignments\" ("
            "\"profile_id\" TEXT NOT NULL,"
            "\"scope\" TEXT NOT NULL,"
            "\"scope_id\" TEXT NOT NULL,"
            "\"is_default\" INTEGER NOT NULL,"
            "\"excluded\" INTEGER NOT NULL,"
            "PRIMARY KEY (\"profile_id\", \"scope\", \"scope_id\"))"));
        ASSERT_TRUE(old_db.exec(
            "CREATE TABLE \"profile_apply_state\" ("
            "\"host_id\" TEXT NOT NULL,"
            "\"profile_id\" TEXT NOT NULL,"
            "\"version\" INTEGER NOT NULL,"
            "\"state\" TEXT NOT NULL,"
            "\"last_attempt\" INTEGER NOT NULL,"
            "\"detail\" TEXT NOT NULL,"
            "\"host_has_profile\" INTEGER NOT NULL DEFAULT 0,"
            "PRIMARY KEY (\"host_id\", \"profile_id\"))"));
        ASSERT_TRUE(old_db.exec(
            "INSERT INTO \"profile_assignments\" VALUES "
            "('kept', 'space', 'g1', 1, 0),"
            "('excluded', 'host', 'h1', 0, 1),"
            "('plain', 'host', 'h2', 0, 0)"));
        ASSERT_TRUE(old_db.exec(
            "INSERT INTO \"profile_apply_state\" VALUES "
            "('h1', 'excluded', 1, 'unapply', 0, '[\"alice\"]', 1),"
            "('h1', 'plain', 1, 'unapply', 0, '[\"bob\"]', 1)"));
        old_db.close();
    }

    ProfileStorage storage;
    ASSERT_TRUE(storage.open(path));

    QList<ProfileStorage::Assignment> assignments;
    ASSERT_EQ(storage.assignments(&assignments), proto::router::kErrorOk);
    ASSERT_EQ(assignments.size(), 2);

    QSet<QString> scopes;
    for (const ProfileStorage::Assignment& assignment : assignments)
        scopes.insert(QString::fromStdString(assignment.profile_id));
    EXPECT_TRUE(scopes.contains("kept"));
    EXPECT_TRUE(scopes.contains("plain"));
    EXPECT_FALSE(scopes.contains("excluded"));

    // The unapplication the exclusion queued is gone with it, the other one stays.
    QList<ProfileStorage::ApplyState> rows;
    ASSERT_EQ(storage.statesForHost("h1", &rows), proto::router::kErrorOk);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().profile_id, "plain");
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
}

//--------------------------------------------------------------------------------------------------
// The flag follows what the host was told: a row created from nothing says the host does not
// carry the profile, a successful apply says it does, re-queueing a newer version says nothing
// about the host (it still carries the profile), a failure decides nothing, and a successful
// unapplication says it does not any more.
TEST_F(ProfileStorageTest, TheFlagFollowsWhatTheHostWasTold)
{
    const std::string id = addProfile();

    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    EXPECT_FALSE(rowOf("h1", id).host_has_profile);

    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);
    EXPECT_TRUE(rowOf("h1", id).host_has_profile);

    // The profile is edited and the new version queued: the host still carries the profile.
    ASSERT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", id).state, ProfileStorage::kStatePending);
    EXPECT_TRUE(rowOf("h1", id).host_has_profile);

    // A refused command says nothing about what the host holds - the flag stands.
    ASSERT_EQ(storage_.markError("h1", id, 2, "invalid_data"), proto::router::kErrorOk);
    EXPECT_EQ(rowOf("h1", id).state, ProfileStorage::kStateError);
    EXPECT_TRUE(rowOf("h1", id).host_has_profile);

    // The removal is queued and answered successfully: the host carries nothing any more.
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 2, { "alice" }), proto::router::kErrorOk);
    EXPECT_TRUE(rowOf("h1", id).host_has_profile);

    ASSERT_EQ(storage_.markApplied("h1", id, 2, "{}", ProfileStorage::kStateUnapply),
              proto::router::kErrorOk);
    EXPECT_FALSE(rowOf("h1", id).host_has_profile);
}

//--------------------------------------------------------------------------------------------------
// Deleting a profile keeps a removal that is owed and drops one that is not - the flag is what
// tells the two apart, not the state: both rows stand in "unapply" here, one for a host the
// profile reached and one for a host it never did. Dropping the first would leave its users on
// the host, keeping the second would ask for the removal of users that were never added (and
// whose names could belong to the manual users of that host).
TEST_F(ProfileStorageTest, DeletingAProfileKeepsARemovalThatIsOwedAndDropsOneThatIsNot)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"}])");

    // The host has the profile: applied, then the assignment dropped, so a removal is queued.
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h1", id, 1, { "alice" }), proto::router::kErrorOk);
    ASSERT_EQ(rowOf("h1", id).state, ProfileStorage::kStateUnapply);
    ASSERT_TRUE(rowOf("h1", id).host_has_profile);

    // The host never got it: queued only, and the reconcile queued the same removal for it.
    ASSERT_EQ(storage_.enqueue("h2", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h2", id, 1, { "alice" }), proto::router::kErrorOk);
    ASSERT_EQ(rowOf("h2", id).state, ProfileStorage::kStateUnapply);
    ASSERT_FALSE(rowOf("h2", id).host_has_profile);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);

    // h1 keeps its removal with the names recorded - the run takes alice off when it returns.
    const QList<ProfileStorage::ApplyState> h1_rows = rowsOf("h1");
    ASSERT_EQ(h1_rows.size(), 1);
    EXPECT_EQ(h1_rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(h1_rows.constFirst().detail, "[\"alice\"]");
    EXPECT_TRUE(h1_rows.constFirst().host_has_profile);

    // h2 has nothing to remove: its row goes with the profile.
    EXPECT_TRUE(rowsOf("h2").isEmpty());
}

//--------------------------------------------------------------------------------------------------
// An application that was applied and only re-queued since - the profile was edited while the
// host kept the version it had - is owed a removal when the profile is deleted: the users of
// that version are on the host. Dropping the pending row would leave them there with nothing
// queued to take them off.
TEST_F(ProfileStorageTest, DeletingAProfileTurnsARequeuedApplicationIntoARemoval)
{
    const std::string id = addProfile(ProfileStorage::kKindCredentials, "users",
                                      R"([{"name":"alice"}])");

    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "{}"), proto::router::kErrorOk);

    // The profile is edited: the row is queued again as pending, under a new version, while
    // the host still carries the old one.
    qint64 version = 0;
    ASSERT_EQ(storage_.modify(id, 1, std::nullopt,
                              R"([{"name":"alice"},{"name":"bob"}])", "admin", &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    ASSERT_EQ(storage_.enqueue("h1", id, 2), proto::router::kErrorOk);

    const ProfileStorage::ApplyState queued = rowOf("h1", id);
    ASSERT_EQ(queued.state, ProfileStorage::kStatePending);
    ASSERT_TRUE(queued.host_has_profile);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);

    const QList<ProfileStorage::ApplyState> rows = rowsOf("h1");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_TRUE(rows.constFirst().host_has_profile);
    EXPECT_EQ(rows.constFirst().detail, "[\"alice\",\"bob\"]");
}

//--------------------------------------------------------------------------------------------------
// Deleting a host_config profile does not lose the rows of the hosts it reached: the rows of
// the hosts that carry it become unapplications with the applied snapshot kept for the reset
// (a row queued over an applied version, even an error one, included) and its version stays; the
// rows of hosts that never received the profile go. A row already waiting as an unapplication
// stays as it is.
TEST_F(ProfileStorageTest, DeletingAHostConfigProfileQueuesTheResetOfTheAppliedHosts)
{
    const std::string payload = R"({"database":{"connect_confirmation":true}})";
    const std::string id = addProfile(ProfileStorage::kKindHostConfig, "cfg", payload.c_str());

    // h1: applied at v1 with the snapshot of the applied version.
    ASSERT_EQ(storage_.enqueue("h1", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h1", id, 1, "ok", ProfileStorage::kStatePending, payload),
              proto::router::kErrorOk);

    // h2: queued only, the host never got the profile.
    ASSERT_EQ(storage_.enqueue("h2", id, 1), proto::router::kErrorOk);

    // h3: already an unapplication owed by the host that carries the profile.
    ASSERT_EQ(storage_.enqueue("h3", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h3", id, 1, "ok", ProfileStorage::kStatePending, payload),
              proto::router::kErrorOk);
    ASSERT_EQ(storage_.enqueueUnapply("h3", id, 1, QStringList()), proto::router::kErrorOk);

    // h4: applied at v1 with the snapshot, v2 queued and refused - the flag and the snapshot of
    // the version the host carries stay on the error row.
    ASSERT_EQ(storage_.enqueue("h4", id, 1), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markApplied("h4", id, 1, "ok", ProfileStorage::kStatePending, payload),
              proto::router::kErrorOk);
    qint64 version = 0;
    ASSERT_EQ(storage_.modify(id, 1, std::nullopt, R"({"database":{"tcp_port":8060}})", "admin",
                              &version),
              proto::router::kErrorOk);
    ASSERT_EQ(version, 2);
    ASSERT_EQ(storage_.enqueue("h4", id, 2), proto::router::kErrorOk);
    ASSERT_EQ(storage_.markError("h4", id, 2, "refused"), proto::router::kErrorOk);

    ASSERT_EQ(storage_.remove(id), proto::router::kErrorOk);

    const QList<ProfileStorage::ApplyState> h1_rows = rowsOf("h1");
    ASSERT_EQ(h1_rows.size(), 1);
    EXPECT_EQ(h1_rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(h1_rows.constFirst().detail, "[]");
    EXPECT_EQ(h1_rows.constFirst().version, 1);
    EXPECT_TRUE(h1_rows.constFirst().host_has_profile);
    EXPECT_EQ(h1_rows.constFirst().applied_payload, payload);

    EXPECT_TRUE(rowsOf("h2").isEmpty());

    const QList<ProfileStorage::ApplyState> h3_rows = rowsOf("h3");
    ASSERT_EQ(h3_rows.size(), 1);
    EXPECT_EQ(h3_rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(h3_rows.constFirst().detail, "[]");
    EXPECT_TRUE(h3_rows.constFirst().host_has_profile);

    const QList<ProfileStorage::ApplyState> h4_rows = rowsOf("h4");
    ASSERT_EQ(h4_rows.size(), 1);
    EXPECT_EQ(h4_rows.constFirst().state, ProfileStorage::kStateUnapply);
    EXPECT_EQ(h4_rows.constFirst().detail, "[]");
    EXPECT_EQ(h4_rows.constFirst().version, 2);
    EXPECT_TRUE(h4_rows.constFirst().host_has_profile);
    EXPECT_EQ(h4_rows.constFirst().applied_payload, payload);
}
