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

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_DRAFT_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_DRAFT_H

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>

//--------------------------------------------------------------------------------------------------
// The draft of the Host Profiles section: every profile command the section used to send at
// once, staged in memory until the user presses Apply and confirms the list of changes. Nothing
// here sends anything - the class only merges what was staged, orders it for sending and
// describes it, which is what makes the merging and the confirmation text testable without a
// router, a host or a window.
//
// Merging, in the order the changes were staged:
//   - a repeated edit of one profile replaces the staged edit (one entry, the latest params);
//   - an assignment and its removal of the same place cancel each other out of the draft;
//   - deleting a profile drops its staged edit and assignments - only the delete remains;
//   - editing a profile whose deletion is staged brings it back as an edit;
//   - a second flag of the inheritance for one place replaces the staged one - one command
//     per place, the state asked for last.
// Sending order: creations and edits first, then the flags of the inheritance, then
// assignments and removals, deletions last - so an assignment never looks at a profile that
// is already gone, and the flag that says whether the defaults are taken at all is decided
// before the assignments that follow from it. Entries carry their sequence number; the
// sender removes each entry by it as the router answers, so a failure mid-run leaves exactly
// the unsent rest in the draft.
class RouterProfileDraft final
{
public:
    RouterProfileDraft() = default;

    enum class Operation
    {
        ADD,
        MODIFY,
        REMOVE,
        ASSIGN,
        UNASSIGN,
        // A flag of the inheritance of a host or of a folder: "enabled" or "disabled". It is
        // staged like every other change and goes out with Apply - the whole section works
        // through the draft, the flags included.
        SET_INHERITANCE
    };

    struct Entry
    {
        qint64 seq = 0;
        Operation operation = Operation::ASSIGN;

        // The profile the entry is about. Empty for ADD (the router assigns the id) and for an
        // assignment of a profile created in the same draft (resolved by name at send time).
        QString profile_id;
        QString profile_name;
        QString profile_kind; // "credentials" | "host_config"

        qint64 base_version = 0; // MODIFY: the version the edit was built on

        // ADD and MODIFY: the params as they go out (kind/name/payload, id/base_version/name/
        // payload). DELETE: {id}. ASSIGN and UNASSIGN build theirs from the fields below.
        QJsonObject params;

        // ASSIGN and UNASSIGN.
        QString scope;   // "space" | "workspace" | "host"
        QString scope_id;
        bool is_default = false;
        QString target_label; // the folder or host the place shows as in the section

        // SET_INHERITANCE only: the flag being staged. The place is |scope| + |scope_id| the
        // same way as above - "host" with the id of the host, "space" with the id of the
        // folder - |workspace_id| is the workspace the flag stands in (the workspace of the
        // node for a host, the workspace of the folder for a folder) and |inheritance_state|
        // is "enabled" or "disabled". |target_label| names the place for the confirmation.
        qint64 workspace_id = 0;
        QString inheritance_state;

        // The credentials users this entry is about, for the confirmation text: for ADD and
        // MODIFY the users of the new payload, for DELETE and UNASSIGN the ones the profile
        // holds on the router now. Of those, the disabled ones are named aside - the
        // confirmation says so, because a profile carrying a disabled user is a choice the
        // reader should see.
        QStringList users;
        QStringList disabled_users;

        // MODIFY only: what the edit started from, for the "what changes" line.
        QStringList previous_users;
        QJsonObject previous_payload;
    };

    // What the confirmation text is assembled from, all of it read off the state the router
    // reported when the section was loaded: names and users of the profiles, the labels of the
    // places, and the hosts line of every place and profile.
    struct DescribeContext
    {
        QHash<QString, QString> profile_names;    // profile id -> name
        QHash<QString, QString> profile_kinds;    // profile id -> kind
        QHash<QString, QStringList> profile_users; // profile id -> user names on the router
        QHash<QString, QStringList> profile_hosts; // profile id -> labels of the hosts it reaches

        // Keyed by "space:<group id>" and "host:<host id>".
        QHash<QString, QString> scope_labels;
        QHash<QString, QStringList> scope_hosts;
    };

    // The confirmation text of the draft, grouped the way the Apply dialog shows it: by the
    // kind of the profile the line is about, because that is what the reader thinks in -
    // credentials first, host settings after them - plus the lines of the inheritance flags,
    // which are about no profile at all and get their own section. Pure: reads the entries
    // and the context.
    struct Summary
    {
        QStringList credentials;
        QStringList settings;
        QStringList inheritance;
    };

    void stage(Entry entry);

    bool isEmpty() const { return entries_.isEmpty(); }
    int size() const { return entries_.size(); }

    // Every staged entry in the order it was staged.
    const QList<Entry>& entries() const { return entries_; }

    // The entries in the order they are sent: creations and edits, then the flags of the
    // inheritance, then assignments and removals, deletions last; inside one group, the order
    // they were staged in.
    QList<Entry> orderedEntries() const;

    // Drops the staged flag of the place |entry| names, if the draft holds one - staging the
    // state the router already holds takes the earlier staging back instead of adding a
    // command that changes nothing.
    void removeStagedFlag(const Entry& entry);

    // Drops the entry the router has just answered to - the sent part of a run leaves the
    // draft, the failed rest stays.
    void removeBySeq(qint64 seq);

    void clear();

    // The staged edit of |profile_id|, or nullptr. The edit dialog is seeded from it, so a
    // second edit before Apply starts from the first one's text, not the router's.
    const Entry* findModify(const QString& profile_id) const;
    bool hasDelete(const QString& profile_id) const;

    // The params of one entry as they go out. |resolved_profile_id| replaces the entry's own
    // id when given - for an assignment of a profile created earlier in the same run, whose id
    // only the answer of its creation knows.
    static QJsonObject paramsOf(const Entry& entry, const QString& resolved_profile_id = QString());

    // The confirmation text of the draft, grouped by the kind of the profile every line is
    // about (see Summary). Pure: reads the entries and the context.
    static Summary summarize(const QList<Entry>& ordered_entries, const DescribeContext& context);

private:
    QList<Entry> entries_;
    qint64 next_seq_ = 1;

    Q_DISABLE_COPY_MOVE(RouterProfileDraft)
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_DRAFT_H
