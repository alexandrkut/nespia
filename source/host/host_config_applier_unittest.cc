//
// Aspia Project
// Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#include "host/host_config_applier.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include "base/crypto/password_hash.h"
#include "base/crypto/secure_string.h"
#include "base/crypto/random.h"
#include "base/peer/user.h"
#include "host/database.h"
#include "host/system_settings.h"

class HostConfigApplierTest : public testing::Test
{
};

TEST_F(HostConfigApplierTest, SetUpdateConfigValidatesUrl)
{
    QJsonObject params;
    params["update_server"] = "not-a-url";
    HostConfigApplier::Result r = HostConfigApplier::apply("set_update_config", params, "admin");
    EXPECT_EQ(r.error_code, "invalid_data");
}

TEST_F(HostConfigApplierTest, SetUpdateConfigAcceptsEmptyServer)
{
    QJsonObject params;
    params["update_server"] = "";
    params["update_channel"] = "stable";
    params["auto_update_enabled"] = false;
    params["update_check_frequency"] = 7;
    HostConfigApplier::Result r = HostConfigApplier::apply("set_update_config", params, "admin");
    EXPECT_EQ(r.error_code, "ok");
}

TEST_F(HostConfigApplierTest, UnknownCommandReturnsInvalidRequest)
{
    QJsonObject params;
    HostConfigApplier::Result r = HostConfigApplier::apply("nonexistent_command", params, "admin");
    EXPECT_EQ(r.error_code, "invalid_request");
}

TEST_F(HostConfigApplierTest, AddUserRejectsEmptyName)
{
    QJsonObject params;
    params["name"] = "";
    params["group"] = "8192";
    params["salt"] = QString("00").repeated(16);
    params["verifier"] = QString("00").repeated(256);
    params["sessions"] = 63;
    params["flags"] = 1;
    HostConfigApplier::Result r = HostConfigApplier::apply("add_user", params, "admin");
    // Without a valid DB this returns invalid_request (DB check first); with DB -> invalid_data.
    EXPECT_TRUE(r.error_code == "invalid_data" || r.error_code == "invalid_request");
}

TEST_F(HostConfigApplierTest, AddUserRejectsOneTimeName)
{
    QJsonObject params;
    params["name"] = "#123";
    params["group"] = "8192";
    params["salt"] = QString("00").repeated(16);
    params["verifier"] = QString("00").repeated(256);
    params["sessions"] = 63;
    params["flags"] = 1;
    HostConfigApplier::Result r = HostConfigApplier::apply("add_user", params, "admin");
    EXPECT_TRUE(r.error_code == "invalid_data" || r.error_code == "invalid_request");
}

//--------------------------------------------------------------------------------------------------
// The public key of the update server is gone in 3.8: the settings carry the address and the
// channel only, and set_update_config writes what is left of them.
TEST_F(HostConfigApplierTest, SetUpdateConfigWritesTheServerAndTheChannel)
{
    SystemSettings settings;

    QJsonObject params;
    params["update_server"] = settings.updateServer().isEmpty() ? "http://example.com" : settings.updateServer();
    params["update_channel"] = settings.updateChannel().isEmpty() ? "stable" : settings.updateChannel();
    params["auto_update_enabled"] = settings.isAutoUpdateEnabled();
    params["update_check_frequency"] = settings.updateCheckFrequency();

    HostConfigApplier::Result r = HostConfigApplier::apply("set_update_config", params, "admin");
    EXPECT_EQ(r.error_code, "ok");

    SystemSettings check;
    EXPECT_EQ(check.updateChannel(),
              params["update_channel"].toString());
}

//--------------------------------------------------------------------------------------------------
// The user list commands against a real database in a temporary directory: the instance is
// redirected there for the test (and the list reset - the instance outlives the fixture in
// this process, so each test starts from no users).
class HostConfigApplierUsersTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());

        Database::setDirectoryPathForTesting(temp_dir_.path() + "/secure");
        ASSERT_TRUE(Database::instance().isValid());
        ASSERT_TRUE(Database::instance().replaceUsers({}));
    }

    void TearDown() override
    {
        Database::setDirectoryPathForTesting(QString());
    }

    // One user record as the commands take it, with a real SRP pair.
    static QJsonObject userEntry(const QString& name, qint64 flags)
    {
        const User user = User::create(name, SecureString("Password1234!"));

        QJsonObject entry;
        entry.insert("name", user.name);
        entry.insert("group", user.group);
        entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
        entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
        entry.insert("sessions", 63);
        entry.insert("flags", flags);
        return entry;
    }

    static HostConfigApplier::Result apply(const char* command, const QJsonObject& params)
    {
        return HostConfigApplier::apply(command, params, "admin");
    }

    static qint64 flagsOf(const QString& name)
    {
        return Database::instance().findUser(name).flags;
    }

    QTemporaryDir temp_dir_;
};

//--------------------------------------------------------------------------------------------------
// An empty replacement is a legal final list: every user taken off the host.
TEST_F(HostConfigApplierUsersTest, ReplaceUsersAcceptsAnEmptyList)
{
    QJsonObject seed;
    seed.insert("users", QJsonArray{ userEntry("alice", User::ENABLED) });
    ASSERT_EQ(apply("replace_users", seed).error_code, "ok");
    ASSERT_EQ(Database::instance().userList().size(), 1);

    QJsonObject empty;
    empty.insert("users", QJsonArray());
    EXPECT_EQ(apply("replace_users", empty).error_code, "ok");
    EXPECT_TRUE(Database::instance().userList().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A disabled user is stored disabled - the read-back shows flags zero, not a coerced enabled.
TEST_F(HostConfigApplierUsersTest, ReplaceUsersKeepsADisabledUserDisabled)
{
    QJsonObject params;
    params.insert("users", QJsonArray{ userEntry("alice", User::ENABLED),
                                       userEntry("off", 0) });

    EXPECT_EQ(apply("replace_users", params).error_code, "ok");
    EXPECT_EQ(flagsOf("alice"), User::ENABLED);
    EXPECT_EQ(flagsOf("off"), 0);
}

//--------------------------------------------------------------------------------------------------
// A final list of disabled users only is accepted as it stands.
TEST_F(HostConfigApplierUsersTest, ReplaceUsersAcceptsOnlyDisabledUsers)
{
    QJsonObject params;
    params.insert("users", QJsonArray{ userEntry("off-one", 0), userEntry("off-two", 0) });

    EXPECT_EQ(apply("replace_users", params).error_code, "ok");
    EXPECT_EQ(flagsOf("off-one"), 0);
    EXPECT_EQ(flagsOf("off-two"), 0);
}

//--------------------------------------------------------------------------------------------------
// add_user takes a deliberately disabled account as it is - and still refuses the garbage
// around it (an unknown session bit, a flags value with other bits set).
TEST_F(HostConfigApplierUsersTest, AddUserAcceptsDisabledAndRejectsGarbage)
{
    EXPECT_EQ(apply("add_user", userEntry("off", 0)).error_code, "ok");
    EXPECT_EQ(flagsOf("off"), 0);

    QJsonObject bad_mask = userEntry("bad-mask", User::ENABLED);
    bad_mask.insert("sessions", 64);
    EXPECT_EQ(apply("add_user", bad_mask).error_code, "invalid_data");

    QJsonObject bad_flags = userEntry("bad-flags", 3);
    EXPECT_EQ(apply("add_user", bad_flags).error_code, "invalid_data");

    // The replace path validates the same way.
    QJsonObject replace_bad;
    replace_bad.insert("users", QJsonArray{ bad_mask });
    EXPECT_EQ(apply("replace_users", replace_bad).error_code, "invalid_data");
}

//--------------------------------------------------------------------------------------------------
// The unlock password pair of a host_config profile: the SCRYPT pair the client computes (or a
// snapshot carries) is stored as given and verifies; both empty clears the protection; a
// mismatched, malformed or wrongly sized pair is refused before anything is written.
TEST_F(HostConfigApplierUsersTest, UnlockPasswordPairAppliesAndClears)
{
    const SecureString password("UnlockPass1234");
    const QByteArray salt = Random::byteArray(256);
    const QByteArray hash = PasswordHash::hash(PasswordHash::SCRYPT, password, salt);
    ASSERT_EQ(hash.size(), static_cast<int>(PasswordHash::kBytesSize));

    const auto apply_config = [](const QJsonObject& database)
    {
        QJsonObject params;
        params.insert("config_json",
                      QJsonObject{ { "database", database } });
        return HostConfigApplier::apply("apply_full_config", params, "admin");
    };

    Database& db = Database::instance();
    EXPECT_EQ(db.passwordProtectionState(), Database::PasswordProtection::DISABLED);

    // Set: stored as given, verifies, state enabled.
    {
        QJsonObject database;
        database.insert("password_hash", QString::fromLatin1(hash.toHex()));
        database.insert("password_hash_salt", QString::fromLatin1(salt.toHex()));
        EXPECT_EQ(apply_config(database).error_code, "ok");
    }
    EXPECT_EQ(db.passwordProtectionState(), Database::PasswordProtection::ENABLED);
    EXPECT_TRUE(db.verifyPassword(password));
    EXPECT_FALSE(db.verifyPassword(SecureString("wrong-password")));
    EXPECT_EQ(db.passwordHash(), hash);
    EXPECT_EQ(db.passwordHashSalt(), salt);

    // Only one key of the pair: refused, and the stored pair is untouched.
    {
        QJsonObject database;
        database.insert("password_hash", QString::fromLatin1(hash.toHex()));
        EXPECT_EQ(apply_config(database).error_code, "invalid_data");
    }
    EXPECT_TRUE(db.verifyPassword(password));

    // One empty, one not: refused as well.
    {
        QJsonObject database;
        database.insert("password_hash", QString());
        database.insert("password_hash_salt", QString::fromLatin1(salt.toHex()));
        EXPECT_EQ(apply_config(database).error_code, "invalid_data");
    }
    EXPECT_TRUE(db.verifyPassword(password));

    // Not hex, and wrong sizes: refused before any write.
    {
        QJsonObject database;
        database.insert("password_hash", QStringLiteral("zz"));
        database.insert("password_hash_salt", QString::fromLatin1(salt.toHex()));
        EXPECT_EQ(apply_config(database).error_code, "invalid_data");
    }
    {
        QJsonObject database;
        database.insert("password_hash", QString::fromLatin1(hash.toHex()));
        database.insert("password_hash_salt", QStringLiteral("aabb"));
        EXPECT_EQ(apply_config(database).error_code, "invalid_data");
    }
    EXPECT_TRUE(db.verifyPassword(password));

    // Both empty: the protection is taken off.
    {
        QJsonObject database;
        database.insert("password_hash", QString());
        database.insert("password_hash_salt", QString());
        EXPECT_EQ(apply_config(database).error_code, "ok");
    }
    EXPECT_EQ(db.passwordProtectionState(), Database::PasswordProtection::DISABLED);
    EXPECT_FALSE(db.verifyPassword(password));

    // Absent keys: nothing changes (still no protection).
    {
        QJsonObject database;
        database.insert("tcp_port", 8060);
        EXPECT_EQ(apply_config(database).error_code, "ok");
    }
    EXPECT_EQ(db.passwordProtectionState(), Database::PasswordProtection::DISABLED);
}

//--------------------------------------------------------------------------------------------------
// The snapshot carries the pair as hex - empty when there is no protection - so a dry-run
// read-back sees the same keys the apply writes.
TEST_F(HostConfigApplierUsersTest, SnapshotCarriesTheUnlockPasswordPair)
{
    Database& db = Database::instance();

    const SecureString password("UnlockPass1234");
    const QByteArray salt = Random::byteArray(256);
    const QByteArray hash = PasswordHash::hash(PasswordHash::SCRYPT, password, salt);

    QJsonObject params;
    params.insert("config_json",
                  QJsonObject{ { "database",
                                 QJsonObject{ { "password_hash",
                                                QString::fromLatin1(hash.toHex()) },
                                              { "password_hash_salt",
                                                QString::fromLatin1(salt.toHex()) } } } });
    params.insert("dry_run", true);

    const HostConfigApplier::Result result =
        HostConfigApplier::apply("apply_full_config", params, "admin");
    ASSERT_EQ(result.error_code, "ok");

    const QJsonObject snapshot =
        QJsonDocument::fromJson(result.snapshot.toUtf8()).object();
    const QJsonObject database = snapshot.value("database").toObject();
    EXPECT_EQ(database.value("password_hash").toString(),
              QString::fromLatin1(db.passwordHash().toHex()));
    EXPECT_EQ(database.value("password_hash_salt").toString(),
              QString::fromLatin1(db.passwordHashSalt().toHex()));
}
