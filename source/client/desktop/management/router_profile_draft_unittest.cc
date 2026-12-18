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
                 bool unassign = false, const QString& profile_name = "office")
{
    Entry entry;
    entry.operation = unassign ? Operation::UNASSIGN : Operation::ASSIGN;
    entry.profile_id = profile_id;
    entry.profile_name = profile_name;
    entry.profile_kind = "credentials";
    entry.scope = scope;
    entry.scope_id = scope_id;
    entry.is_default = scope == "space";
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

//--------------------------------------------------------------------------------------------------
// A staged flag of the inheritance: a host in |workspace_id| or the folder |scope_id| itself.
Entry makeFlag(const char* scope, const char* scope_id, qint64 workspace_id, bool enabled)
{
    Entry entry;
    entry.operation = Operation::SET_INHERITANCE;
    entry.scope = scope;
    entry.scope_id = scope_id;
    entry.workspace_id = workspace_id;
    entry.inheritance_state = enabled ? "enabled" : "disabled";
    entry.target_label = scope_id;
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
// leave, a folder default names its folder, a host assignment names its host - all from the
// entries and the loaded state, nothing sent.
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

    Entry explicit_host = makeAssign("p1", "host", "43", false);
    explicit_host.target_label = "old-box";
    draft.stage(explicit_host);

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");
    context.profile_users.insert("p1", { "alice", "bob" });
    context.scope_hosts.insert("host:42", { "ws1-box" });
    context.scope_hosts.insert("host:43", { "old-box" });
    context.scope_hosts.insert("space:g1", { "ws1-box", "old-box" });

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    // Every line of a credentials change lands in the section of credentials - the removal,
    // the users that leave with it, and the two assignments after them, in the order the
    // draft sends them.
    ASSERT_EQ(summary.credentials.size(), 4);
    EXPECT_TRUE(summary.credentials.at(0).contains(QLatin1String("42")) ||
                summary.credentials.at(0).contains(QLatin1String("ws1-box")));
    EXPECT_TRUE(summary.credentials.at(2).contains(QLatin1String("servers")));
    EXPECT_TRUE(summary.credentials.at(2).contains(QLatin1String("office")));
    EXPECT_TRUE(summary.credentials.at(2).contains(QLatin1String("default")));
    EXPECT_TRUE(summary.credentials.at(3).contains(QLatin1String("old-box")));

    // Nothing of a host settings profile is in this draft, and no flag either.
    EXPECT_TRUE(summary.settings.isEmpty());
    EXPECT_TRUE(summary.inheritance.isEmpty());

    ASSERT_EQ(summary.credentials.at(1),
              QStringLiteral("Users of profile \"office\" (alice, bob (disabled)) will be "
                             "removed from hosts: ws1-box"));
    EXPECT_TRUE(summary.credentials.at(1).contains(QLatin1String("alice")));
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

    // Every line of a credentials change is in the section of credentials: the assignment,
    // the removal of the other one, and the users that leave with it - three lines, in the
    // order the draft sends them.
    ASSERT_EQ(summary.credentials.size(), 3);
    EXPECT_EQ(summary.credentials.at(0),
              QStringLiteral("Workspace \"field\" -> profile \"office\" (default)"));
    EXPECT_EQ(summary.credentials.at(1),
              QStringLiteral("Remove assignment: workspace \"office\" -> profile \"office\""));
    EXPECT_TRUE(summary.credentials.at(2).contains(QLatin1String("alice")));
    EXPECT_TRUE(summary.settings.isEmpty());
    EXPECT_TRUE(summary.inheritance.isEmpty());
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

//--------------------------------------------------------------------------------------------------
// The flags of the inheritance are sent before the assignments, whatever order they were
// staged in: the flag decides whether the hosts take the defaults at all, and the journal of
// the application reads with the decision before what follows from it. Creations and edits
// stay first of all - an assignment may be about a profile created in the same run - and the
// deletions stay last.
TEST(RouterProfileDraftTest, SendingOrderPutsTheFlagsBeforeTheAssignments)
{
    RouterProfileDraft draft;

    draft.stage(makeAssign("p1", "host", "42", true)); // staged first, sent after the flag
    draft.stage(makeFlag("space", "11", 1, false));
    draft.stage(makeAdd());
    draft.stage(makeAssign("p1", "space", "g1"));
    draft.stage(makeDelete("p2", "other"));

    const QList<Entry> ordered = draft.orderedEntries();
    ASSERT_EQ(ordered.size(), 5);
    EXPECT_EQ(ordered.at(0).operation, Operation::ADD);
    EXPECT_EQ(ordered.at(1).operation, Operation::SET_INHERITANCE);
    // Inside one rank the order they were staged in stands - the removal was staged first.
    EXPECT_EQ(ordered.at(2).operation, Operation::UNASSIGN);
    EXPECT_EQ(ordered.at(3).operation, Operation::ASSIGN);
    EXPECT_EQ(ordered.at(4).operation, Operation::REMOVE);
}

//--------------------------------------------------------------------------------------------------
// One flag per place: staged again for the same place it is replaced - the last state wins
// and the sequence number of the place stays - while another workspace of the same host and
// another folder are flags of their own. The params are the ones the router's state commands
// take, and taking the flag out again is for staging the state the router already holds.
TEST(RouterProfileDraftTest, OneFlagPerPlaceReplacesTheStagedOneAndCarriesItsParams)
{
    RouterProfileDraft draft;

    draft.stage(makeFlag("host", "42", 7, false));
    ASSERT_EQ(draft.size(), 1);

    draft.stage(makeFlag("host", "42", 7, true));
    ASSERT_EQ(draft.size(), 1);
    EXPECT_EQ(draft.entries().constFirst().inheritance_state, QStringLiteral("enabled"));

    const QJsonObject host_params = RouterProfileDraft::paramsOf(draft.entries().constFirst());
    EXPECT_EQ(host_params.value("host_id").toString(), QStringLiteral("42"));
    EXPECT_EQ(host_params.value("workspace_id").toInteger(), 7);
    EXPECT_EQ(host_params.value("state").toString(), QStringLiteral("enabled"));

    // Another workspace of the same host is another flag, and so is another folder.
    draft.stage(makeFlag("host", "42", 8, false));
    EXPECT_EQ(draft.size(), 2);

    draft.stage(makeFlag("space", "9", 7, false));
    ASSERT_EQ(draft.size(), 3);

    const QJsonObject folder_params = RouterProfileDraft::paramsOf(draft.entries().constLast());
    EXPECT_EQ(folder_params.value("group_id").toInteger(), 9);
    EXPECT_FALSE(folder_params.contains("host_id"));
    EXPECT_EQ(folder_params.value("state").toString(), QStringLiteral("disabled"));

    // Staging the state the router already holds takes the flag of that place out again.
    draft.removeStagedFlag(makeFlag("host", "42", 7, true));
    EXPECT_EQ(draft.size(), 2);
    for (const Entry& entry : draft.entries())
    {
        EXPECT_FALSE(entry.scope == QStringLiteral("host") && entry.workspace_id == 7);
    }
}

//--------------------------------------------------------------------------------------------------
// The confirmation reads by the kind of profile every line is about: the credentials lines in
// one section, the host settings lines in the next - a change of one profile puts both of
// its lines in the same section - and the flags of the inheritance, which are about no
// profile at all, in a section of their own, naming the folder with its workspace.
TEST(RouterProfileDraftTest, SummaryGroupsTheLinesByKindOfProfileAndKeepsTheFlagsApart)
{
    RouterProfileDraft draft;

    Entry credentials = makeAssign("p1", "host", "42");
    credentials.target_label = "box";
    draft.stage(credentials);

    Entry settings = makeAssign("p2", "host", "43");
    settings.profile_name = "servers";
    settings.profile_kind = "host_config";
    settings.target_label = "other-box";
    draft.stage(settings);

    Entry flag = makeFlag("space", "11", 1, false);
    flag.target_label = "servers";
    draft.stage(flag);

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");
    context.profile_names.insert("p2", "servers");
    context.profile_kinds.insert("p2", "host_config");
    context.scope_hosts.insert("host:42", { "box" });
    context.scope_hosts.insert("host:43", { "other-box" });
    context.scope_labels.insert(QStringLiteral("workspace:1"), QStringLiteral("field"));

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    // One line for the credentials assignment, alone in its section.
    ASSERT_EQ(summary.credentials.size(), 1);
    EXPECT_EQ(summary.credentials.constFirst(),
              QStringLiteral("Host \"box\" -> profile \"office\""));

    // The host settings assignment with the line about its payload: both lines of one
    // change, in the section of that kind of profile.
    ASSERT_EQ(summary.settings.size(), 2);
    EXPECT_EQ(summary.settings.at(0), QStringLiteral("Host \"other-box\" -> profile \"servers\""));
    EXPECT_TRUE(summary.settings.at(1).contains(QLatin1String("servers")));

    // The flag, with the workspace of the folder in brackets.
    ASSERT_EQ(summary.inheritance.size(), 1);
    EXPECT_EQ(summary.inheritance.constFirst(),
              QStringLiteral("Disable inheritance: folder servers (workspace field)"));
}

//--------------------------------------------------------------------------------------------------
// The word "auto" is what the Enable button stages for a host now - the personal choice taken
// back - so the confirmation reads it as the enable word, exactly like "enabled".
TEST(RouterProfileDraftTest, SummaryReadsTheAutoFlagAsEnabling)
{
    RouterProfileDraft draft;

    Entry flag = makeFlag("host", "42", 7, true);
    flag.inheritance_state = "auto";
    flag.target_label = "box";
    draft.stage(flag);

    RouterProfileDraft::DescribeContext context;
    context.scope_hosts.insert("host:42", { "box" });
    context.scope_labels.insert(QStringLiteral("workspace:7"), QStringLiteral("field"));

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    ASSERT_EQ(summary.inheritance.size(), 1);
    EXPECT_EQ(summary.inheritance.constFirst(),
              QStringLiteral("Enable inheritance: host box (workspace field)"));
}

//--------------------------------------------------------------------------------------------------
// A draft without flags shows no section for them: the confirmation of a plain profile change
// keeps the two sections it has always had.
TEST(RouterProfileDraftTest, SummaryLeavesTheInheritanceSectionOutWithoutFlags)
{
    RouterProfileDraft draft;
    draft.stage(makeAssign("p1", "host", "42"));

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    EXPECT_EQ(summary.credentials.size(), 1);
    EXPECT_TRUE(summary.settings.isEmpty());
    EXPECT_TRUE(summary.inheritance.isEmpty());
}

//--------------------------------------------------------------------------------------------------
// The settings section of the confirmation: a workspace or a folder assignment shows only the
// payload line - the assignment line would repeat the place and the hosts the payload already
// names - while a host assignment keeps both lines. Credentials carry no payload and keep
// their assignment line as it has always been.
TEST(RouterProfileDraftTest, SummaryHidesTheAssignmentLineForSpacesAndFolders)
{
    RouterProfileDraft draft;

    Entry workspace_assign = makeAssign("p2", "workspace", "w1");
    workspace_assign.profile_name = "servers";
    workspace_assign.profile_kind = "host_config";
    workspace_assign.target_label = "field";
    draft.stage(workspace_assign);

    Entry folder_assign = makeAssign("p2", "space", "g1");
    folder_assign.profile_name = "servers";
    folder_assign.profile_kind = "host_config";
    folder_assign.target_label = "root";
    draft.stage(folder_assign);

    Entry host_assign = makeAssign("p2", "host", "42");
    host_assign.profile_name = "servers";
    host_assign.profile_kind = "host_config";
    host_assign.target_label = "box";
    draft.stage(host_assign);

    Entry credentials_assign = makeAssign("p1", "workspace", "w2");
    credentials_assign.target_label = "yard";
    draft.stage(credentials_assign);

    RouterProfileDraft::DescribeContext context;
    context.profile_names.insert("p1", "office");
    context.profile_kinds.insert("p1", "credentials");
    context.profile_names.insert("p2", "servers");
    context.profile_kinds.insert("p2", "host_config");
    context.scope_hosts.insert("workspace:w1", { "field-box" });
    context.scope_hosts.insert("space:g1", { "root-box" });
    context.scope_hosts.insert("host:42", { "box" });
    context.scope_hosts.insert("workspace:w2", { "yard-box" });

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(draft.orderedEntries(), context);

    // The workspace and the folder stand as the payload line alone - no "Workspace ..." and
    // no "Folder ..." line repeats them.
    ASSERT_EQ(summary.settings.size(), 4);
    EXPECT_EQ(summary.settings.at(0),
              QStringLiteral("The payload of profile \"servers\" will be applied to field: "
                             "field-box"));
    EXPECT_EQ(summary.settings.at(1),
              QStringLiteral("The payload of profile \"servers\" will be applied to root: "
                             "root-box"));

    // The host keeps both lines: the assignment and the payload after it.
    EXPECT_EQ(summary.settings.at(2),
              QStringLiteral("Host \"box\" -> profile \"servers\""));
    EXPECT_EQ(summary.settings.at(3),
              QStringLiteral("The payload of profile \"servers\" will be applied to box: box"));

    // The credentials assignment keeps its line, as always.
    ASSERT_EQ(summary.credentials.size(), 1);
    EXPECT_EQ(summary.credentials.constFirst(),
              QStringLiteral("Workspace \"yard\" -> profile \"office\""));
}
