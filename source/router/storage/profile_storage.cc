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

#include "router/storage/profile_storage.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QUuid>

#include "base/files/base_paths.h"
#include "base/logging.h"
#include "base/sql/sql_query.h"
#include "base/sql/sql_transaction.h"
#include "proto/router_constants.h"

namespace {

//--------------------------------------------------------------------------------------------------
// The flag column of a file that was created before it existed: CREATE TABLE IF NOT EXISTS does
// not add columns to a table that is already there, so an existing file gets it with ALTER
// TABLE. The rows that already say "applied" were written before the flag existed and their
// hosts do carry the profile - marking them here is the point of the migration. An "unapply"
// row says the same by its own meaning (it exists because something was applied), and leaving
// it at zero would keep the very bug the flag is there to fix: the delete of the profile would
// drop the queued removal with it. Every other row starts as one whose host does not.
bool ensureHostHasProfileColumn(SqlDatabase& db)
{
    bool present = false;

    {
        SqlQuery query(db, "PRAGMA table_info(\"profile_apply_state\")");
        while (true)
        {
            const SqlQuery::StepResult step = query.next();
            if (step == SqlQuery::StepResult::FAILED)
            {
                LOG(ERROR) << "Unable to read the columns of the profile apply state table:"
                           << db.lastError();
                return false;
            }
            if (step == SqlQuery::StepResult::DONE)
                break;

            if (query.columnText(1) == QLatin1String("host_has_profile"))
            {
                present = true;
                break;
            }
        }
    }

    if (present)
        return true;

    if (!db.exec("ALTER TABLE \"profile_apply_state\" ADD COLUMN \"host_has_profile\" "
                 "INTEGER NOT NULL DEFAULT 0"))
    {
        LOG(ERROR) << "Unable to add the host_has_profile column:" << db.lastError();
        return false;
    }

    if (!db.exec("UPDATE \"profile_apply_state\" SET \"host_has_profile\"=1 "
                 "WHERE \"state\" IN ('applied', 'unapply')"))
    {
        LOG(ERROR) << "Unable to mark the rows that already carry the profile:" << db.lastError();
        return false;
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
// The snapshot column of a file that was created before it existed, the same way as
// |host_has_profile| above: CREATE TABLE IF NOT EXISTS does not add columns to a table that is
// already there, so an existing file gets it with ALTER TABLE. The rows that already say
// "applied" were written before the snapshot existed and their payload is unknown - they keep
// the empty default, and the reader that needs the snapshot falls back to the current profile
// for them, the way it read them before. Nothing is backfilled here.
bool ensureAppliedPayloadColumn(SqlDatabase& db)
{
    bool present = false;

    {
        SqlQuery query(db, "PRAGMA table_info(\"profile_apply_state\")");
        while (true)
        {
            const SqlQuery::StepResult step = query.next();
            if (step == SqlQuery::StepResult::FAILED)
            {
                LOG(ERROR)
                    << "Unable to read the columns of the profile apply state table:"
                    << db.lastError();
                return false;
            }
            if (step == SqlQuery::StepResult::DONE)
                break;

            if (query.columnText(1) == QLatin1String("applied_payload"))
            {
                present = true;
                break;
            }
        }
    }

    if (present)
        return true;

    if (!db.exec("ALTER TABLE \"profile_apply_state\" ADD COLUMN \"applied_payload\" "
                 "TEXT NOT NULL DEFAULT ''"))
    {
        LOG(ERROR) << "Unable to add the applied_payload column:" << db.lastError();
        return false;
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
// The exclusion a host used to carry on a profile: the row said the host takes the profile from
// nobody, and the queue owed its users removal. The feature is gone - what replaces it is the
// inheritance flags of the router database (host_workspaces.inherit_state), which work per
// workspace and not per profile. Every assignment row that says excluded goes, which turns the
// exclusion into what it reads as now: the host inherits again.
//
// The unapply rows the exclusions queued go with them, and only those: an unapply row exists for
// a (host, profile) pair, and while the exclusion of that pair stood there could be no other
// reason for it - the primary key keeps one row per profile and host, so an excluded host carried
// no explicit assignment of the same profile, and an unassignment of the pair would have taken
// the exclusion with it (one row replaces the other). Deleting the row keeps the users on the
// host instead of removing them, and the next reconcile queues the profile again - the host gets
// it applied once more, which is exactly what turning the exclusion into an inheritance means.
// An unapply row of any other pair is left alone: it was queued for a real unassignment.
//
// Both steps are idempotent without a version marker: after the first run no row says excluded,
// so the staging table stays empty and neither delete takes anything.
bool migrateExclusions(SqlDatabase& db)
{
    SqlTransaction transaction(db);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db.lastError();
        return false;
    }

    if (!db.exec("CREATE TEMP TABLE \"excluded_pairs\" ("
                 "\"host_id\" TEXT NOT NULL,"
                 "\"profile_id\" TEXT NOT NULL)"))
    {
        LOG(ERROR) << "Unable to stage the excluded assignments:" << db.lastError();
        return false;
    }

    if (!db.exec("INSERT INTO \"excluded_pairs\" (\"host_id\", \"profile_id\") "
                 "SELECT \"scope_id\", \"profile_id\" FROM \"profile_assignments\" "
                 "WHERE \"scope\"='host' AND \"excluded\"=1"))
    {
        LOG(ERROR) << "Unable to stage the excluded assignments:" << db.lastError();
        return false;
    }

    if (!db.exec("DELETE FROM \"profile_assignments\" WHERE \"excluded\"=1"))
    {
        LOG(ERROR) << "Unable to drop the excluded assignments:" << db.lastError();
        return false;
    }

    if (!db.exec("DELETE FROM \"profile_apply_state\" WHERE \"state\"='unapply' AND EXISTS "
                 "(SELECT 1 FROM \"excluded_pairs\" p WHERE p.\"host_id\" = "
                 "\"profile_apply_state\".\"host_id\" AND p.\"profile_id\" = "
                 "\"profile_apply_state\".\"profile_id\")"))
    {
        LOG(ERROR) << "Unable to drop the unapplications the exclusions queued:" << db.lastError();
        return false;
    }

    if (!db.exec("DROP TABLE \"excluded_pairs\""))
    {
        LOG(ERROR) << "Unable to drop the staging table:" << db.lastError();
        return false;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db.lastError();
        return false;
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
bool ensureSchema(SqlDatabase& db)
{
    if (!db.exec("CREATE TABLE IF NOT EXISTS \"profiles\" ("
                 "\"id\" TEXT PRIMARY KEY,"
                 "\"kind\" TEXT NOT NULL,"
                 "\"name\" TEXT NOT NULL,"
                 "\"payload\" TEXT NOT NULL,"
                 "\"version\" INTEGER NOT NULL,"
                 "\"updated_by\" TEXT NOT NULL,"
                 "\"updated_at\" INTEGER NOT NULL)"))
    {
        LOG(ERROR) << "Unable to create the profiles table:" << db.lastError();
        return false;
    }

    // One row per profile and place it is attached to: a host can carry an assignment of its own
    // next to the default assignment of the space it sits in, and both are different rows.
    // The |excluded| column is dead: a host no longer refuses a profile by a row of its own, it
    // refuses the defaults of a whole workspace through the inheritance flags of the router
    // database. The column stays NOT NULL in the schema, is written as 0 and read by nobody;
    // rows that still say 1 are removed by migrateExclusions below.
    if (!db.exec("CREATE TABLE IF NOT EXISTS \"profile_assignments\" ("
                 "\"profile_id\" TEXT NOT NULL,"
                 "\"scope\" TEXT NOT NULL,"
                 "\"scope_id\" TEXT NOT NULL,"
                 "\"is_default\" INTEGER NOT NULL,"
                 "\"excluded\" INTEGER NOT NULL,"
                 "PRIMARY KEY (\"profile_id\", \"scope\", \"scope_id\"))"))
    {
        LOG(ERROR) << "Unable to create the profile assignments table:" << db.lastError();
        return false;
    }

    // Resolving a host reads the assignments of one space or of one host at a time, and the
    // primary key only covers the leading column of that.
    if (!db.exec("CREATE INDEX IF NOT EXISTS \"profile_assignments_scope\" "
                 "ON \"profile_assignments\"(\"scope\", \"scope_id\")"))
    {
        LOG(ERROR) << "Unable to index the profile assignments:" << db.lastError();
        return false;
    }

    // What every host owes every profile: the queue of the commands still to send and the journal
    // of the answers, in one row per pair. The primary key reads by host, which is the way the
    // queue is drained. host_has_profile says whether the host really carries the profile,
    // independently of the state - the delete of a profile needs it to tell a row that owes a
    // removal from one that owes nothing.
    if (!db.exec("CREATE TABLE IF NOT EXISTS \"profile_apply_state\" ("
                 "\"host_id\" TEXT NOT NULL,"
                 "\"profile_id\" TEXT NOT NULL,"
                 "\"version\" INTEGER NOT NULL,"
                 "\"state\" TEXT NOT NULL,"
                 "\"last_attempt\" INTEGER NOT NULL,"
                 "\"detail\" TEXT NOT NULL,"
                 "\"host_has_profile\" INTEGER NOT NULL DEFAULT 0,"
                 "\"applied_payload\" TEXT NOT NULL DEFAULT '',"
                 "PRIMARY KEY (\"host_id\", \"profile_id\"))"))
    {
        LOG(ERROR) << "Unable to create the profile apply state table:" << db.lastError();
        return false;
    }

    if (!ensureHostHasProfileColumn(db))
        return false;

    if (!ensureAppliedPayloadColumn(db))
        return false;

    if (!migrateExclusions(db))
        return false;

    return true;
}

//--------------------------------------------------------------------------------------------------
bool isKnownScope(const std::string& scope)
{
    return scope == ProfileStorage::kScopeSpace || scope == ProfileStorage::kScopeWorkspace ||
           scope == ProfileStorage::kScopeHost;
}

// Fills |out| from the rows the query is standing on. Returns false when the query failed, which
// leaves |out| empty - the caller turns it into the error it owes its own caller.
bool readAssignmentRows(SqlQuery& query, QList<ProfileStorage::Assignment>* out)
{
    while (true)
    {
        const SqlQuery::StepResult step = query.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            out->clear();
            return false;
        }
        if (step == SqlQuery::StepResult::DONE)
            break;

        ProfileStorage::Assignment assignment;
        assignment.profile_id = query.columnText(0).toStdString();
        assignment.scope = query.columnText(1).toStdString();
        assignment.scope_id = query.columnText(2).toStdString();
        assignment.is_default = query.columnInt64(3) != 0;
        out->emplaceBack(std::move(assignment));
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
// Fills |profile| from the row the query is standing on.
void readProfile(SqlQuery& query, ProfileStorage::Profile* profile)
{
    profile->id = query.columnText(0).toStdString();
    profile->kind = query.columnText(1).toStdString();
    profile->name = query.columnText(2).toStdString();
    profile->payload = query.columnText(3).toStdString();
    profile->version = query.columnInt64(4);
    profile->updated_by = query.columnText(5).toStdString();
    profile->updated_at = query.columnInt64(6);
}

} // namespace

//--------------------------------------------------------------------------------------------------
// static
bool ProfileStorage::isKnownKind(const std::string& kind)
{
    return kind == kKindCredentials || kind == kKindHostConfig;
}

//--------------------------------------------------------------------------------------------------
// static
QString ProfileStorage::filePath()
{
    // The router names its own files through the environment (ASPIA_ROUTER_CONFIG_FILE,
    // ASPIA_ROUTER_DB_FILE), and the profiles go with them: a test or a second router on the
    // same machine must not write into the data directory of the one that is installed.
    const QString file_path = qEnvironmentVariable("ASPIA_ROUTER_PROFILES_FILE");
    if (!file_path.isEmpty())
        return file_path;

    return BasePaths::appDataDir() + "/profiles.db3";
}

//--------------------------------------------------------------------------------------------------
bool ProfileStorage::open(const QString& file_path)
{
    const QString path = file_path.isEmpty() ? filePath() : file_path;

    if (path.isEmpty())
    {
        LOG(ERROR) << "Invalid file path";
        return false;
    }

    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    {
        LOG(ERROR) << "Unable to create directory for the profile storage";
        return false;
    }

    LOG(INFO) << (!QFileInfo::exists(path) ? "Creating" : "Opening") << "profile storage:" << path;

    if (!db_.open(path))
        return false;

    if (!db_.exec("PRAGMA journal_mode = WAL"))
        LOG(WARNING) << "Unable to enable WAL journal mode:" << db_.lastError();

    if (!ensureSchema(db_))
    {
        db_.close();
        return false;
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
void ProfileStorage::close()
{
    db_.close();
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::add(Profile* profile)
{
    CHECK(profile);

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (!isKnownKind(profile->kind) || profile->name.empty())
    {
        LOG(ERROR) << "Refusing to store a profile of kind" << profile->kind << "named"
                   << profile->name;
        return proto::router::kErrorInvalidData;
    }

    if (profile->id.empty())
        profile->id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();

    profile->version = 1;
    profile->updated_at = QDateTime::currentSecsSinceEpoch();

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    // The id is the primary key. A caller that hands in an id of its own gets a defined answer
    // instead of a constraint violation that would read like an internal error.
    {
        SqlQuery existing(db_, "SELECT 1 FROM profiles WHERE id=?");
        existing.addText(profile->id);

        const SqlQuery::StepResult step = existing.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
        if (step == SqlQuery::StepResult::ROW)
            return proto::router::kErrorAlreadyExists;
    }

    // The name is unique whatever the kind, the way user names are unique across the address
    // book: checked here inside the transaction instead of relying on a constraint the table
    // does not carry, so a lost create race answers with a defined refusal and not with the
    // internal error of a failed insert. A new profile has no name of its own to collide
    // with - the id check above has already taken the one row that could. Duplicates the file
    // already holds are left alone: the rule is for what comes next, not for the past.
    {
        SqlQuery name_check(db_, "SELECT 1 FROM profiles WHERE casefold(name)=casefold(?)");
        name_check.addText(profile->name);

        const SqlQuery::StepResult name_step = name_check.next();
        if (name_step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
        if (name_step == SqlQuery::StepResult::ROW)
        {
            LOG(ERROR) << "Profile name already exists:" << profile->name;
            return proto::router::kErrorAlreadyExists;
        }
    }

    SqlQuery query(db_, "INSERT INTO profiles (id, kind, name, payload, version, updated_by, "
                        "updated_at) VALUES (?, ?, ?, ?, ?, ?, ?)");
    query.addText(profile->id);
    query.addText(profile->kind);
    query.addText(profile->name);
    query.addText(profile->payload);
    query.addInt64(profile->version);
    query.addText(profile->updated_by);
    query.addInt64(profile->updated_at);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to insert the profile:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::modify(const std::string& id, qint64 base_version,
                                        const std::optional<std::string>& name,
                                        const std::optional<std::string>& payload,
                                        const std::string& updated_by, qint64* version)
{
    CHECK(version);

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (id.empty() || base_version < 1)
        return proto::router::kErrorInvalidData;

    if (!name.has_value() && !payload.has_value())
    {
        LOG(ERROR) << "Profile" << id << "modified without a name and without a payload";
        return proto::router::kErrorInvalidData;
    }

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    SqlQuery current(db_, "SELECT version FROM profiles WHERE id=?");
    current.addText(id);

    const SqlQuery::StepResult step = current.next();
    if (step == SqlQuery::StepResult::FAILED)
    {
        LOG(ERROR) << "Unable to execute query:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }
    if (step != SqlQuery::StepResult::ROW)
    {
        LOG(ERROR) << "Profile not found:" << id;
        return proto::router::kErrorNotFound;
    }

    const qint64 stored_version = current.columnInt64(0);

    if (stored_version != base_version)
    {
        // The edit was built on an older state of the profile. Writing it would silently undo
        // whatever the concurrent edit did, so the caller has to fetch the profile again and
        // decide afresh - the same answer HostStore::modify gives for a stale revision.
        LOG(WARNING) << "Profile" << id << "was changed concurrently (stored version"
                     << stored_version << ", request based on" << base_version << ")";
        return proto::router::kErrorConflict;
    }

    // A rename into a name another profile holds is refused the way add refuses it - own name
    // is not a conflict, the check excludes the row being modified. Same reasoning as in
    // user_store: a rename that lost a race has to answer kErrorAlreadyExists, not the
    // internal error of a constraint failure. Kept inside the transaction of the write for
    // the same reason.
    if (name.has_value())
    {
        SqlQuery name_check(db_, "SELECT 1 FROM profiles WHERE casefold(name)=casefold(?) "
                                 "AND id!=?");
        name_check.addText(*name);
        name_check.addText(id);

        const SqlQuery::StepResult name_step = name_check.next();
        if (name_step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
        if (name_step == SqlQuery::StepResult::ROW)
        {
            LOG(ERROR) << "Profile name already exists:" << *name;
            return proto::router::kErrorAlreadyExists;
        }
    }

    // A field the request does not carry keeps the value it has: COALESCE(NULL, column) is the
    // column, so only what the caller actually sent is rewritten.
    SqlQuery query(db_, "UPDATE profiles SET name=COALESCE(?, name), payload=COALESCE(?, payload), "
                        "version=version+1, updated_by=?, updated_at=? WHERE id=? AND version=?");
    if (name.has_value())
        query.addText(*name);
    else
        query.addNull();
    if (payload.has_value())
        query.addText(*payload);
    else
        query.addNull();
    query.addText(updated_by);
    query.addInt64(QDateTime::currentSecsSinceEpoch());
    query.addText(id);
    query.addInt64(base_version);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to update the profile:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    *version = base_version + 1;
    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::remove(const std::string& id)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (id.empty())
        return proto::router::kErrorInvalidData;

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    std::string existing_kind;
    std::string existing_payload;

    {
        SqlQuery existing(db_, "SELECT kind, payload FROM profiles WHERE id=?");
        existing.addText(id);

        const SqlQuery::StepResult step = existing.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
        if (step != SqlQuery::StepResult::ROW)
        {
            LOG(ERROR) << "Profile not found:" << id;
            return proto::router::kErrorNotFound;
        }

        existing_kind = existing.columnText(0).toStdString();
        existing_payload = existing.columnText(1).toStdString();
    }

    // The assignments go with the profile. They are dropped here rather than by a foreign key
    // with ON DELETE CASCADE: foreign keys are off in SQLite unless every connection turns them
    // on, and a half-applied cascade would leave assignments pointing at nothing.
    //
    // The queue rows of a credentials profile do not go: they become unapply rows, with the
    // user names of the profile recorded in their detail, so the hosts it reached are cleaned
    // of its users when they come back - the profile itself is gone by then, and the names are
    // the only record of whose users to take off. A host_config profile leaves settings on the
    // host: the rows of the hosts it never reached go with it, the rows of the hosts that carry
    // it become unapplications (keeping the applied snapshot the reset is built from).
    {
        SqlQuery assignments_query(db_, "DELETE FROM profile_assignments WHERE profile_id=?");
        assignments_query.addText(id);

        if (!assignments_query.exec())
        {
            LOG(ERROR) << "Unable to drop the assignments of the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
    }

    if (existing_kind == kKindCredentials)
    {
        QJsonArray names;
        const QJsonDocument payload_doc =
            QJsonDocument::fromJson(QByteArray::fromStdString(existing_payload));
        if (payload_doc.isArray())
        {
            for (const QJsonValue& user : payload_doc.array())
                names.append(user.toObject().value("name").toString());
        }

        // What the row owes is read off the flag, not off the state alone: the state says what
        // is queued, the flag says what the host actually carries.
        //  - A row the flag says never reached the host goes: there is nothing to take off, and
        //    its names could match the manual users of that host. (Dropping by state alone is
        //    what used to drop a queued removal too, and the users then stayed on the host.)
        //  - An applied row becomes an unapplication carrying the names to take off, as it
        //    always did - the flag goes with it, the host does carry the profile.
        //  - A pending row whose host carries the profile - applied earlier and only re-queued
        //    since - becomes one as well: dropping it would leave the profile's users on the
        //    host with nothing queued to take them off.
        //  - An unapplication already queued keeps the names it was queued with: they were
        //    recorded when the removal became owed, and the payload of the profile being
        //    deleted now may have moved past them since.
        //  - An error row's content is unknown - it stays as it is.
        // The three sets are disjoint - the delete takes only flagless rows, the conversions
        // only rows the flag says the host carries - so the order does not decide anything;
        // the delete goes first the way it did.
        const std::string names_json =
            QString::fromUtf8(QJsonDocument(names).toJson(QJsonDocument::Compact)).toStdString();

        SqlQuery drop_query(db_, "DELETE FROM profile_apply_state "
                                 "WHERE profile_id=? AND state IN (?, ?) AND host_has_profile=0");
        drop_query.addText(id);
        drop_query.addText(std::string_view(kStatePending));
        drop_query.addText(std::string_view(kStateUnapply));

        if (!drop_query.exec())
        {
            LOG(ERROR) << "Unable to drop the rows that owe nothing:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }

        SqlQuery applied_query(db_, "UPDATE profile_apply_state SET state=?, detail=?, "
                                    "host_has_profile=1 WHERE profile_id=? AND state=?");
        applied_query.addText(std::string_view(kStateUnapply));
        applied_query.addText(names_json);
        applied_query.addText(id);
        applied_query.addText(std::string_view(kStateApplied));

        if (!applied_query.exec())
        {
            LOG(ERROR) << "Unable to queue the unapplication of the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }

        SqlQuery owed_query(db_, "UPDATE profile_apply_state SET state=?, detail=? "
                                 "WHERE profile_id=? AND state=? AND host_has_profile=1");
        owed_query.addText(std::string_view(kStateUnapply));
        owed_query.addText(names_json);
        owed_query.addText(id);
        owed_query.addText(std::string_view(kStatePending));

        if (!owed_query.exec())
        {
            LOG(ERROR) << "Unable to queue the unapplication of the re-queued profile:"
                       << db_.lastError();
            return proto::router::kErrorInternalError;
        }
    }
    else
    {
        // The rows of hosts that never received the profile have nothing to reset and go. The
        // rows whose flag says the host carries it become unapplications: the run resets the
        // settings of the applied snapshot to their defaults. The snapshot and the version stay
        // as they are; a row already waiting as an unapplication stays as it is.
        SqlQuery drop_query(db_, "DELETE FROM profile_apply_state "
                                 "WHERE profile_id=? AND host_has_profile=0");
        drop_query.addText(id);

        if (!drop_query.exec())
        {
            LOG(ERROR) << "Unable to drop the queue rows of the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }

        SqlQuery reset_query(db_, "UPDATE profile_apply_state SET state=?, detail='[]' "
                                  "WHERE profile_id=? AND host_has_profile=1 AND state<>?");
        reset_query.addText(std::string_view(kStateUnapply));
        reset_query.addText(id);
        reset_query.addText(std::string_view(kStateUnapply));

        if (!reset_query.exec())
        {
            LOG(ERROR) << "Unable to queue the unapplication of the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
    }

    {
        SqlQuery query(db_, "DELETE FROM profiles WHERE id=?");
        query.addText(id);

        if (!query.exec())
        {
            LOG(ERROR) << "Unable to delete the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::find(const std::string& id, Profile* profile) const
{
    CHECK(profile);

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (id.empty())
        return proto::router::kErrorInvalidData;

    SqlQuery query(db_, "SELECT id, kind, name, payload, version, updated_by, updated_at "
                        "FROM profiles WHERE id=?");
    query.addText(id);

    const SqlQuery::StepResult step = query.next();
    if (step == SqlQuery::StepResult::FAILED)
    {
        LOG(ERROR) << "Unable to execute query:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }
    if (step != SqlQuery::StepResult::ROW)
        return proto::router::kErrorNotFound;

    readProfile(query, profile);
    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::list(QList<Profile>* profiles) const
{
    CHECK(profiles);

    profiles->clear();

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    SqlQuery query(db_, "SELECT id, kind, name, payload, version, updated_by, updated_at "
                        "FROM profiles ORDER BY name, id");

    while (true)
    {
        const SqlQuery::StepResult step = query.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            profiles->clear();
            return proto::router::kErrorInternalError;
        }
        if (step == SqlQuery::StepResult::DONE)
            break;

        profiles->emplaceBack();
        readProfile(query, &profiles->last());
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::assignments(QList<Assignment>* out) const
{
    CHECK(out);

    out->clear();

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    SqlQuery query(db_, "SELECT profile_id, scope, scope_id, is_default "
                        "FROM profile_assignments ORDER BY profile_id, scope, scope_id");

    if (!readAssignmentRows(query, out))
    {
        LOG(ERROR) << "Unable to execute query:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::assignmentsOfProfile(const std::string& profile_id,
                                                      QList<Assignment>* out) const
{
    CHECK(out);

    out->clear();

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (profile_id.empty())
        return proto::router::kErrorInvalidData;

    SqlQuery query(db_, "SELECT profile_id, scope, scope_id, is_default "
                        "FROM profile_assignments WHERE profile_id=? ORDER BY scope, scope_id");
    query.addText(profile_id);

    if (!readAssignmentRows(query, out))
    {
        LOG(ERROR) << "Unable to execute query:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::assign(const Assignment& assignment)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (assignment.profile_id.empty() || assignment.scope_id.empty() ||
        !isKnownScope(assignment.scope))
    {
        LOG(ERROR) << "Invalid assignment of profile" << assignment.profile_id << "to scope"
                   << assignment.scope << assignment.scope_id;
        return proto::router::kErrorInvalidData;
    }

    // The one flag belongs to its scopes: a space and a workspace have defaults, a host has
    // neither (a host takes a profile explicitly or inherits it, an exclusion of one profile does
    // not exist any more) - and a workspace assignment is a default by definition, so without the
    // flag it would quietly mean nothing.
    if ((assignment.is_default && assignment.scope != kScopeSpace &&
         assignment.scope != kScopeWorkspace) ||
        (assignment.scope == kScopeWorkspace && !assignment.is_default))
    {
        LOG(ERROR) << "Assignment of profile" << assignment.profile_id << "to scope"
                   << assignment.scope << "carries a flag of the other scope";
        return proto::router::kErrorInvalidData;
    }

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    {
        SqlQuery existing(db_, "SELECT 1 FROM profiles WHERE id=?");
        existing.addText(assignment.profile_id);

        const SqlQuery::StepResult step = existing.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
        if (step != SqlQuery::StepResult::ROW)
        {
            LOG(ERROR) << "Profile not found:" << assignment.profile_id;
            return proto::router::kErrorNotFound;
        }
    }

    SqlQuery query(db_, "INSERT OR REPLACE INTO profile_assignments "
                        "(profile_id, scope, scope_id, is_default, excluded) VALUES (?, ?, ?, ?, 0)");
    query.addText(assignment.profile_id);
    query.addText(assignment.scope);
    query.addText(assignment.scope_id);
    query.addInt64(assignment.is_default ? 1 : 0);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to record the assignment:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::unassign(const std::string& profile_id, const std::string& scope,
                                          const std::string& scope_id)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (profile_id.empty() || scope_id.empty() || !isKnownScope(scope))
        return proto::router::kErrorInvalidData;

    SqlQuery query(db_, "DELETE FROM profile_assignments WHERE profile_id=? AND scope=? AND scope_id=?");
    query.addText(profile_id);
    query.addText(scope);
    query.addText(scope_id);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to drop the assignment:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::enqueue(const std::string& host_id, const std::string& profile_id,
                                         qint64 version)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty() || profile_id.empty() || version < 1)
        return proto::router::kErrorInvalidData;

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    bool exists = false;

    {
        SqlQuery current(db_, "SELECT state, version FROM profile_apply_state "
                              "WHERE host_id=? AND profile_id=?");
        current.addText(host_id);
        current.addText(profile_id);

        const SqlQuery::StepResult step = current.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }

        // The host has this very version already: the profile has not changed since, so nothing
        // is sent and the row keeps saying what it says.
        if (step == SqlQuery::StepResult::ROW)
        {
            if (current.columnText(0) == QLatin1String(kStateApplied) &&
                current.columnInt64(1) == version)
            {
                return proto::router::kErrorOk;
            }

            exists = true;
        }
    }

    // Everything else - a newer version, an error of the same one, a run that never came back -
    // is queued again. The answer of the last try goes with it: what the row says now is what is
    // to be sent. The time of the last attempt is kept, it still says when the host last answered.
    if (exists)
    {
        SqlQuery query(db_, "UPDATE profile_apply_state SET version=?, state=?, detail='' "
                            "WHERE host_id=? AND profile_id=?");
        query.addInt64(version);
        query.addText(std::string_view(kStatePending));
        query.addText(host_id);
        query.addText(profile_id);

        if (!query.exec())
        {
            LOG(ERROR) << "Unable to queue the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
    }
    else
    {
        SqlQuery query(db_, "INSERT INTO profile_apply_state "
                            "(host_id, profile_id, version, state, last_attempt, detail, "
                            "host_has_profile) VALUES (?, ?, ?, ?, 0, '', 0)");
        query.addText(host_id);
        query.addText(profile_id);
        query.addInt64(version);
        query.addText(std::string_view(kStatePending));

        if (!query.exec())
        {
            LOG(ERROR) << "Unable to queue the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::enqueueUnapply(const std::string& host_id,
                                                const std::string& profile_id, qint64 version,
                                                const QStringList& user_names)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty() || profile_id.empty() || version < 1)
        return proto::router::kErrorInvalidData;

    // The names go into the detail as a JSON array: by the time the host comes back for its
    // unapplication, the profile may have been edited again or deleted outright.
    QJsonArray names;
    for (const QString& name : user_names)
        names.append(name);
    const std::string detail =
        QString::fromUtf8(QJsonDocument(names).toJson(QJsonDocument::Compact)).toStdString();

    // The flag is written only for a row created here: a removal is queued because the host
    // carries the profile. A row that is already there keeps what it says about the host -
    // re-purposing it into an unapplication says nothing about what is on the host, and the
    // flag is the record of that (an error row, for one, may hold anything).
    SqlQuery query(db_,
                   "INSERT INTO profile_apply_state "
                   "(host_id, profile_id, version, state, last_attempt, detail, "
                   "host_has_profile) VALUES (?, ?, ?, ?, 0, ?, 1) "
                   "ON CONFLICT(host_id, profile_id) DO UPDATE SET "
                   "version=excluded.version, state=excluded.state, detail=excluded.detail");
    query.addText(host_id);
    query.addText(profile_id);
    query.addInt64(version);
    query.addText(std::string_view(kStateUnapply));
    query.addText(detail);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to queue the unapplication:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::dequeue(const std::string& host_id, const std::string& profile_id)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty() || profile_id.empty())
        return proto::router::kErrorInvalidData;

    SqlQuery query(db_, "DELETE FROM profile_apply_state WHERE host_id=? AND profile_id=?");
    query.addText(host_id);
    query.addText(profile_id);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to drop the queue row:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::dequeueHost(const std::string& host_id, bool clear_applied,
                                             qint64* removed)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty())
        return proto::router::kErrorInvalidData;

    if (removed)
        *removed = 0;

    // The applied row is the knowledge that the host carries the profile: it goes only when every
    // row of the host goes - the host is gone from the router. A host that is still there keeps
    // it, so the clear takes the queue and the journal of what is not applied yet - and even then
    // only the work the host never received: a row whose flag says the host carries the profile
    // (the pending or error row of a newer version queued while the host still has the old one,
    // an unapplication waiting for its turn) stays, or the clear would take away the very
    // knowledge the removal owed by a profile delete is sent on.
    const char* sql = clear_applied ? "DELETE FROM profile_apply_state WHERE host_id=?"
                                    : "DELETE FROM profile_apply_state "
                                      "WHERE host_id=? AND state<>? AND host_has_profile=0";
    SqlQuery query(db_, sql);
    query.addText(host_id);

    if (!clear_applied)
        query.addText(std::string_view(kStateApplied));

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to drop the rows of the host:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (removed)
        *removed = db_.changes();

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::dequeueHosts(const QList<std::string>& host_ids, qint64* removed)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (removed)
        *removed = 0;

    // One transaction for the whole list: the prune of the rows of the hosts the router has
    // deleted drops everything or nothing, so a run that fails half way through leaves the rows
    // of the hosts it already reached exactly as they were - the next run takes them again.
    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    qint64 total = 0;

    for (const std::string& host_id : host_ids)
    {
        // An empty id matches no row and is refused: a list that carries one is a caller that
        // lost track, and the whole prune rolls back with it rather than drop half of it.
        if (host_id.empty())
        {
            LOG(ERROR) << "The list of hosts to prune carries an empty id";
            return proto::router::kErrorInvalidData;
        }

        {
            SqlQuery query(db_, "DELETE FROM profile_apply_state WHERE host_id=?");
            query.addText(host_id);

            if (!query.exec())
            {
                LOG(ERROR) << "Unable to drop the rows of the host:" << db_.lastError();
                return proto::router::kErrorInternalError;
            }

            total += db_.changes();
        }
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (removed)
        *removed = total;

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::dropOtherApplied(const std::string& host_id,
                                                  const std::string& profile_id,
                                                  const std::string& kind, qint64* removed)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (removed)
        *removed = 0;

    if (!isKnownKind(kind))
        return proto::router::kErrorInvalidData;

    // The rows of the other profiles of the kind: the state table carries no kind of its own, so
    // the profiles table answers which of them are of it. A row whose profile is gone matches no
    // profile and stays - the delete of a profile drops its rows itself, so no host_config row
    // of a deleted profile is left to clean up.
    SqlQuery query(db_, "DELETE FROM profile_apply_state "
                        "WHERE host_id=? AND profile_id<>? AND state=? "
                        "AND profile_id IN (SELECT id FROM profiles WHERE kind=?)");
    query.addText(host_id);
    query.addText(profile_id);
    query.addText(std::string_view(kStateApplied));
    query.addText(kind);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to drop the other applied rows of the host:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (removed)
        *removed = db_.changes();

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::requeue(const std::string& host_id,
                                         const QList<std::string>& profile_ids, qint64* requeued)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty())
        return proto::router::kErrorInvalidData;

    if (requeued)
        *requeued = 0;

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    for (const std::string& profile_id : profile_ids)
    {
        if (profile_id.empty())
            continue; // An empty name matches no row; there is nothing to re-queue for it.

        {
            SqlQuery current(db_, "SELECT state FROM profile_apply_state "
                                  "WHERE host_id=? AND profile_id=?");
            current.addText(host_id);
            current.addText(profile_id);

            const SqlQuery::StepResult step = current.next();
            if (step == SqlQuery::StepResult::FAILED)
            {
                LOG(ERROR) << "Unable to read the queue row:" << db_.lastError();
                return proto::router::kErrorInternalError;
            }

            // No row: nothing was ever queued for this pair, so there is nothing to bring back.
            // Pending is already in the queue and an unapplication takes its own path - the
            // only rows that go back are the applied and the errored ones.
            if (step != SqlQuery::StepResult::ROW)
                continue;

            const QString state = current.columnText(0);
            if (state != QLatin1String(kStateApplied) && state != QLatin1String(kStateError))
                continue;
        }

        SqlQuery query(db_, "UPDATE profile_apply_state SET state=?, detail='' "
                            "WHERE host_id=? AND profile_id=?");
        query.addText(std::string_view(kStatePending));
        query.addText(host_id);
        query.addText(profile_id);

        if (!query.exec())
        {
            LOG(ERROR) << "Unable to requeue the profile:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }

        if (requeued)
            ++*requeued;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::completeUnapply(const std::string& host_id,
                                                 const std::string& profile_id, qint64 version)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty() || profile_id.empty())
        return proto::router::kErrorInvalidData;

    SqlTransaction transaction(db_);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    std::string row_state;
    qint64 row_version = 0;

    {
        SqlQuery current(db_, "SELECT state, version FROM profile_apply_state "
                              "WHERE host_id=? AND profile_id=?");
        current.addText(host_id);
        current.addText(profile_id);

        const SqlQuery::StepResult step = current.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            return proto::router::kErrorInternalError;
        }
        if (step != SqlQuery::StepResult::ROW)
        {
            // Nothing to record - the row was dropped while the command was on its way, which
            // is what a delete of the profile does. Not an error: the removal is done.
            return proto::router::kErrorOk;
        }

        row_state = current.columnTextView(0);
        row_version = current.columnInt64(1);
    }

    if (row_state != kStateUnapply || row_version != version)
    {
        // Somebody has re-purposed the row since the command was sent - a re-assignment queued
        // the profile again, or a newer version replaced it. That newer work owns the row now,
        // flag included: it is its own lifecycle that decides what the host carries, and taking
        // the flag away here would say the host holds nothing while an apply may be on its way,
        // which would make a later delete of the profile drop the row and lose the cleanup.
        LOG(INFO) << "The unapplication of profile" << profile_id << "for host" << host_id
                  << "found the row re-purposed (" << row_state << "v" << row_version
                  << "instead of unapply v" << version << "), it stays";
        return proto::router::kErrorOk;
    }

    // The row is still the unapplication this answer belongs to: its work is done and it goes.
    SqlQuery drop(db_, "DELETE FROM profile_apply_state WHERE host_id=? AND profile_id=? "
                       "AND version=? AND state=?");
    drop.addText(host_id);
    drop.addText(profile_id);
    drop.addInt64(version);
    drop.addText(std::string_view(kStateUnapply));

    if (!drop.exec())
    {
        LOG(ERROR) << "Unable to drop the finished unapplication:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    if (db_.changes() == 0)
    {
        // The row moved between the read above and the delete - impossible inside one immediate
        // transaction, but a row that is not there to delete is not a row to worry about.
        LOG(WARNING) << "The unapplication of profile" << profile_id << "for host" << host_id
                     << "changed while its answer was written";
        return proto::router::kErrorConflict;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db_.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
namespace {

//--------------------------------------------------------------------------------------------------
// Fills |state| from the row the query is standing on. The query has to carry the columns in
// the order the readers below ask for them, applied_payload last.
void readApplyState(SqlQuery& query, ProfileStorage::ApplyState* state)
{
    state->host_id = query.columnText(0).toStdString();
    state->profile_id = query.columnText(1).toStdString();
    state->version = query.columnInt64(2);
    state->state = query.columnText(3).toStdString();
    state->last_attempt = query.columnInt64(4);
    state->detail = query.columnText(5).toStdString();
    state->host_has_profile = query.columnInt64(6) != 0;
    state->applied_payload = query.columnText(7).toStdString();
}

//--------------------------------------------------------------------------------------------------
// Writes the answer of the host into its row, but only while the row still carries |version|
// and still stands in |expected_state| - the state the command was sent from. An answer to a
// command a newer queued version has superseded must not mark the newer version as sent, and
// an answer whose row has been re-purposed since the send (an apply answered after the row
// became an unapplication) must not overwrite the work the row owes now.
//
// |has_profile| is what the answer says about the host carrying the profile: 0 or 1 to write
// it, negative to leave the flag as it stands (a failure decides nothing about what the host
// holds). |applied_payload| is the payload of the version the answer applied, written as the
// snapshot of what the host carries: a string to write it - an empty one erases the snapshot -
// or null to leave it as it stands (a failure does not change what the host has).
std::string_view setAnswer(SqlDatabase& db, const std::string& host_id,
                           const std::string& profile_id, qint64 version,
                           const std::string& expected_state, const char* state,
                           const std::string& detail, int has_profile,
                           const std::string* applied_payload)
{
    SqlTransaction transaction(db);
    if (!transaction.begin(SqlTransaction::Mode::IMMEDIATE))
    {
        LOG(ERROR) << "Unable to begin transaction:" << db.lastError();
        return proto::router::kErrorInternalError;
    }

    {
        SqlQuery current(db, "SELECT state, version FROM profile_apply_state "
                             "WHERE host_id=? AND profile_id=?");
        current.addText(host_id);
        current.addText(profile_id);

        const SqlQuery::StepResult step = current.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db.lastError();
            return proto::router::kErrorInternalError;
        }
        if (step != SqlQuery::StepResult::ROW)
        {
            LOG(WARNING) << "The queue row of profile" << profile_id << "for host" << host_id
                         << "is gone";
            return proto::router::kErrorNotFound;
        }

        const std::string row_state(current.columnTextView(0));
        const qint64 row_version = current.columnInt64(1);

        if (row_version != version)
        {
            LOG(WARNING) << "Dropping a stale answer for profile" << profile_id << "of host"
                         << host_id << "(stored version" << row_version << ", answer for"
                         << version << ")";
            return proto::router::kErrorConflict;
        }

        if (row_state != expected_state)
        {
            LOG(WARNING) << "Dropping an answer for profile" << profile_id << "of host" << host_id
                         << "(the row is" << row_state << ", the command was sent from"
                         << expected_state << ")";
            return proto::router::kErrorConflict;
        }
    }

    SqlQuery query(db, "UPDATE profile_apply_state SET state=?, last_attempt=?, detail=?, "
                       "host_has_profile=COALESCE(?, host_has_profile), "
                       "applied_payload=COALESCE(?, applied_payload) "
                       "WHERE host_id=? AND profile_id=? AND version=? AND state=?");
    query.addText(std::string_view(state));
    query.addInt64(QDateTime::currentSecsSinceEpoch());
    query.addText(detail);
    if (has_profile >= 0)
        query.addInt64(has_profile);
    else
        query.addNull();
    if (applied_payload)
        query.addText(*applied_payload);
    else
        query.addNull();
    query.addText(host_id);
    query.addText(profile_id);
    query.addInt64(version);
    query.addText(expected_state);

    if (!query.exec())
    {
        LOG(ERROR) << "Unable to record the answer:" << db.lastError();
        return proto::router::kErrorInternalError;
    }

    if (db.changes() == 0)
    {
        // The row moved between the read above and the update - impossible inside one
        // immediate transaction, but a row that is not there to write is never an answer.
        LOG(WARNING) << "The queue row of profile" << profile_id << "for host" << host_id
                     << "changed while its answer was written";
        return proto::router::kErrorConflict;
    }

    if (!transaction.commit())
    {
        LOG(ERROR) << "Unable to commit:" << db.lastError();
        return proto::router::kErrorInternalError;
    }

    return proto::router::kErrorOk;
}

} // namespace

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::pendingForHost(const std::string& host_id,
                                                QList<ApplyState>* out) const
{
    CHECK(out);

    out->clear();

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty())
        return proto::router::kErrorInvalidData;

    // Both the applications and the unapplications waiting for the host: an unapply row is
    // pending work exactly like a pending one, only its command is built differently.
    SqlQuery query(db_, "SELECT host_id, profile_id, version, state, last_attempt, detail, "
                        "host_has_profile, applied_payload "
                        "FROM profile_apply_state WHERE host_id=? AND state IN (?, ?) "
                        "ORDER BY profile_id");
    query.addText(host_id);
    query.addText(std::string_view(kStatePending));
    query.addText(std::string_view(kStateUnapply));

    while (true)
    {
        const SqlQuery::StepResult step = query.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            out->clear();
            return proto::router::kErrorInternalError;
        }
        if (step == SqlQuery::StepResult::DONE)
            break;

        out->emplaceBack();
        readApplyState(query, &out->last());
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::statesForHost(const std::string& host_id,
                                               QList<ApplyState>* out) const
{
    CHECK(out);

    out->clear();

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    if (host_id.empty())
        return proto::router::kErrorInvalidData;

    SqlQuery query(db_, "SELECT host_id, profile_id, version, state, last_attempt, detail, "
                        "host_has_profile, applied_payload "
                        "FROM profile_apply_state WHERE host_id=? ORDER BY profile_id");
    query.addText(host_id);

    while (true)
    {
        const SqlQuery::StepResult step = query.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            out->clear();
            return proto::router::kErrorInternalError;
        }
        if (step == SqlQuery::StepResult::DONE)
            break;

        out->emplaceBack();
        readApplyState(query, &out->last());
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::applyStates(QList<ApplyState>* out) const
{
    CHECK(out);

    out->clear();

    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    SqlQuery query(db_, "SELECT host_id, profile_id, version, state, last_attempt, detail, "
                        "host_has_profile, applied_payload "
                        "FROM profile_apply_state ORDER BY host_id, profile_id");

    while (true)
    {
        const SqlQuery::StepResult step = query.next();
        if (step == SqlQuery::StepResult::FAILED)
        {
            LOG(ERROR) << "Unable to execute query:" << db_.lastError();
            out->clear();
            return proto::router::kErrorInternalError;
        }
        if (step == SqlQuery::StepResult::DONE)
            break;

        out->emplaceBack();
        readApplyState(query, &out->last());
    }

    return proto::router::kErrorOk;
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::markApplied(const std::string& host_id,
                                             const std::string& profile_id, qint64 version,
                                             const std::string& detail,
                                             const std::string& expected_state,
                                             const std::string& applied_payload)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    // A success decides the flag: an apply says the host carries the profile, an unapplication
    // says it does not any more. An answer sent from the applied state - the idempotent
    // re-confirm of a row that is already applied - says the host has it, like any apply.
    const int has_profile = (expected_state == kStateUnapply) ? 0 : 1;

    return setAnswer(db_, host_id, profile_id, version, expected_state, kStateApplied, detail,
                     has_profile, &applied_payload);
}

//--------------------------------------------------------------------------------------------------
std::string_view ProfileStorage::markError(const std::string& host_id, const std::string& profile_id,
                                           qint64 version, const std::string& detail,
                                           const std::string& expected_state)
{
    if (!isValid())
    {
        LOG(ERROR) << "Profile storage is not valid";
        return proto::router::kErrorInternalError;
    }

    // A failure says nothing about what the host holds: the flag stays as it stands, and so does
    // the snapshot of the version it holds - the refused command changed nothing on the host.
    return setAnswer(db_, host_id, profile_id, version, expected_state, kStateError, detail, -1,
                     nullptr);
}

//--------------------------------------------------------------------------------------------------
// static
QList<std::string> ProfileStorage::resolveAll(const QList<Profile>& profiles,
                                              const QList<Assignment>& assignments,
                                              const std::string& host_id,
                                              const QStringList& space_chain,
                                              const QStringList& workspace_chain,
                                              const std::string& kind,
                                              const QSet<QString>& no_defaults)
{
    QList<std::string> result;

    if (host_id.empty() || !isKnownKind(kind))
        return result;

    // The profiles of the kind asked for.
    QSet<QString> of_kind;
    for (const Profile& profile : profiles)
    {
        if (profile.kind == kind)
            of_kind.insert(QString::fromStdString(profile.id));
    }

    const auto usable = [&of_kind](const std::string& profile_id)
    {
        return of_kind.contains(QString::fromStdString(profile_id));
    };

    QSet<QString> taken;
    const auto append_candidates = [&result, &taken](QStringList candidates)
    {
        // Candidates of one step in the ascending order of the profile id: two assignments of
        // the same step resolve the same way every time.
        candidates.sort();

        for (const QString& candidate : candidates)
        {
            if (!taken.contains(candidate))
            {
                taken.insert(candidate);
                result.append(candidate.toStdString());
            }
        }
    };

    // An explicit assignment on the host comes before every space, and no flag of inheritance
    // stands in its way: what the host is assigned by name, it takes.
    QStringList candidates;
    for (const Assignment& assignment : assignments)
    {
        if (assignment.scope == kScopeHost && assignment.scope_id == host_id &&
            usable(assignment.profile_id))
        {
            candidates.append(QString::fromStdString(assignment.profile_id));
        }
    }
    append_candidates(candidates);

    // Then the spaces in the order the caller gave them - the chain of the memberships of the
    // host: a default of an earlier space stands before a default of a later one, and a profile
    // already taken (explicitly or by an earlier space) is not repeated. A space the caller put
    // into |no_defaults| - a folder of a workspace the host does not take defaults from - gives
    // nothing here.
    for (const QString& space : space_chain)
    {
        if (no_defaults.contains(space))
            continue;

        candidates.clear();

        for (const Assignment& assignment : assignments)
        {
            if (assignment.scope == kScopeSpace && assignment.scope_id == space.toStdString() &&
                assignment.is_default && usable(assignment.profile_id))
            {
                candidates.append(QString::fromStdString(assignment.profile_id));
            }
        }

        append_candidates(candidates);
    }

    // Then the workspaces in the order the caller gave them: a folder default of any membership
    // stands before a workspace default, and a host at the root of a workspace - in no space at
    // all - is reached by this pass alone. A workspace the host does not take defaults from
    // gives nothing here - read through the mark of kNoDefaultsWorkspacePrefix, so that a
    // folder of the chain that happens to carry the same id is not taken with it.
    for (const QString& workspace : workspace_chain)
    {
        if (no_defaults.contains(QString(kNoDefaultsWorkspacePrefix) + workspace))
            continue;

        candidates.clear();

        for (const Assignment& assignment : assignments)
        {
            if (assignment.scope == kScopeWorkspace &&
                assignment.scope_id == workspace.toStdString() && assignment.is_default &&
                usable(assignment.profile_id))
            {
                candidates.append(QString::fromStdString(assignment.profile_id));
            }
        }

        append_candidates(candidates);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
// static
std::string ProfileStorage::resolve(const QList<Profile>& profiles,
                                    const QList<Assignment>& assignments,
                                    const std::string& host_id, const QStringList& space_chain,
                                    const QStringList& workspace_chain, const std::string& kind,
                                    const QSet<QString>& no_defaults)
{
    const QList<std::string> all =
        resolveAll(profiles, assignments, host_id, space_chain, workspace_chain, kind, no_defaults);
    return all.isEmpty() ? std::string() : all.constFirst();
}

//--------------------------------------------------------------------------------------------------
std::string ProfileStorage::resolveForHost(const std::string& host_id,
                                           const QStringList& space_chain,
                                           const QStringList& workspace_chain,
                                           const std::string& kind) const
{
    QList<Profile> profile_list;
    const std::string_view listed = list(&profile_list);
    if (listed != proto::router::kErrorOk)
        return std::string();

    QList<Assignment> assignment_list;
    const std::string_view read = assignments(&assignment_list);
    if (read != proto::router::kErrorOk)
        return std::string();

    return resolve(profile_list, assignment_list, host_id, space_chain, workspace_chain,
                   kind);
}

//--------------------------------------------------------------------------------------------------
QList<std::string> ProfileStorage::resolveAllForHost(const std::string& host_id,
                                                     const QStringList& space_chain,
                                                     const QStringList& workspace_chain,
                                                     const std::string& kind) const
{
    QList<Profile> profile_list;
    const std::string_view listed = list(&profile_list);
    if (listed != proto::router::kErrorOk)
        return QList<std::string>();

    QList<Assignment> assignment_list;
    const std::string_view read = assignments(&assignment_list);
    if (read != proto::router::kErrorOk)
        return QList<std::string>();

    return resolveAll(profile_list, assignment_list, host_id, space_chain, workspace_chain,
                      kind);
}
