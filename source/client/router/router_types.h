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

#ifndef CLIENT_ROUTER_ROUTER_TYPES_H
#define CLIENT_ROUTER_ROUTER_TYPES_H

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>

#include "base/crypto/secure_string.h"
#include "base/peer/host_id.h"

// The plain records of the router client, shared between the controller, the sessions, the cache
// and the UI. They live here so a widget can hold them without depending on the class that owns them.

struct RouterEvent
{
    enum class Severity
    {
        INFO,
        WARNING,
        CRITICAL
    };

    QDateTime time;
    Severity severity = Severity::INFO;
    QString text;
};

enum class RouterStatus
{
    OFFLINE,
    CONNECTING,
    TWO_FACTOR,
    ONLINE,
    UNREADABLE
};

// Workspace data shared between the router session and the UI. Outgoing, entry_id == 0 means add
// and > 0 means modify; the user list is the complete membership the workspace is to have; the
// landing mark is part of the same whole-state save (1 - every newly approved host is placed
// here, at most one space of the router carries it). The hosts of a workspace are claimed one by
// one, through editHost().
struct RouterWorkspace
{
    qint64 revision = 0;
    qint64 entry_id = 0;
    QString name;
    QString comment;
    QList<qint64> user_ids;
    qint64 landing = 0;
};

struct RouterWorkspaceList
{
    QString error_code;
    QList<RouterWorkspace> workspaces;
};

struct RouterHost
{
    qint64 revision = 0;
    HostId host_id = kInvalidHostId;
    qint64 workspace_id = 0;
    qint64 group_id = 0;
    QList<QPair<qint64, qint64>> memberships; // (workspace_id, group_id)
    // The host's own decision about each workspace it is a member of, by workspace_id:
    // 0 - auto (the host made no choice, the folders decide), 1 - it takes the defaults of the
    // workspace, 2 - it takes none of them, its explicit assignments only. A workspace the
    // record does not mention reads as auto.
    QHash<qint64, qint64> workspace_inheritance;
    QString display_name;
    QString computer_name;
    QString cpu_arch;
    QString version;
    QString os_name;
    QString address;
    QString comment;
    qint64 last_connect = 0;
    qint64 last_modify = 0;
    bool online = false;
    QString update_channel;
};

struct RouterHostList
{
    QString error_code;
    qint64 workspace_id = 0; // Echo of the request.
    qint64 group_id = 0;     // Echo of the request.
    qint64 total_count = 0;  // Hosts in the whole scope, not just in this page.
    QList<RouterHost> hosts;
};

struct RouterTempHost
{
    HostId temp_id = kInvalidHostId;
    QString computer_name;
    QString version;
    QString os_name;
    QString address;
    bool portable = false;
    qint64 connect_time = 0;
};

struct RouterTempHostList
{
    QString error_code;
    qint64 total_count = 0;
    QList<RouterTempHost> hosts;
};

struct RouterGroup
{
    qint64 revision = 0;
    qint64 entry_id = 0;
    qint64 workspace_id = 0; // Workspace that owns the group.
    qint64 parent_id = 0;    // 0 means the group sits at the workspace root.
    QString name;
    QString comment;
    // Whether the hosts under the group take the default profiles at all: 1 - they do, 2 - they
    // take none, only what they are assigned by name. 0 reads as 1 - a router that predates the
    // field leaves it unset, and the unset value stands for the default state.
    qint64 inheritance = 0;
};

struct RouterGroupList
{
    QString error_code;
    qint64 workspace_id = 0; // Echo of the request.
    QList<RouterGroup> groups;
};

// Whether a version string comes from a build of the mod, which is what tells a host that
// answers the mod commands from one that does not.
//
// Two forms count: the legacy "-mod" mark of the 3.1.x-3.7.1 line, which those builds carried in
// their version, and a version of four numeric segments - the fourth number is the build of the
// line of the versions, and only the mod has one: an upstream release is always three-segmented
// ("3.8.3"), because its sources define no ASPIA_VERSION_BUILD. A string that is not a version at
// all is not a mod build.
inline bool isModHostVersion(const QString& version)
{
    if (version.contains(QLatin1String("-mod")))
        return true;

    const QStringList parts = version.split(QLatin1Char('.'));
    if (parts.size() != 4)
        return false;

    for (const QString& part : parts)
    {
        bool is_number = false;
        part.toInt(&is_number);
        if (!is_number)
            return false;
    }

    return true;
}

Q_DECLARE_METATYPE(RouterWorkspace)
Q_DECLARE_METATYPE(RouterWorkspaceList)
Q_DECLARE_METATYPE(RouterHost)
Q_DECLARE_METATYPE(RouterHostList)
Q_DECLARE_METATYPE(RouterTempHost)
Q_DECLARE_METATYPE(RouterTempHostList)
Q_DECLARE_METATYPE(RouterGroup)
Q_DECLARE_METATYPE(RouterGroupList)

#endif // CLIENT_ROUTER_ROUTER_TYPES_H
