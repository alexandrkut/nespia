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
#include <QSet>
#include <QString>
#include <QStringList>

#include "base/peer/host_id.h"
#include "router/storage/database_store.h"
#include "router/storage/profile_storage.h"

// The states of inheritance, as host_workspaces.inherit_state and host_groups.inherit_state keep
// them. A host state of auto says the host made no choice of its own and the flags of its groups
// decide; a group has no auto - its rows carry enabled or disabled only. On a host the legacy
// "enabled" (1) reads as auto: it no longer overrides the folders, the default inheritance is
// what every state but the personal refusal gives.
constexpr int kInheritAuto = 0;
constexpr int kInheritEnabled = 1;
constexpr int kInheritDisabled = 2;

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
    // folders in the order of the memberships, then the defaults of the workspaces - a workspace
    // the host does not take defaults from, and the folders of it, contribute nothing. After
    // them come the frozen ones: the applied profiles the flags refuse but the host still
    // reaches as a default of its chains - they stay on the host, so their users stay a source
    // of the union too, or the next replace_users would take them off.
    QList<ProfileStorage::Profile> credentialsProfilesOf(HostId host_id) const;

    // The places whose defaults |host_id| does not take, as the ids the resolution compares
    // against: the workspaces the host turned the inheritance off in (or whose folders did),
    // and the folders of those workspaces above the cut. A workspace id carries the mark of
    // ProfileStorage::kNoDefaultsWorkspacePrefix - the ids of the two tables are counted
    // separately, so a folder can carry the number of its workspace - folder ids stay bare.
    // The rule, per membership of the host:
    // a membership the host turned off (inherit_state 2) refuses its workspace and every
    // folder of its chain; every other state - auto (0), the legacy "enabled" (1), which
    // reads as the default inheritance now, and anything the column should never hold -
    // walks its folder chain from the folder of the host up to the root and stops at the
    // first disabled folder: that folder and the ones below it keep their defaults flowing
    // to the hosts inside, while the folders over it and the workspace are refused. Several
    // disabled folders in one chain are cut by the nearest one, which takes the rest of them
    // with everything else above it.
    QSet<QString> noDefaultPlaces(HostId host_id) const;

    // The profiles |host_id| owes right now: the winner of the host_config resolution and every
    // credentials profile of the union, by the very computation reconcileHost runs - the
    // inheritance flags, the cut and the versions taken into it. A profile the list does not
    // carry (or carries at no version) is not in it. The force apply re-queues by this list, so
    // the two can never disagree about what the host owes.
    QList<std::string> wantedProfiles(HostId host_id) const;

    // Re-queues what |host_id| owes from what it resolves to now, and drops the rows of the
    // profiles it no longer resolves to. Idempotent: a host that already has the right version
    // applied is left saying so.
    // |allow_freeze| decides whether the freeze rule holds an applied row the inheritance flags
    // refuse but the host still reaches as a default. It is on for every flag action - turning
    // the inheritance off keeps what the host already had - and off for a move: a host that
    // changed its place owes the defaults of the place it left no more, so its stale applied
    // rows fall through to the normal path (unapplication with the user names, config row
    // dropped) instead of staying frozen.
    void reconcileHost(HostId host_id, bool allow_freeze = true);
    void reconcileHosts(const QList<HostId>& host_ids, bool allow_freeze = true);

private:
    ProfileStorage& storage_;

    // The owed profiles of |host_id| from the records it was read with - the computation
    // wantedProfiles and reconcileHost share.
    QList<std::string> wantedOf(HostId host_id,
                                const QList<ProfileStorage::Profile>& profiles,
                                const QList<ProfileStorage::Assignment>& assignments) const;

    Q_DISABLE_COPY_MOVE(ProfileReconcile)
};

#endif // ROUTER_PROFILE_RECONCILE_H
