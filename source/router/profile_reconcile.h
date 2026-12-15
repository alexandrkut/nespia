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

#ifndef ROUTER_PROFILE_RECONCILE_H
#define ROUTER_PROFILE_RECONCILE_H

#include <string>

#include <QList>
#include <QString>
#include <QStringList>

#include "base/peer/host_id.h"
#include "router/storage/database_store.h"
#include "router/storage/profile_storage.h"

// Works out which hosts a change to the profiles reaches, and what each of them owes after it.
// The tree of the hosts comes from the router database (host_workspaces and host_groups), the
// queue from the profile storage; the resolution itself is ProfileStorage::resolve.
class ProfileReconcile final : public DatabaseStore
{
public:
    ProfileReconcile(Database& database, ProfileStorage& storage);
    ~ProfileReconcile() = default;

    // The spaces of |host_id|: one chain per membership, in the order the memberships were added,
    // each chain running from the group of the host up through its parents to the root of the
    // tree. A host at the root of a workspace sits in no group, so that chain is empty. The order
    // of the chain is what decides which of several host_config profiles a host takes - the
    // nearest ancestor is the first one of the chain with a default - and the order the users of
    // the credentials profiles are assembled into their union in.
    QStringList spaceChain(HostId host_id) const;

    // The workspaces of |host_id|, in the order the memberships were added - the second chain
    // the resolution walks, after the spaces. A host at the root of a workspace has no space
    // chain, so this is the chain that reaches it; a host with no memberships has neither.
    QStringList workspaceChain(HostId host_id) const;

    // The hosts a profile reaches: the ones assigned to it by name, and the ones of the spaces
    // it is attached to (sub-groups included) and of the workspaces it is attached to.
    QList<HostId> hostsOfProfile(const std::string& profile_id) const;

    // The hosts of one place: a space brings the hosts of the group and of every group below it,
    // a workspace brings every member host (root ones included), a host brings itself.
    QList<HostId> hostsOfScope(const std::string& scope, const std::string& scope_id) const;

    // The credentials profiles that apply to |host_id|, in the order their users are assembled
    // into the union the host is sent: explicit assignments first, then the defaults of the
    // folders in the order of the memberships, then the defaults of the workspaces, an excluded
    // profile never. This is the source list of the one replace_users of the application run.
    QList<ProfileStorage::Profile> credentialsProfilesOf(HostId host_id) const;

    // Re-queues what |host_id| owes from what it resolves to now, and drops the rows of the
    // profiles it no longer resolves to. Idempotent: a host that already has the right version
    // applied is left saying so.
    void reconcileHost(HostId host_id);
    void reconcileHosts(const QList<HostId>& host_ids);

private:
    ProfileStorage& storage_;

    Q_DISABLE_COPY_MOVE(ProfileReconcile)
};

#endif // ROUTER_PROFILE_RECONCILE_H
