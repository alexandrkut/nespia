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

#ifndef ROUTER_STORAGE_PROFILE_STORAGE_H
#define ROUTER_STORAGE_PROFILE_STORAGE_H

#include <optional>
#include <string>
#include <string_view>

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include "base/sql/sql_database.h"

// The profiles of the router and their assignments. A profile is a named payload of one kind:
// "host_config" carries the JSON apply_full_config takes, "credentials" the users add_user takes.
// Which host takes a profile is decided by its assignments - an explicit one on the host, or the
// default one of a space (a group in the tree) the host sits in, or of a workspace it belongs to.
//
// Kept in a file of its own (profiles.db3) the way the update approvals are kept in updates.db3,
// so neither the schema nor the size of router.db3 is touched by this.
class ProfileStorage
{
public:
    ProfileStorage() = default;
    ~ProfileStorage() = default;

    struct Profile
    {
        std::string id;          // uuid, assigned by the storage
        std::string kind;        // "credentials" | "host_config"
        std::string name;
        std::string payload;     // JSON text, the shape of |kind|
        qint64 version = 0;      // Starts at 1, raised on every change of name or payload
        std::string updated_by;  // The administrator the change is attributed to
        qint64 updated_at = 0;   // Unix seconds
    };

    struct Assignment
    {
        std::string profile_id;
        std::string scope;       // "space" | "workspace" | "host"
        std::string scope_id;    // Id of the group (space), of the workspace or of the host
        bool is_default = false; // Only for a space or a workspace: the profile its hosts take
    };

    // What one host owes one profile: the queue of what to send and the journal of what happened
    // when it was sent. One row per pair, so the queue and the journal are the same table.
    struct ApplyState
    {
        std::string host_id;
        std::string profile_id;
        qint64 version = 0;        // The version of the profile the row was queued with
        std::string state;         // kStatePending | kStateApplied | kStateError
        qint64 last_attempt = 0;   // Unix seconds of the last answer, 0 while it was never sent
        std::string detail;        // The answer of the host, or why it failed

        // Whether the host really carries this profile - independent of what the state says
        // right now, which is what makes the delete of a profile tell a row that owes a
        // removal from one that owes nothing. Set by a successful apply, kept across a
        // re-queue of a newer version (the host still has the old one), cleared by a
        // successful unapplication, and left alone by an answer that failed - what the host
        // holds after a failed command is not known.
        bool host_has_profile = false;

        // The payload of the version the host carries, written by a successful apply. It is
        // what lets the freeze of a credentials row keep the users the host was actually
        // given after the profile was edited since: the union is built from this snapshot,
        // not from the edited profile. Empty on a row that was never applied and on a row
        // written before the column existed - the caller falls back to the current profile
        // for those, the way it read them before.
        std::string applied_payload;
    };

    static constexpr const char* kKindCredentials = "credentials";
    static constexpr const char* kKindHostConfig = "host_config";
    static constexpr const char* kScopeSpace = "space";
    static constexpr const char* kScopeWorkspace = "workspace";
    static constexpr const char* kScopeHost = "host";
    // The mark the refusal set puts on a workspace id, so that a folder whose id happens to be
    // equal to it - the ids of the two are counted in different tables, a workspace and a
    // folder of it routinely come out with the same number - is not refused with it. Folder
    // ids stay bare: only the workspace chain is read through this mark.
    static constexpr const char* kNoDefaultsWorkspacePrefix = "workspace:";
    static constexpr const char* kStatePending = "pending";
    static constexpr const char* kStateApplied = "applied";
    static constexpr const char* kStateError = "error";

    // The profile stopped applying to the host (unassigned or deleted) and its users
    // are owed removal from the host: the row waits in the queue like a pending one, with the
    // user names to take off recorded in its detail (a JSON array), because the profile may no
    // longer exist by the time the host comes back.
    static constexpr const char* kStateUnapply = "unapply";

    // Whether |kind| is one of the two kinds a profile may carry.
    static bool isKnownKind(const std::string& kind);

    // The file the profiles are kept in, under the data directory of the router.
    static QString filePath();

    // Opens (creating it when it is missing) the file at |file_path|, or the file of the router
    // when the argument is empty.
    bool open(const QString& file_path = QString());
    void close();
    bool isValid() const { return db_.isOpen(); }

    // Writes a new profile with the version 1. An empty |id| is filled with a new uuid, the
    // version, the author and the time are set by the storage and written back into |profile|.
    // The name has to be free - unique whatever the kind, case-insensitively, the way user
    // names are unique across the address book; a name another profile already holds answers
    // kErrorAlreadyExists. Duplicates the file already holds are left alone.
    std::string_view add(Profile* profile);

    // Rewrites the name and/or the payload of the profile and raises its version. A |base_version|
    // the stored version has already moved past answers kErrorConflict and writes nothing: the
    // edit was built on a snapshot somebody else has changed since. A rename into a name another
    // profile holds answers kErrorAlreadyExists - the same uniqueness rule add works by; the
    // profile's own name is not a conflict against itself.
    std::string_view modify(const std::string& id, qint64 base_version,
                            const std::optional<std::string>& name,
                            const std::optional<std::string>& payload,
                            const std::string& updated_by, qint64* version);

    // Removes the profile and, in the same transaction, the assignments that point at it. The
    // queue rows of a credentials profile are decided by the flag that says whether the host
    // carries the profile: an applied row, and a pending one whose host has the profile from
    // an earlier application, become unapplications carrying the user names to take off; a row
    // the flag says never reached the host goes - there is nothing to remove and its names
    // could belong to the manual users of that host. An error row's content is unknown and is
    // left as it stands. A host_config profile leaves settings on the host: its rows on the
    // hosts that carry it become unapplications (the reset of the applied snapshot), the rows of
    // the hosts it never reached go.
    std::string_view remove(const std::string& id);

    std::string_view find(const std::string& id, Profile* profile) const;
    std::string_view list(QList<Profile>* profiles) const;

    std::string_view assignments(QList<Assignment>* out) const;

    // The assignments of one profile - the places a change of it reaches.
    std::string_view assignmentsOfProfile(const std::string& profile_id,
                                          QList<Assignment>* out) const;

    // Records that a host (scope "host"), the hosts of a space (scope "space") or every host of a
    // workspace (scope "workspace", always a default) take |profile|. The profile has to exist;
    // the assignment replaces one that is already there.
    std::string_view assign(const Assignment& assignment);

    // Drops one assignment. Dropping one that is not there is not an error: the caller wanted the
    // assignment gone and it is.
    std::string_view unassign(const std::string& profile_id, const std::string& scope,
                              const std::string& scope_id);

    // The queue of what a host owes.

    // Puts the profile of |version| into the queue of |host_id| as pending. The row that is
    // already there is kept when it says the same version has been applied - the host has it and
    // nothing changed - and overwritten in every other case, so an error or an unfinished run of
    // the same version is tried again and a newer version replaces an older one. The flag that
    // says whether the host carries the profile is never touched here: re-queueing a version
    // says nothing about what is on the host, and an applied row re-queued as pending still
    // describes a host that has the profile. A row created from nothing says the host does not.
    std::string_view enqueue(const std::string& host_id, const std::string& profile_id,
                             qint64 version);

    // Queues the removal of the users of a credentials profile from |host_id|: the row becomes
    // (or is created as) unapply, with |user_names| recorded in its detail - the names the
    // application run takes off the host when it comes back. Replaces whatever the row said,
    // except the flag: a row that already stood there keeps what it says about the host, and a
    // row created from nothing starts as one whose host carries the profile - a removal is
    // queued because there is something to remove.
    std::string_view enqueueUnapply(const std::string& host_id, const std::string& profile_id,
                                    qint64 version, const QStringList& user_names);

    // Drops the row: the assignment is gone or the profile is deleted. What the host already has
    // is left alone - the retroactive rollback of what was applied was dropped by the user.
    std::string_view dequeue(const std::string& host_id, const std::string& profile_id);

    // Drops the rows of |host_id| and reports in |removed| how many went (zero when the host had
    // none to drop; that is not an error). |clear_applied| decides how far it reaches: with it on
    // every row of the host goes - the queue and the journal together, which is what serves the
    // hosts that are gone from the router while their queue still hangs on; with it off the rows
    // the host never received go - pending, unapply and error whose flag says the host does not
    // carry the profile - and everything the flag says the host carries stays: the applied row
    // itself, and the pending/error/unapply row of a newer version queued while the host still
    // has the old one. The flag is the knowledge that the host carries the profile, and the
    // unapplication owed by a profile removal is sent only while that knowledge stands - a row
    // that carries it must not go with the clear, or the removal would be lost with it. Nothing
    // is re-applied and nothing is reconciled: the rows go and what the host carries is left as
    // it stands.
    std::string_view dequeueHost(const std::string& host_id, bool clear_applied, qint64* removed);

    // Drops every row of every host of |host_ids| in one transaction and reports in |removed|
    // how many went: either all of them or none. One of the list is refused - an empty id, a
    // failed statement - and the whole prune rolls back, so a prune that could not finish leaves
    // the rows of the hosts it already reached exactly as they were.
    std::string_view dequeueHosts(const QList<std::string>& host_ids, qint64* removed);

    // Puts the queue rows of |host_id| for the listed profiles back: every row that stands at
    // applied or error becomes pending with an empty detail - the answer of the host is not
    // current any more, the profile goes out again on purpose (e.g. after a change made locally
    // on the host, which the application does not know about). A row that is already pending is
    // in the queue and a row of an unapplication takes its own path, so neither is touched; the
    // flag that says whether the host carries the profile is left alone - re-queueing says
    // nothing about what is on the host. |requeued| counts the rows that actually went back: a
    // second call over the same profiles answers zero. An empty id in the list matches nothing.
    std::string_view requeue(const std::string& host_id,
                             const QList<std::string>& profile_ids, qint64* requeued);

    // Records that the unapplication of |version| has done its work: the row goes, but only
    // while it is still the unapplication the command was sent from. A row somebody has
    // re-purposed since - a re-assignment that queued it again, a newer version that replaced
    // it - belongs to that newer work and is left exactly as it stands, flag included: it is
    // the newer work's own lifecycle that decides what the host has, and taking the flag away
    // here would say the host holds nothing while an apply may be on its way, which would make
    // a later delete of the profile drop the row and lose the cleanup. Answering with
    // kErrorNotFound when the row is already gone is not an error: there was nothing to record.
    std::string_view completeUnapply(const std::string& host_id, const std::string& profile_id,
                                     qint64 version);

    // Drops the other applied rows of |host_id| whose profile is of |kind|, keeping the row of
    // |profile_id|: a host takes one host_config, and the applied row of a config it no longer
    // carries is stale knowledge - left standing it would skip the re-apply of the config that
    // wins again ("applied, same version"), and the host would stay on the config that lost.
    // Only applied rows of the given kind go: pending and unapply rows are work in progress and
    // the rows of the other kind are none of this host's config question - a credentials union
    // carries every applied source at once, so its rows are never dropped here. |removed| reports
    // how many went. A profile the storage does not carry matches no row: its rows are dropped
    // by the delete of the profile itself, so none is left to clean up.
    std::string_view dropOtherApplied(const std::string& host_id, const std::string& profile_id,
                                      const std::string& kind, qint64* removed);

    // The rows of |host_id| that are waiting to be sent, in the order they are sent in (the
    // ascending profile id).
    std::string_view pendingForHost(const std::string& host_id, QList<ApplyState>* out) const;

    // Every row of |host_id|, whatever its state: the queue and the journal of one host.
    std::string_view statesForHost(const std::string& host_id, QList<ApplyState>* out) const;

    // Every row, for the answer of "profile_list".
    std::string_view applyStates(QList<ApplyState>* out) const;

    // Records the answer of the host. The row only takes the answer while it still carries
    // |version| and is still in |expected_state| - the state the command was sent from: an
    // answer to a command that a newer queued version has already superseded, or one whose row
    // has been re-purposed since (an apply answered after the row became an unapplication),
    // is dropped with kErrorConflict instead of overwriting the newer work.
    //
    // A success also decides the flag: an apply (from pending, or a re-confirm of a row that is
    // already applied) says the host carries the profile, an unapplication says it does not any
    // more. A failure decides nothing - what the host holds after a refused command is unknown.
    //
    // |applied_payload| is the payload of the version the answer applied: it is written into the
    // row as the snapshot of what the host carries, so the freeze of a credentials row can keep
    // the users the host was given after the profile was edited since. A re-confirm writes the
    // snapshot back as it stands - the version the row carries is the version of the snapshot.
    std::string_view markApplied(const std::string& host_id, const std::string& profile_id,
                                 qint64 version, const std::string& detail,
                                 const std::string& expected_state = kStatePending,
                                 const std::string& applied_payload = std::string());
    std::string_view markError(const std::string& host_id, const std::string& profile_id,
                               qint64 version, const std::string& detail,
                               const std::string& expected_state = kStatePending);

    // Every profile of |kind| that |host_id| takes, in the order the union of a credentials
    // application is assembled in: explicit assignments of the host first (in the ascending order
    // of the profile id), then the defaults of the spaces in the order of |space_chain|, then the
    // defaults of the workspaces in the order of |workspace_chain|, each place's candidates again
    // in the ascending order of the profile id. A place named in |no_defaults| - a workspace the
    // host does not take defaults from, or a folder of one - contributes nothing: neither its own
    // default nor the defaults of the places above it in the same workspace. A profile reached
    // twice - explicitly and by a space or a workspace, or by two places of a chain - appears
    // once, at its first place.
    //
    // |no_defaults| is the decision "does this host take the defaults of that place", worked out
    // by the caller from the inheritance flags (host_workspaces.inherit_state and
    // host_groups.inherit_state of the router database): the resolution itself reads no database
    // and knows no tree, so the caller - the one holding the memberships of the host - owns that
    // rule. Explicit assignments of the host are never refused by it.
    //
    // For credentials this is the set of sources of the union the host is sent. For host_config
    // the caller takes at most the first one (resolve below): a host takes one config, and the
    // merging of configs would be meaningless. An empty |no_defaults| (the default) is a host
    // that takes the defaults of every place.
    static QList<std::string> resolveAll(const QList<Profile>& profiles,
                                         const QList<Assignment>& assignments,
                                         const std::string& host_id,
                                         const QStringList& space_chain,
                                         const QStringList& workspace_chain,
                                         const std::string& kind,
                                         const QSet<QString>& no_defaults = {});

    // The same, read from the database. Only this file is read here, so the inheritance flags
    // of the router database cannot take part: callers that need them pass the decision to
    // resolveAll themselves (ProfileReconcile does).
    QList<std::string> resolveAllForHost(const std::string& host_id,
                                         const QStringList& space_chain,
                                         const QStringList& workspace_chain,
                                         const std::string& kind) const;

    // The profile of |kind| that |host_id| resolves to, or an empty string when it resolves to
    // none. The rules, in the order they are applied:
    //   1. a profile this host has an assignment for (scope "host") wins over every space and
    //      every workspace;
    //   2. otherwise the first space of |space_chain| that has a default (is_default) profile of
    //      |kind| wins - the chain is the order of the memberships of the host, so the caller
    //      decides which space is looked at first and the choice is reproducible;
    //   3. otherwise the first workspace of |workspace_chain| that has a default profile of
    //      |kind| wins, in the order of the memberships of the host - a host at the root of a
    //      workspace sits in no space, so the workspace default is the one that reaches it;
    //   4. a place named in |no_defaults| contributes no default - the host takes the defaults
    //      of no workspace it has been turned off in and of no folder of such a workspace;
    //   5. candidates of one step are taken in the ascending order of the profile id, so two
    //      assignments of the same step still resolve the same way every time.
    // Only profiles of |kind| take part: a credentials profile of a space does not stand in the
    // way of a host_config profile of the same space.
    static std::string resolve(const QList<Profile>& profiles, const QList<Assignment>& assignments,
                               const std::string& host_id, const QStringList& space_chain,
                               const QStringList& workspace_chain, const std::string& kind,
                               const QSet<QString>& no_defaults = {});

    // The same, read from the database.
    std::string resolveForHost(const std::string& host_id, const QStringList& space_chain,
                               const QStringList& workspace_chain, const std::string& kind) const;

private:
    mutable SqlDatabase db_;

    Q_DISABLE_COPY_MOVE(ProfileStorage)
};

#endif // ROUTER_STORAGE_PROFILE_STORAGE_H
