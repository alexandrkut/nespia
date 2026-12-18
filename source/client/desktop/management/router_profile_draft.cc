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

#include <QCoreApplication>
#include <QSet>

#include <algorithm>

#include "client/desktop/management/router_profile_params.h"

namespace {

//--------------------------------------------------------------------------------------------------
// The key of one assignment place for one profile: who is attached where. A profile created in
// this draft has no id yet - its name is the key then.
QString placeKey(const RouterProfileDraft::Entry& entry)
{
    const QString who = entry.profile_id.isEmpty()
                            ? QStringLiteral("name:%1").arg(entry.profile_name)
                            : QStringLiteral("id:%1").arg(entry.profile_id);
    return who + QLatin1Char('|') + entry.scope + QLatin1Char('|') + entry.scope_id;
}

//--------------------------------------------------------------------------------------------------
// The leaf keys of a host_config payload whose values differ between two versions of it, as
// "system.<key>" / "database.<key>" in a fixed order - what a host_config edit line of the
// confirmation names.
QStringList changedConfigKeys(const QJsonObject& before, const QJsonObject& after)
{
    const char* const keys[] = { "update_channel",
                                 "update_server",
                                 "update_check_frequency",
                                 "auto_update_enabled",
                                 "preferred_video_capturer",
                                 "application_shutdown_disabled",
                                 "tcp_port",
                                 "router_enabled",
                                 "router_address",
                                 "router_public_key",
                                 "connect_confirmation",
                                 "no_user_action",
                                 "auto_confirmation_interval",
                                 "password_hash",
                                 "password_hash_salt",
                                 "one_time_password",
                                 "one_time_password_expire",
                                 "one_time_password_length",
                                 "one_time_password_characters" };

    QStringList changed;
    for (const char* key : keys)
    {
        const QString section_name = QString::fromLatin1(key).startsWith(QLatin1String("update_")) ||
                                             QString::fromLatin1(key) ==
                                                 QLatin1String("auto_update_enabled") ||
                                             QString::fromLatin1(key) ==
                                                 QLatin1String("preferred_video_capturer") ||
                                             QString::fromLatin1(key) ==
                                                 QLatin1String("application_shutdown_disabled")
                                         ? QStringLiteral("system")
                                         : QStringLiteral("database");
        const QJsonValue old_value = before.value(section_name).toObject().value(key);
        const QJsonValue new_value = after.value(section_name).toObject().value(key);
        if (old_value != new_value)
            changed.append(section_name + QLatin1Char('.') + QLatin1String(key));
    }

    return changed;
}

//--------------------------------------------------------------------------------------------------
// The names themselves in the case they were written with: the set of |names| whose lower-case
// form is not in |other|.
QStringList onlyIn(const QStringList& names, const QStringList& other)
{
    QSet<QString> others;
    for (const QString& name : other)
        others.insert(name.toLower());

    QStringList result;
    for (const QString& name : names)
    {
        if (!others.contains(name.toLower()))
            result.append(name);
    }
    return result;
}

//--------------------------------------------------------------------------------------------------
// The sending rank of an operation: creations and edits first, the flags of the inheritance
// after them, assignments after the flags, deletions last. The flag comes before the
// assignments on purpose: it decides whether the hosts take the defaults of their workspaces
// at all, and the journal of the application reads as a story with the decision first.
int rankOf(RouterProfileDraft::Operation operation)
{
    switch (operation)
    {
        case RouterProfileDraft::Operation::ADD:
        case RouterProfileDraft::Operation::MODIFY:    return 0;
        case RouterProfileDraft::Operation::SET_INHERITANCE: return 1;
        case RouterProfileDraft::Operation::ASSIGN:
        case RouterProfileDraft::Operation::UNASSIGN:  return 2;
        case RouterProfileDraft::Operation::REMOVE:    return 3;
    }

    return 2;
}

//--------------------------------------------------------------------------------------------------
// The key of one staged flag of the inheritance: the place it turns, so a second staging of
// the same place replaces the first instead of leaving two commands for one flag.
QString flagKey(const RouterProfileDraft::Entry& entry)
{
    return entry.scope == QLatin1String("host")
               ? QStringLiteral("h/%1/%2").arg(entry.scope_id).arg(entry.workspace_id)
               : QStringLiteral("g/%1").arg(entry.scope_id);
}

} // namespace

//--------------------------------------------------------------------------------------------------
void RouterProfileDraft::stage(Entry entry)
{
    const auto erase_if = [this](const auto& predicate)
    {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(), predicate),
                       entries_.end());
    };

    switch (entry.operation)
    {
        case Operation::ADD:
        {
            erase_if([&entry](const Entry& staged)
            {
                return staged.operation == Operation::ADD &&
                       staged.profile_name.compare(entry.profile_name, Qt::CaseInsensitive) == 0;
            });
            break;
        }
        case Operation::MODIFY:
        {
            // An edit of a profile whose deletion is staged brings it back.
            erase_if([&entry](const Entry& staged)
            {
                return staged.operation == Operation::REMOVE &&
                       staged.profile_id == entry.profile_id;
            });

            for (Entry& staged : entries_)
            {
                if (staged.operation == Operation::MODIFY &&
                    staged.profile_id == entry.profile_id)
                {
                    // One entry per profile, the latest params - the sequence number stays,
                    // so the place in the sending order is where the first edit put it.
                    const qint64 seq = staged.seq;
                    staged = entry;
                    staged.seq = seq;
                    return;
                }
            }
            break;
        }
        case Operation::REMOVE:
        {
            // Only the delete remains: its staged edits and assignments go with it - the
            // assignments of the profile go on the router when it does.
            erase_if([&entry](const Entry& staged)
            {
                return staged.profile_id == entry.profile_id ||
                       (!entry.profile_id.isEmpty() && staged.profile_name == entry.profile_name &&
                        staged.profile_id.isEmpty());
            });
            break;
        }
        case Operation::ASSIGN:
        {
            const QString key = placeKey(entry);

            // An assignment and its taking away cancel each other out of the draft.
            erase_if([&key](const Entry& staged)
            {
                return staged.operation == Operation::UNASSIGN && placeKey(staged) == key;
            });

            for (Entry& staged : entries_)
            {
                if (staged.operation == Operation::ASSIGN && placeKey(staged) == key)
                {
                    const qint64 seq = staged.seq;
                    staged = entry;
                    staged.seq = seq;
                    return;
                }
            }
            break;
        }
        case Operation::UNASSIGN:
        {
            const QString key = placeKey(entry);

            for (int i = 0; i < entries_.size(); ++i)
            {
                if (entries_.at(i).operation == Operation::ASSIGN &&
                    placeKey(entries_.at(i)) == key)
                {
                    // The pair is staged and taken away again before Apply: nothing to send.
                    entries_.removeAt(i);
                    return;
                }
            }

            for (Entry& staged : entries_)
            {
                if (staged.operation == Operation::UNASSIGN && placeKey(staged) == key)
                {
                    const qint64 seq = staged.seq;
                    staged = entry;
                    staged.seq = seq;
                    return;
                }
            }
            break;
        }
        case Operation::SET_INHERITANCE:
        {
            const QString key = flagKey(entry);

            // One flag per place: staged again - the other direction, or the same one - the
            // earlier staging goes and the sequence number of the place in the sending order
            // stays where it was.
            for (Entry& staged : entries_)
            {
                if (staged.operation == Operation::SET_INHERITANCE && flagKey(staged) == key)
                {
                    const qint64 seq = staged.seq;
                    staged = entry;
                    staged.seq = seq;
                    return;
                }
            }
            break;
        }
    }

    entry.seq = next_seq_++;
    entries_.append(entry);
}

//--------------------------------------------------------------------------------------------------
QList<RouterProfileDraft::Entry> RouterProfileDraft::orderedEntries() const
{
    QList<Entry> ordered = entries_;

    std::stable_sort(ordered.begin(), ordered.end(), [](const Entry& first, const Entry& second)
    {
        return rankOf(first.operation) < rankOf(second.operation);
    });

    return ordered;
}

//--------------------------------------------------------------------------------------------------
void RouterProfileDraft::removeBySeq(qint64 seq)
{
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [seq](const Entry& entry) { return entry.seq == seq; }),
                   entries_.end());
}

//--------------------------------------------------------------------------------------------------
void RouterProfileDraft::removeStagedFlag(const Entry& entry)
{
    const QString key = flagKey(entry);

    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&key](const Entry& staged)
                                  {
                                      return staged.operation == Operation::SET_INHERITANCE &&
                                             flagKey(staged) == key;
                                  }),
                   entries_.end());
}

//--------------------------------------------------------------------------------------------------
void RouterProfileDraft::clear()
{
    entries_.clear();
}

//--------------------------------------------------------------------------------------------------
const RouterProfileDraft::Entry* RouterProfileDraft::findModify(const QString& profile_id) const
{
    for (const Entry& entry : entries_)
    {
        if (entry.operation == Operation::MODIFY && entry.profile_id == profile_id)
            return &entry;
    }

    return nullptr;
}

//--------------------------------------------------------------------------------------------------
bool RouterProfileDraft::hasDelete(const QString& profile_id) const
{
    for (const Entry& entry : entries_)
    {
        if (entry.operation == Operation::REMOVE && entry.profile_id == profile_id)
            return true;
    }

    return false;
}

//--------------------------------------------------------------------------------------------------
// static
QJsonObject RouterProfileDraft::paramsOf(const Entry& entry,
                                         const QString& resolved_profile_id)
{
    switch (entry.operation)
    {
        case Operation::ADD:
        case Operation::MODIFY:
        {
            return entry.params;
        }
        case Operation::REMOVE:
        {
            QJsonObject params;
            params.insert("id", entry.profile_id);
            return params;
        }
        case Operation::ASSIGN:
        {
            return RouterProfileParams::assignParams(
                resolved_profile_id.isEmpty() ? entry.profile_id : resolved_profile_id,
                entry.scope, entry.scope_id, entry.is_default);
        }
        case Operation::UNASSIGN:
        {
            return RouterProfileParams::unassignParams(
                resolved_profile_id.isEmpty() ? entry.profile_id : resolved_profile_id,
                entry.scope, entry.scope_id);
        }
        case Operation::SET_INHERITANCE:
        {
            // The params of the state command of the router, in the shape the toggle of the
            // inheritance used to send them: the host with its workspace, the folder with
            // itself, and the state by word either way.
            QJsonObject params;
            if (entry.scope == QLatin1String("host"))
            {
                params.insert("host_id", entry.scope_id);
                params.insert("workspace_id", entry.workspace_id);
            }
            else
            {
                params.insert("group_id", entry.scope_id.toLongLong());
            }

            params.insert("state", entry.inheritance_state);
            return params;
        }
    }

    return QJsonObject();
}

//--------------------------------------------------------------------------------------------------
// static
RouterProfileDraft::Summary RouterProfileDraft::summarize(const QList<Entry>& ordered_entries,
                                                          const DescribeContext& context)
{
    Summary summary;

    const auto tr = [](const char* source) {
        return QCoreApplication::translate("RouterProfileDraft", source);
    };

    const auto profile_name_of = [&context](const Entry& entry)
    {
        if (!entry.profile_name.isEmpty())
            return entry.profile_name;

        return context.profile_names.value(entry.profile_id, entry.profile_id);
    };

    // The names as the confirmation shows them: a disabled user carries his mark.
    const auto display_users = [&tr](const Entry& entry, const QStringList& names)
    {
        QStringList shown;
        for (const QString& name : names)
        {
            shown.append(entry.disabled_users.contains(name, Qt::CaseInsensitive)
                             ? tr("%1 (disabled)").arg(name)
                             : name);
        }
        return shown.join(", ");
    };

    const auto hosts_of = [&context](const Entry& entry)
    {
        if (!entry.profile_id.isEmpty())
            return context.profile_hosts.value(entry.profile_id);

        return context.scope_hosts.value(entry.scope + QLatin1Char(':') + entry.scope_id);
    };

    for (const Entry& entry : ordered_entries)
    {
        const QString name = profile_name_of(entry);
        const bool credentials =
            (entry.profile_kind.isEmpty()
                 ? context.profile_kinds.value(entry.profile_id)
                 : entry.profile_kind) == QLatin1String("credentials");

        // A flag of the inheritance is about no profile at all: it gets its own section. Every
        // other line goes to the section of the kind of profile it is about - the reader of
        // the confirmation thinks in credentials and in host settings, not in operations.
        if (entry.operation == Operation::SET_INHERITANCE)
        {
            const QString place =
                entry.target_label.isEmpty() ? entry.scope_id : entry.target_label;

            QString workspace = context.scope_labels.value(
                QStringLiteral("workspace:%1").arg(entry.workspace_id));
            if (workspace.isEmpty())
                workspace = QString::number(entry.workspace_id);

            const bool host_place = entry.scope == QLatin1String("host");
            // "auto" is what Enable stages for a host now - the personal choice taken back -
            // so anything but the refusal reads as the enable word.
            const bool enable = entry.inheritance_state != QLatin1String("disabled");

            summary.inheritance.append(
                host_place
                    ? (enable ? tr("Enable inheritance: host %1 (workspace %2)")
                              : tr("Disable inheritance: host %1 (workspace %2)"))
                          .arg(place, workspace)
                    : (enable ? tr("Enable inheritance: folder %1 (workspace %2)")
                              : tr("Disable inheritance: folder %1 (workspace %2)"))
                          .arg(place, workspace));
            continue;
        }

        QStringList& section = credentials ? summary.credentials : summary.settings;

        switch (entry.operation)
        {
            case Operation::SET_INHERITANCE:
            {
                break; // handled above, the compiler does not know that
            }
            case Operation::ADD:
            {
                if (credentials)
                {
                    section.append(
                        tr("New profile \"%1\" (credentials, users: %2)")
                            .arg(name, display_users(entry, entry.users)));
                }
                else
                {
                    section.append(
                        tr("New profile \"%1\" (host settings)").arg(name));
                    section.append(
                        tr("The payload of the new host profile \"%1\" will be applied to the "
                           "hosts it is assigned to.")
                            .arg(name));
                }
                break;
            }
            case Operation::MODIFY:
            {
                if (credentials)
                {
                    const QStringList added = onlyIn(entry.users, entry.previous_users);
                    const QStringList removed = onlyIn(entry.previous_users, entry.users);

                    QString line =
                        tr("Profile \"%1\" changes").arg(name);
                    if (!added.isEmpty())
                        line += tr(": +%1").arg(display_users(entry, added));
                    if (!removed.isEmpty())
                        line += tr(" -%1").arg(display_users(entry, removed));
                    if (added.isEmpty() && removed.isEmpty())
                        line += tr(": users unchanged");

                    section.append(line);
                }
                else
                {
                    const QStringList changed = changedConfigKeys(
                        entry.previous_payload, entry.params.value("payload").toObject());
                    section.append(
                        changed.isEmpty()
                            ? tr("Profile \"%1\" changes: no visible changes").arg(name)
                            : tr("Profile \"%1\" changes: %2").arg(name, changed.join(", ")));
                    section.append(
                        tr("The payload of profile \"%1\" will be applied to: %2")
                            .arg(name, hosts_of(entry).join(", ")));
                }
                break;
            }
            case Operation::REMOVE:
            {
                section.append(
                    tr("Delete profile \"%1\" - its assignments will be removed").arg(name));

                if (credentials && !entry.users.isEmpty())
                {
                    section.append(
                        tr("Users of profile \"%1\" (%2) will be removed from hosts: %3")
                            .arg(name, display_users(entry, entry.users),
                                 hosts_of(entry).join(", ")));
                }
                break;
            }
            case Operation::ASSIGN:
            {
                // For a space or a workspace the payload line below already names the place
                // and the hosts it reaches, so in the settings section the assignment line
                // would repeat it and is skipped. A host keeps both lines; credentials carry
                // no payload at all and keep their assignment line as it has always been.
                const bool skip_assignment_line =
                    !credentials && (entry.scope == QLatin1String("workspace") ||
                                     entry.scope == QLatin1String("space"));

                if (!skip_assignment_line)
                {
                    if (entry.scope == QLatin1String("space"))
                    {
                        section.append(
                            entry.is_default
                                ? tr("Folder \"%1\" -> profile \"%2\" (default)")
                                      .arg(entry.target_label, name)
                                : tr("Folder \"%1\" -> profile \"%2\"")
                                      .arg(entry.target_label, name));
                    }
                    else if (entry.scope == QLatin1String("workspace"))
                    {
                        section.append(
                            entry.is_default
                                ? tr("Workspace \"%1\" -> profile \"%2\" (default)")
                                      .arg(entry.target_label, name)
                                : tr("Workspace \"%1\" -> profile \"%2\"")
                                      .arg(entry.target_label, name));
                    }
                    else
                    {
                        section.append(
                            tr("Host \"%1\" -> profile \"%2\"").arg(entry.target_label, name));
                    }
                }

                if (!credentials)
                {
                    section.append(
                        tr("The payload of profile \"%1\" will be applied to %2: %3")
                            .arg(name, entry.target_label,
                                 context.scope_hosts
                                     .value(entry.scope + QLatin1Char(':') + entry.scope_id)
                                     .join(", ")));
                }
                break;
            }
            case Operation::UNASSIGN:
            {
                section.append(
                    entry.scope == QLatin1String("space")
                        ? tr("Remove assignment: folder \"%1\" -> profile \"%2\"")
                              .arg(entry.target_label, name)
                        : entry.scope == QLatin1String("workspace")
                              ? tr("Remove assignment: workspace \"%1\" -> profile \"%2\"")
                                    .arg(entry.target_label, name)
                              : tr("Remove assignment: host \"%1\" -> profile \"%2\"")
                                    .arg(entry.target_label, name));

                if (credentials && !entry.users.isEmpty())
                {
                    section.append(
                        tr("Users of profile \"%1\" (%2) will be removed from hosts: %3")
                            .arg(name, display_users(entry, entry.users),
                                 context.scope_hosts
                                     .value(entry.scope + QLatin1Char(':') + entry.scope_id)
                                     .join(", ")));
                }
                break;
            }
        }
    }

    return summary;
}
