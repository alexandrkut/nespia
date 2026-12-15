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

#include "client/desktop/management/router_profile_draft.h"

#include <QJsonArray>

#include <gtest/gtest.h>

namespace {

using Entry = RouterProfileDraft::Entry;
using Operation = RouterProfileDraft::Operation;

//--------------------------------------------------------------------------------------------------
// A staged creation of the credentials profile "office" with one user.
Entry makeAdd(const QString& name = "office")
{
    Entry entry;
    entry.operation = Operation::ADD;
    entry.profile_name = name;
    entry.profile_kind = "credentials";
    entry.params = QJsonObject{ { "kind", "credentials" },
                                { "name", name },
                                { "payload", QJsonArray{ QJsonObject{ { "name", "alice" } } } } };
    entry.users = { "alice" };
    return entry;
}

//--------------------------------------------------------------------------------------------------
// A staged edit of the server profile "p1" (office, version 1) to the users given.
Entry makeModify(const QString& profile_id, const QStringList& users,
                 const QStringList& previous_users, const QString& name = "office")
{
    QJsonArray payload;
    for (const QString& user : users)
        payload.append(QJsonObject{ { "name", user } });

    Entry entry;
    entry.operation = Operation::MODIFY;
    entry.profile_id = profile_id;
    entry.profile_name = name;
    entry.profile_kind = "credentials";
    entry.base_version = 1;
    entry.params = QJsonObject{ { "id", profile_id },
                                { "base_version", 1 },
                                { "name", name },
                                { "payload", payload } };
    entry.users = users;
    entry.previous_users = previous_users;
    return entry;
}

//--------------------------------------------------------------------------------------------------
// A staged assignment (or with |unassign|, its removal) of |profile_id| to one place.
Entry makeAssign(const QString& profile_id, const QString& scope, const QString& scope_id,
                 bool unassign = false, bool excluded = false, const QString& profile_name = "office")
{
    Entry entry;
    entry.operation = unassign ? Operation::UNASSIGN : Operation::ASSIGN;
    entry.profile_id = profile_id;
    entry.profile_name = profile_name;
    entry.profile_kind = "credentials";
    entry.scope = scope;
    entry.scope_id = scope_id;
    entry.is_default = scope == "space";
    entry.excluded = excluded;
    entry.users = { "alice", "bob" };
    return entry;
}

//--------------------------------------------------------------------------------------------------
// A staged deletion of a server profile.
Entry makeDelete(const QString& profile_id = "p1", const QString& name = "office")
{
    Entry entry;
    entry.operation = Operation::REMOVE;
    entry.profile_id = profile_id;
    entry.profile_name = name;
    entry.profile_kind = "credentials";
    entry.users = { "alice", "bob" };
    return entry;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// Staging stages: every operation lands in the draft with the params it will be sent with, and
// nothing has left the client - the list is all there is to check.
TEST(RouterProfileDraftTest, StagingCollectsEveryOperation)
{
    RouterProfileDraft draft;

    draft.stage(makeAdd());
    draft.stage(makeModify("p1", { "alice" }, { "alice" }));
    draft.stage(makeAssign("p1", "space", "g1"));
    draft.stage(makeDelete("p2", "other"));

    ASSERT_EQ(draft.size(), 4);
    EXPECT_FALSE(draft.isEmpty());

    const QList<Entry> ordered = draft.orderedEntries();
    EXPECT_EQ(ordered.at(0).operation, Operation::ADD);
    EXPECT_EQ(ordered.at(1).operation, Operation::MODIFY);

    const QJsonObject add_params = RouterProfileDraft::paramsOf(ordered.at(0));
    EXPECT_EQ(add_params.value("kind").toString(), "credentials");
    EXPECT_EQ(add_params.value("name").toString(), "office");

    const QJsonObject modify_params = RouterProfileDraft::paramsOf(ordered.at(1));
    EXPECT_EQ(modify_params.value("id").toString(), "p1");
    EXPECT_EQ(modify_params.value("base_version").toInteger(), 1);

    // An assignment of a profile created in the same draft carries no id until the creation
    // answers; paramsOf substitutes the resolved one.
    Entry snapshot_assign = makeAssign("", "host", "42");
    snapshot_assign.profile_name = "office";
    EXPECT_EQ(RouterProfileDraft::paramsOf(snapshot_assign, "new-id").value("profile_id")
                  .toString(),
              "new-id");
}

//--------------------------------------------------------------------------------------------------
// A repeated edit of one profile replaces the staged one - one entry, the latest params, the
// base version of the first edit.
TEST(RouterProfileDraftTest, ASecondEditReplacesTheFirst)
{
    RouterProfileDraft draft;
    draft.stage(makeModify("p1", { "alice", "bob" }, { "alice" }));
    draft.stage(makeModify("p1", { "alice", "carol" }, { "alice", "bob" }));

    ASSERT_EQ(draft.size(), 1);
    EXPECT_EQ(draft.entries().constFirst().users, (QStringList{ "alice", "carol" }));
    EXPECT_EQ(draft.entries().constFirst().previous_users, (QStringList{ "alice", "bob" }));

    const Entry* found = draft.findModify("p1");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->params.value("payload").toArray().size(), 2);
}

//--------------------------------------------------------------------------------------------------
// Assign then unassign of the same place cancel out of the draft; the other way round lands
// where it started: one assignment.
TEST(RouterProfileDraftTest, AssignAndUnassignCancelEachOther)
{
    RouterProfileDraft draft;

    draft.stage(makeAssign("p1", "space", "g1"));
    ASSERT_EQ(draft.size(), 1);

    draft.stage(makeAssign("p1", "space", "g1", true));
    EXPECT_TRUE(draft.isEmpty()) << "assign then unassign must leave nothing";

    draft.stage(makeAssign("p1", "space", "g1"));
    ASSERT_EQ(draft.size(), 1);
    EXPECT_EQ(draft.entries().constFirst().operation, Operation::ASSIGN);

    // A different place is a different change and stays.
    draft.stage(makeAssign("p1", "host", "42", true));
    EXPECT_EQ(draft.size(), 2);
}

//--------------------------------------------------------------------------------------------------
// Deleting a profile drops its staged edit and assignments; editing it again brings it back.
TEST(RouterProfileDraftTest, DeleteDropsTheStagedEditAndAssignments)
{
    RouterProfileDraft draft;
    draft.stage(makeModify("p1", { "alice" }, { "alice" }));
    draft.stage(makeAssign("p1", "space", "g1"));

    draft.stage(makeDelete());
    ASSERT_EQ(draft.size(), 1);
    EXPECT_EQ(draft.entries().constFirst().operation, Operation::REMOVE);
    EXPECT_TRUE(draft.hasDelete("p1"));
    EXPECT_EQ(draft.findModify("p1"), nullptr);

    draft.stage(makeModify("p1", { "alice" }, { "alice" }));
    EXPECT_EQ(draft.size(), 1);
    EXPECT_EQ(draft.entries().constFirst().operation, Operation::MODIFY);
    EXPECT_FALSE(draft.hasDelete("p1"));
}

//--------------------------------------------------------------------------------------------------
// The sending order: creations and edits, then assignments and removals, deletions last -
// whatever order they were staged in.
TEST(RouterProfileDraftTest, SendingOrderDeletesLast)
{
    RouterProfileDraft draft;
    draft.stage(makeAssign("p1", "host", "42", true));
    draft.stage(makeDelete("p2", "other"));
    draft.stage(makeModify("p1", { "alice" }, { "alice" }));
    draft.stage(makeAdd());

    const QList<Entry> ordered = draft.orderedEntries();
    ASSERT_EQ(ordered.size(), 4);
    EXPECT_EQ(ordered.at(0).operation, Operation::MODIFY);
    EXPECT_EQ(ordered.at(1).operation, Operation::ADD);
    EXPECT_EQ(ordered.at(2).operation, Operation::UNASSIGN);
    EXPECT_EQ(ordered.at(3).operation, Operation::REMOVE);
}

//--------------------------------------------------------------------------------------------------
// The confirmation text: a credentials removal names the users that leave and the hosts they
// leave, a folder default names its folder, an exclusion says so - all from the entries and the
// loaded state, nothing sent.
TEST(RouterProfileDraftTest, SummaryNamesUsersAndHosts)
{
    RouterProfileDraft draft;

    Entry remove = makeAssign("p1", "host", "42", true);
    remove.target_label = "ws1-box";
    remove.disabled_users = { "bob" };
    draft.stage(remove);

    Entry folder_default = makeAssign("p1", "space", "g1");
    folder_default.target_label = "servers";
    draft.stage(folder_default);

    Entry exclude = makeAssign("p1", "host", "43", false, true);
    exclude.target_label = "old-box";
    draft.stage(exclude);

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");
    context.profile_users.insert("p1", { "alice", "bob" });
    context.scope_hosts.insert("host:42", { "ws1-box" });
    context.scope_hosts.insert("host:43", { "old-box" });
    context.scope_hosts.insert("space:g1", { "ws1-box", "old-box" });

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    ASSERT_EQ(summary.assignments.size(), 3);
    EXPECT_TRUE(summary.assignments.at(0).contains(QLatin1String("42")) ||
                summary.assignments.at(0).contains(QLatin1String("ws1-box")));
    EXPECT_TRUE(summary.assignments.at(1).contains(QLatin1String("servers")));
    EXPECT_TRUE(summary.assignments.at(1).contains(QLatin1String("office")));
    EXPECT_TRUE(summary.assignments.at(1).contains(QLatin1String("default")));
    EXPECT_TRUE(summary.assignments.at(2).contains(QLatin1String("old-box")));

    ASSERT_FALSE(summary.users_leaving.isEmpty());
    const QString leaving = summary.users_leaving.join("\n");
    EXPECT_TRUE(leaving.contains(QLatin1String("office")));
    EXPECT_TRUE(leaving.contains(QLatin1String("alice")));
    EXPECT_TRUE(leaving.contains(QLatin1String("bob")));
    // The disabled user is marked as such in the confirmation.
    EXPECT_TRUE(leaving.contains(QLatin1String("bob (disabled)")));
    EXPECT_TRUE(leaving.contains(QLatin1String("ws1-box")));
    EXPECT_TRUE(leaving.contains(QLatin1String("old-box")));
}

//--------------------------------------------------------------------------------------------------
// A workspace default in the confirmation reads as a workspace, not as a folder or a host - on
// both the assign and the remove line.
TEST(RouterProfileDraftTest, SummaryNamesTheWorkspaceOfADefault)
{
    RouterProfileDraft draft;

    Entry assign = makeAssign("p1", "workspace", "w1");
    assign.is_default = true;
    assign.target_label = "field";
    draft.stage(assign);

    Entry remove = makeAssign("p1", "workspace", "w2", true);
    remove.is_default = true;
    remove.target_label = "office";
    draft.stage(remove);

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");
    context.scope_hosts.insert("workspace:w2", { "field-box" });

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    ASSERT_EQ(summary.assignments.size(), 2);
    EXPECT_EQ(summary.assignments.at(0),
              QStringLiteral("Workspace \"field\" -> profile \"office\" (default)"));
    EXPECT_EQ(summary.assignments.at(1),
              QStringLiteral("Remove assignment: workspace \"office\" -> profile \"office\""));
}

//--------------------------------------------------------------------------------------------------
// Removing entries by sequence - what the sender does as the router answers each command:
// sent ones leave, the rest stays; all answered - the draft is empty.
TEST(RouterProfileDraftTest, SentEntriesLeaveTheDraftOthersStay)
{
    RouterProfileDraft draft;
    draft.stage(makeAdd());
    draft.stage(makeAssign("p1", "host", "42"));
    draft.stage(makeDelete("p2", "other"));

    const QList<Entry> ordered = draft.orderedEntries();
    ASSERT_EQ(ordered.size(), 3);

    draft.removeBySeq(ordered.at(0).seq);
    ASSERT_EQ(draft.size(), 2);

    // A failure stops the run here: nothing else is removed.
    EXPECT_FALSE(draft.isEmpty());

    draft.removeBySeq(ordered.at(1).seq);
    draft.removeBySeq(ordered.at(2).seq);
    EXPECT_TRUE(draft.isEmpty());
}
