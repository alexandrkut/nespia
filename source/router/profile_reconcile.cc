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
void ProfileReconcile::reconcileHost(HostId host_id)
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

    // What the host owes now: at most one profile of each kind.
    const char* kinds[] = { ProfileStorage::kKindHostConfig, ProfileStorage::kKindCredentials };
    std::string wanted[2];
    qint64 versions[2] = { 0, 0 };

    for (int i = 0; i < 2; ++i)
    {
        wanted[i] =
            ProfileStorage::resolve(profiles, assignments, host_id_text, chain, kinds[i]);

        if (wanted[i].empty())
            continue;

        for (const ProfileStorage::Profile& profile : std::as_const(profiles))
        {
            if (profile.id == wanted[i])
            {
                versions[i] = profile.version;
                break;
            }
        }

        // A profile the list does not carry cannot be applied, so it is not owed either.
        if (versions[i] < 1)
            wanted[i].clear();
    }

    QList<ProfileStorage::ApplyState> rows;
    if (storage_.statesForHost(host_id_text, &rows) != proto::router::kErrorOk)
        return;

    QHash<std::string, ProfileStorage::ApplyState> known;
    for (const ProfileStorage::ApplyState& row : std::as_const(rows))
        known.insert(row.profile_id, row);

    // Everything the host carried a row for and no longer resolves to goes: the assignment was
    // dropped or the profile was deleted.
    for (const ProfileStorage::ApplyState& row : std::as_const(rows))
    {
        if (row.profile_id != wanted[0] && row.profile_id != wanted[1])
            storage_.dequeue(host_id_text, row.profile_id);
    }

    for (int i = 0; i < 2; ++i)
    {
        if (wanted[i].empty())
            continue;

        const auto it = known.constFind(wanted[i]);
        if (it != known.constEnd() && it->state == ProfileStorage::kStateApplied &&
            it->version == versions[i])
        {
            // The host has this very version already: nothing is queued and nothing is logged.
            continue;
        }

        if (storage_.enqueue(host_id_text, wanted[i], versions[i]) == proto::router::kErrorOk)
        {
            LOG(INFO) << "Profile" << wanted[i] << "v" << versions[i] << "queued for host"
                      << host_id;
        }
    }
}

//--------------------------------------------------------------------------------------------------
void ProfileReconcile::reconcileHosts(const QList<HostId>& host_ids)
{
    for (const HostId host_id : host_ids)
        reconcileHost(host_id);
}
