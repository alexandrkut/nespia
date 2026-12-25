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

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>

#include <utility>

#include "base/logging.h"
#include "base/sql/sql_query.h"
#include "proto/router_constants.h"
#include "router/storage/database.h"
#include "router/storage/profile_storage.h"

namespace {

// A chain longer than this is a loop in the tree of the groups. The client refuses to build one,
// and a loop here would otherwise spin until the process dies.
constexpr int kMaxDepth = 64;

} // namespace

//--------------------------------------------------------------------------------------------------
ProfileReconcile::ProfileReconcile(Database& database, ProfileStorage& storage)
    : DatabaseStore(database),
      storage_(storage)
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
QStringList ProfileReconcile::spaceChain(HostId host_id) const
{
    QStringList chain;

    if (!isValid() || host_id == kInvalidHostId)
        return chain;

    // The memberships of the host in the order they were added: the group the host was put in
    // first comes first, which is the order HostStore documents for host_workspaces.
    SqlQuery memberships(db(),
                         "SELECT group_id FROM host_workspaces WHERE host_id=? ORDER BY rowid");
    memberships.addUInt64(host_id);

    while (true)
    {
        const SqlQuery::StepResult step = memberships.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to read the memberships of host" << host_id << ":"
                       << db().lastError();
            return QStringList();
        }
        if (step != SqlQuery::StepResult::ROW)
            break;

        // The group of the host first, then its parent, and so on to the root: the nearest
        // ancestor is the first of the chain that carries a default profile.
        qint64 group_id = memberships.columnInt64(0);

        for (int depth = 0; group_id > 0 && depth < kMaxDepth; ++depth)
        {
            chain.append(QString::number(group_id));

            SqlQuery parent(db(), "SELECT parent_id FROM host_groups WHERE id=?");
            parent.addInt64(group_id);

            if (parent.next() != SqlQuery::StepResult::ROW)
                break;

            group_id = parent.columnInt64(0);
        }
    }

    return chain;
}

//--------------------------------------------------------------------------------------------------
QStringList ProfileReconcile::workspaceChain(HostId host_id) const
{
    QStringList chain;

    if (!isValid() || host_id == kInvalidHostId)
        return chain;

    // Every membership counts, the root ones included (group_id 0): the workspace of a root
    // host is the only chain that reaches it. The order is the order the memberships were
    // added, the same order the space chain walks them in.
    SqlQuery memberships(db(),
                         "SELECT workspace_id FROM host_workspaces WHERE host_id=? ORDER BY rowid");
    memberships.addUInt64(host_id);

    while (true)
    {
        const SqlQuery::StepResult step = memberships.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to read the workspaces of host" << host_id << ":"
                       << db().lastError();
            return QStringList();
        }
        if (step != SqlQuery::StepResult::ROW)
            break;

        const qint64 workspace_id = memberships.columnInt64(0);
        if (workspace_id > 0)
            chain.append(QString::number(workspace_id));
    }

    return chain;
}

//--------------------------------------------------------------------------------------------------
QSet<QString> ProfileReconcile::noDefaultPlaces(HostId host_id) const
{
    QSet<QString> result;

    if (!isValid() || host_id == kInvalidHostId)
        return result;

    // The memberships of the host in the order they were added, with the state the host keeps
    // for each workspace. The flags live in the router database, next to the memberships.
    SqlQuery memberships(db(),
                         "SELECT workspace_id, group_id, inherit_state FROM host_workspaces "
                         "WHERE host_id=? ORDER BY rowid");
    memberships.addUInt64(host_id);

    while (true)
    {
        const SqlQuery::StepResult step = memberships.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to read the memberships of host" << host_id << ":"
                       << db().lastError();
            return QSet<QString>();
        }
        if (step != SqlQuery::StepResult::ROW)
            break;

        const qint64 workspace_id = memberships.columnInt64(0);
        qint64 group_id = memberships.columnInt64(1);
        const int state = memberships.columnInt64(2);

        if (state == kInheritDisabled)
        {
            // The host turned the inheritance of this workspace off itself: it takes nothing of
            // it - neither the defaults of the workspace nor the ones of any folder of the
            // chain, the folder it sits in included. What it is assigned by name is not refused
            // anywhere.
            result.insert(QString(ProfileStorage::kNoDefaultsWorkspacePrefix) +
                          QString::number(workspace_id));

            for (qint64 chain_id = group_id;
                 chain_id > 0 && !result.contains(QString::number(chain_id)); )
            {
                result.insert(QString::number(chain_id));

                SqlQuery parent(db(), "SELECT parent_id FROM host_groups WHERE id=?");
                parent.addInt64(chain_id);

                if (parent.next() != SqlQuery::StepResult::ROW)
                    break;

                chain_id = parent.columnInt64(0);
            }
            continue;
        }

        // The host made no choice that overrides the folders: auto (0), the legacy "enabled"
        // (1) - it reads as the default inheritance now, it no longer takes the defaults
        // however the groups flag - and anything the column should never hold (it takes
        // whatever is written to it) all read the same way. The same reading the client's
        // mirror gives an unknown state.
        {
            // The folders of the chain decide, and only the part of
            // the chain above the nearest disabled folder does. The walk runs from the folder
            // of the host up to the root, so the first disabled folder it meets is the nearest
            // one - that folder and everything below it keep their defaults flowing to the
            // hosts inside ("the inheritance of the folder stays"), and the folders over it
            // and the workspace are cut off. Several disabled folders can stand in one chain:
            // the nearest one wins and cuts the rest with everything else above it.
            bool cut = false;
            QStringList above;

            for (int depth = 0; group_id > 0 && depth < kMaxDepth; ++depth)
            {
                SqlQuery group(db(), "SELECT parent_id, inherit_state FROM host_groups WHERE id=?");
                group.addInt64(group_id);

                if (group.next() != SqlQuery::StepResult::ROW)
                    break;

                if (!cut)
                {
                    // Below the cut point, or the cut point itself: these defaults reach the
                    // host, disabled folder or not.
                    cut = group.columnInt64(1) == kInheritDisabled;
                    group_id = group.columnInt64(0);
                    continue;
                }

                // Above the cut point: refused, disabled folder or not.
                above.append(QString::number(group_id));
                group_id = group.columnInt64(0);
            }

            if (!cut)
                continue; // No disabled folder in the chain: nothing is refused.

            // The workspace goes with every folder over the cut point; the folders from the
            // cut point down to the host keep passing their defaults on. The workspace id is
            // marked - the folders of the chain stay bare - because the two are counted in
            // different tables and a folder of this very workspace can carry the same number.
            result.insert(QString(ProfileStorage::kNoDefaultsWorkspacePrefix) +
                          QString::number(workspace_id));
            for (const QString& id : std::as_const(above))
                result.insert(id);
        }
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QList<HostId> ProfileReconcile::hostsOfScope(const std::string& scope,
                                             const std::string& scope_id) const
{
    QList<HostId> result;

    if (!isValid() || scope_id.empty())
        return result;

    if (scope == ProfileStorage::kScopeHost)
    {
        const HostId host_id = stringToHostId(QString::fromStdString(scope_id));
        if (host_id != kInvalidHostId)
            result.append(host_id);

        return result;
    }

    if (scope == ProfileStorage::kScopeWorkspace)
    {
        bool ok = false;
        const qint64 workspace_id = QString::fromStdString(scope_id).toLongLong(&ok);
        if (!ok || workspace_id <= 0)
            return result;

        // Every member of the workspace, the hosts at its root included - they sit in
        // host_workspaces with group_id 0, which the space query below would never see.
        SqlQuery query(db(),
                       "SELECT DISTINCT host_id FROM host_workspaces WHERE workspace_id=?");
        query.addInt64(workspace_id);

        while (true)
        {
            const SqlQuery::StepResult step = query.next();
            if (step == SqlQuery::StepResult::FAILED)
            {
                LOG(ERROR) << "Unable to read the hosts of workspace" << workspace_id << ":"
                           << db().lastError();
                return QList<HostId>();
            }
            if (step == SqlQuery::StepResult::DONE)
                break;

            result.append(static_cast<HostId>(query.columnUInt64(0)));
        }

        return result;
    }

    if (scope != ProfileStorage::kScopeSpace)
        return result;

    bool ok = false;
    const qint64 group_id = QString::fromStdString(scope_id).toLongLong(&ok);
    if (!ok || group_id <= 0)
        return result;

    // The group and every group below it: a profile of a folder reaches the folders inside it
    // too, which is what makes "a folder inside the hierarchy" work. The depth column stops a
    // loop in the tree instead of spinning on it.
    SqlQuery query(db(),
                   "WITH RECURSIVE subtree(id, depth) AS ("
                   "  SELECT ?, 0"
                   "  UNION ALL"
                   "  SELECT g.id, s.depth + 1 FROM host_groups g JOIN subtree s "
                   "  ON g.parent_id = s.id WHERE s.depth < ?)"
                   "SELECT DISTINCT hw.host_id FROM host_workspaces hw "
                   "WHERE hw.group_id IN (SELECT id FROM subtree)");
    query.addInt64(group_id);
    query.addInt64(kMaxDepth);

    while (true)
    {
        const SqlQuery::StepResult step = query.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to read the hosts of group" << group_id << ":"
                       << db().lastError();
            return QList<HostId>();
        }
        if (step == SqlQuery::StepResult::DONE)
            break;

        result.append(static_cast<HostId>(query.columnUInt64(0)));
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QList<HostId> ProfileReconcile::hostsOfProfile(const std::string& profile_id) const
{
    QList<HostId> result;

    if (!isValid() || profile_id.empty())
        return result;

    // The assignments live in the profile storage, the hosts of a place in the router database:
    // the two are read from where they are kept.
    QList<ProfileStorage::Assignment> assignments;
    if (storage_.assignmentsOfProfile(profile_id, &assignments) != proto::router::kErrorOk)
        return result;

    QSet<HostId> seen;

    for (const ProfileStorage::Assignment& assignment : std::as_const(assignments))
    {
        // A space that is not a default any more is taken here as well: its hosts may still carry
        // a row from when it was, and the reconcile below is what drops it.
        const QList<HostId> reached =
            hostsOfScope(assignment.scope, assignment.scope_id);

        for (const HostId host_id : reached)
        {
            if (!seen.contains(host_id))
            {
                seen.insert(host_id);
                result.append(host_id);
            }
        }
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QList<ProfileStorage::Profile> ProfileReconcile::credentialsProfilesOf(HostId host_id) const
{
    QList<ProfileStorage::Profile> result;

    if (!isValid() || host_id == kInvalidHostId)
        return result;

    QList<ProfileStorage::Profile> profiles;
    if (storage_.list(&profiles) != proto::router::kErrorOk)
        return result;

    QList<ProfileStorage::Assignment> assignments;
    if (storage_.assignments(&assignments) != proto::router::kErrorOk)
        return result;

    const std::string host_id_text = hostIdToString(host_id).toStdString();

    const QList<std::string> ids = ProfileStorage::resolveAll(
        profiles, assignments, host_id_text, spaceChain(host_id), workspaceChain(host_id),
        ProfileStorage::kKindCredentials, noDefaultPlaces(host_id));

    for (const std::string& id : ids)
    {
        for (const ProfileStorage::Profile& profile : std::as_const(profiles))
        {
            if (profile.id == id && profile.version >= 1)
            {
                result.append(profile);
                break;
            }
        }
    }

    // The freeze, from the union's side: an applied credentials profile the flags refuse but
    // the host still reaches as a default of its chains stays on the host - its users are
    // still the host's users, so they stay a source of the union too, or the next replace_users
    // would take them off along with the flag. The users are the ones of the version the host
    // carries - the snapshot the row kept at the application - not of a newer version the
    // profile was edited into since: the host never got them, and sending them would take the
    // frozen ones off with them. Appended after the resolved ones: the resolution order is what
    // the precedence and the initiator of the command read, and a frozen profile wins nothing.
    // A profile the resolved list already carries is not repeated.
    QList<ProfileStorage::ApplyState> rows;
    if (storage_.statesForHost(host_id_text, &rows) == proto::router::kErrorOk)
    {
        const QList<std::string> reachable = ProfileStorage::resolveAll(
            profiles, assignments, host_id_text, spaceChain(host_id), workspaceChain(host_id),
            ProfileStorage::kKindCredentials);

        QSet<QString> reachable_ids;
        for (const std::string& id : reachable)
            reachable_ids.insert(QString::fromStdString(id));

        for (const ProfileStorage::ApplyState& row : std::as_const(rows))
        {
            if (row.state != ProfileStorage::kStateApplied)
                continue;

            const QString profile_id = QString::fromStdString(row.profile_id);
            if (!reachable_ids.contains(profile_id))
                continue;

            bool taken = false;
            for (const ProfileStorage::Profile& profile : std::as_const(result))
            {
                if (profile.id == row.profile_id)
                {
                    taken = true;
                    break;
                }
            }
            if (taken)
                continue;

            // The profile as the storage carries it - the name and the author of the current
            // one, which is all there is to carry beside the payload.
            const ProfileStorage::Profile* current = nullptr;
            for (const ProfileStorage::Profile& profile : std::as_const(profiles))
            {
                if (profile.id == row.profile_id && profile.version >= 1 &&
                    profile.kind == ProfileStorage::kKindCredentials)
                {
                    current = &profile;
                    break;
                }
            }

            if (current)
            {
                ProfileStorage::Profile frozen = *current;

                // The snapshot of the version the host carries: the profile may have been
                // edited since - a newer version the host never got - and the union must carry
                // the users the host was actually given, or the next replace_users would take
                // them off while the row still says the old version is applied. The version of
                // the row goes with it: the answer confirms at the version the row carries, not
                // at the edited one, and the snapshot it writes back is this very one. A row
                // written before the snapshot existed carries none - the current profile is
                // what there is to read then, the way it was read before.
                if (!row.applied_payload.empty())
                {
                    frozen.payload = row.applied_payload;
                    frozen.version = row.version;
                }

                result.append(frozen);
            }
            else if (!row.applied_payload.empty())
            {
                // The profile is gone from the storage and the row keeps the snapshot: its
                // users are still the host's users, and the snapshot is all there is left of
                // them.
                ProfileStorage::Profile frozen;
                frozen.id = row.profile_id;
                frozen.kind = ProfileStorage::kKindCredentials;
                frozen.payload = row.applied_payload;
                frozen.version = row.version;
                result.append(frozen);
            }
        }
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
// The profiles |host_id| owes right now, read from the storage.
QList<std::string> ProfileReconcile::wantedProfiles(HostId host_id) const
{
    QList<std::string> wanted;

    const QString host = hostIdToString(host_id);
    if (host.isEmpty())
        return wanted;

    QList<ProfileStorage::Profile> profiles;
    if (storage_.list(&profiles) != proto::router::kErrorOk)
        return wanted;

    QList<ProfileStorage::Assignment> assignments;
    if (storage_.assignments(&assignments) != proto::router::kErrorOk)
        return wanted;

    return wantedOf(host_id, profiles, assignments);
}

//--------------------------------------------------------------------------------------------------
// The owed profiles of |host_id| from the records it was read with. A host_config is one
// profile - the winner of the resolution, as before. The credentials are every profile that
// applies to the host: the users of the host are the union of all of them, so a change of any
// one of them - also of a profile that never "won" anything - re-queues the union.
QList<std::string> ProfileReconcile::wantedOf(
    HostId host_id, const QList<ProfileStorage::Profile>& profiles,
    const QList<ProfileStorage::Assignment>& assignments) const
{
    const QString host = hostIdToString(host_id);
    if (host.isEmpty())
        return QList<std::string>();

    const std::string host_id_text = host.toStdString();
    const QStringList chain = spaceChain(host_id);
    const QStringList workspace_chain = workspaceChain(host_id);

    QHash<std::string, qint64> version_of;
    for (const ProfileStorage::Profile& profile : std::as_const(profiles))
        version_of.insert(profile.id, profile.version);

    QList<std::string> wanted;
    const auto want = [&wanted, &version_of](const std::string& profile_id)
    {
        // A profile the list does not carry (or carries at no version) cannot be applied, so it
        // is not owed either.
        if (version_of.value(profile_id, 0) >= 1 && !wanted.contains(profile_id))
            wanted.append(profile_id);
    };

    want(ProfileStorage::resolve(profiles, assignments, host_id_text, chain, workspace_chain,
                                 ProfileStorage::kKindHostConfig, noDefaultPlaces(host_id)));

    for (const std::string& profile_id : ProfileStorage::resolveAll(
             profiles, assignments, host_id_text, chain, workspace_chain,
             ProfileStorage::kKindCredentials, noDefaultPlaces(host_id)))
    {
        want(profile_id);
    }

    return wanted;
}

//--------------------------------------------------------------------------------------------------
void ProfileReconcile::reconcileHost(HostId host_id, bool allow_freeze)
{
    const QString host = hostIdToString(host_id);
    if (host.isEmpty())
        return;

    const std::string host_id_text = host.toStdString();

    QList<ProfileStorage::Profile> profiles;
    if (storage_.list(&profiles) != proto::router::kErrorOk)
        return;

    QList<ProfileStorage::Assignment> assignments;
    if (storage_.assignments(&assignments) != proto::router::kErrorOk)
        return;

    const QStringList chain = spaceChain(host_id);
    const QStringList workspace_chain = workspaceChain(host_id);

    // What the host owes now - the very computation the force apply re-queues by.
    const QList<std::string> wanted = wantedOf(host_id, profiles, assignments);

    // The version of every profile, what the queue below takes for the owed ones.
    QHash<std::string, qint64> version_of;
    for (const ProfileStorage::Profile& profile : std::as_const(profiles))
        version_of.insert(profile.id, profile.version);

    QList<ProfileStorage::ApplyState> rows;
    if (storage_.statesForHost(host_id_text, &rows) != proto::router::kErrorOk)
        return;

    QHash<std::string, ProfileStorage::ApplyState> known;
    for (const ProfileStorage::ApplyState& row : std::as_const(rows))
        known.insert(row.profile_id, row);

    // The ids a kind still resolves to when the inheritance flags are ignored: the reach a
    // frozen row is judged by. resolveAll with its default empty no_defaults is exactly that
    // resolution - the flags are what the freeze looks past, nothing else is added or taken
    // away. Computed per kind on first need, so the common reconcile never pays for it.
    QHash<QString, QSet<QString>> reachable_cache;
    const auto reachable_without_flags = [&](const std::string& kind) -> QSet<QString>
    {
        const QString key = QString::fromStdString(kind);

        const auto it = reachable_cache.constFind(key);
        if (it != reachable_cache.constEnd())
            return it.value();

        QSet<QString> ids;
        for (const std::string& profile_id : ProfileStorage::resolveAll(
                 profiles, assignments, host_id_text, chain, workspace_chain, kind))
        {
            ids.insert(QString::fromStdString(profile_id));
        }

        reachable_cache[key] = std::move(ids);
        return reachable_cache.value(key);
    };

    // Everything the host carried a row for and no longer resolves to is taken off it: the
    // assignment was dropped, the host turned the inheritance off or the profile was deleted.
    // The exception is the freeze: an applied row whose profile the flags refuse but the host
    // still reaches as a default of its chains stays applied - the host keeps the profile,
    // frozen and without updates, and nothing is removed. A row that was never applied
    // (pending) and a profile the chains no longer reach (the host moved away, the assignment
    // or the profile is gone) are not frozen and fall through as before. A row the host carries
    // becomes an unapplication - its removal is performed by the application run when the host
    // is back: a credentials profile takes its users off, a host_config profile resets the
    // settings of the applied snapshot to their defaults. A row with nothing to take off (the
    // host never got the profile, or an old config row without a snapshot) goes instead. An
    // unapplication already queued stays queued.
    // The freeze is a rule about the flags, so a reconcile that does not allow it (|allow_freeze|
    // off - the host moved to another place) skips it entirely: the applied rows of the place it
    // left are no longer owed and fall through to the path above, however reachable they still
    // are. The move is a change of place, and the old defaults go with the place.
    for (const ProfileStorage::ApplyState& row : std::as_const(rows))
    {
        if (wanted.contains(row.profile_id))
            continue;

        if (row.state == ProfileStorage::kStateUnapply)
            continue;

        const ProfileStorage::Profile* profile = nullptr;
        for (const ProfileStorage::Profile& candidate : std::as_const(profiles))
        {
            if (candidate.id == row.profile_id)
                profile = &candidate;
        }

        // The freeze: applied, no longer owed, yet still reachable as a default when the
        // flags are ignored - the host keeps it, the row is left alone.
        if (allow_freeze && row.state == ProfileStorage::kStateApplied && profile &&
            reachable_without_flags(profile->kind).contains(
                QString::fromStdString(row.profile_id)))
        {
            continue;
        }

        if (profile && profile->kind != ProfileStorage::kKindCredentials)
        {
            // A host_config row the host carries becomes an unapplication: the run resets the
            // settings of the applied snapshot to their defaults. A row the host never got - or
            // an old one without a snapshot, which has nothing to reset - goes as before.
            if (row.host_has_profile && !row.applied_payload.empty())
            {
                if (storage_.enqueueUnapply(host_id_text, row.profile_id, row.version,
                                            QStringList()) == proto::router::kErrorOk)
                {
                    LOG(INFO) << "Host config profile" << row.profile_id << "to be reset on host"
                              << host_id;
                }
            }
            else
            {
                storage_.dequeue(host_id_text, row.profile_id);
            }
            continue;
        }

        // A row that was created from scratch - the profile was assigned and taken away
        // before the host ever came, so it never carried the profile (the flag says so).
        // There are no users on the host to take off: the row goes, it does not become an
        // unapplication - the same rule the remove() path follows for manual users.
        if (!row.host_has_profile)
        {
            storage_.dequeue(host_id_text, row.profile_id);
            continue;
        }

        // The users to take off: from the profile when it still exists, from the row's own
        // detail when it does not (a deleted profile - its row was converted at the delete,
        // with the names recorded, so this is the defensive path).
        QStringList user_names;

        if (profile)
        {
            const QJsonDocument payload_doc =
                QJsonDocument::fromJson(QByteArray::fromStdString(profile->payload));
            if (payload_doc.isArray())
            {
                for (const QJsonValue& user : payload_doc.array())
                    user_names.append(user.toObject().value("name").toString());
            }
        }
        else
        {
            const QJsonDocument detail_doc =
                QJsonDocument::fromJson(QByteArray::fromStdString(row.detail));
            if (detail_doc.isArray())
            {
                for (const QJsonValue& name : detail_doc.array())
                    user_names.append(name.toString());
            }
        }

        if (storage_.enqueueUnapply(host_id_text, row.profile_id, row.version, user_names) ==
            proto::router::kErrorOk)
        {
            LOG(INFO) << "Profile" << row.profile_id << "to be unapplied on host" << host_id;
        }
    }

    for (const std::string& profile_id : wanted)
    {
        const qint64 version = version_of.value(profile_id, 0);

        const auto it = known.constFind(profile_id);
        if (it != known.constEnd() && it->state == ProfileStorage::kStateApplied &&
            it->version == version)
        {
            // The host has this very version already: nothing is queued and nothing is logged.
            continue;
        }

        if (storage_.enqueue(host_id_text, profile_id, version) == proto::router::kErrorOk)
        {
            LOG(INFO) << "Profile" << profile_id << "v" << version << "queued for host"
                      << host_id;
        }
    }
}

//--------------------------------------------------------------------------------------------------
void ProfileReconcile::reconcileHosts(const QList<HostId>& host_ids, bool allow_freeze)
{
    for (const HostId host_id : host_ids)
        reconcileHost(host_id, allow_freeze);
}
