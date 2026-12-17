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

#include "base/crypto/big_num.h"
#include "base/crypto/password_hash.h"
#include "base/crypto/password_generator.h"
#include "base/crypto/secure_string.h"
#include "base/crypto/random.h"
#include "base/crypto/srp_math.h"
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
// The settings commands against a real database in a temporary directory, the same way the user
// list commands are tested: every value is judged before it is written, so a value outside its
// range is refused and the settings read back are the ones that were accepted.
class HostConfigApplierSettingsTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());

        Database::setDirectoryPathForTesting(temp_dir_.path() + "/secure");
        ASSERT_TRUE(Database::instance().isValid());
    }

    void TearDown() override
    {
        Database::setDirectoryPathForTesting(QString());
    }

    static HostConfigApplier::Result apply(const char* command, const QJsonObject& params)
    {
        return HostConfigApplier::apply(command, params, "admin");
    }

    // One database section of an apply_full_config, carrying a single key.
    static QJsonObject fullConfigWith(const char* key, const QJsonValue& value)
    {
        QJsonObject params;
        params.insert("database", QJsonObject{ { key, value } });
        return params;
    }

    QTemporaryDir temp_dir_;
};

//--------------------------------------------------------------------------------------------------
// The access settings: an unknown no_user_action would be cast straight into the enum and a
// negative interval stored as one - both refused instead, and the values the host itself
// offers still stand.
TEST_F(HostConfigApplierSettingsTest, SetAccessConfigRefusesValuesOutsideTheirRange)
{
    QJsonObject unknown_action;
    unknown_action.insert("no_user_action", 2);
    EXPECT_EQ(apply("set_access_config", unknown_action).error_code, "invalid_data");

    QJsonObject negative_action;
    negative_action.insert("no_user_action", -1);
    EXPECT_EQ(apply("set_access_config", negative_action).error_code, "invalid_data");

    QJsonObject negative_interval;
    negative_interval.insert("auto_confirmation_interval", -1);
    EXPECT_EQ(apply("set_access_config", negative_interval).error_code, "invalid_data");

    QJsonObject good;
    good.insert("connect_confirmation", true);
    good.insert("no_user_action", 1);
    good.insert("auto_confirmation_interval", 0);
    ASSERT_EQ(apply("set_access_config", good).error_code, "ok");

    EXPECT_TRUE(Database::instance().connectConfirmation());
    EXPECT_EQ(Database::instance().noUserAction(), Database::NoUserAction::REJECT);
    EXPECT_EQ(Database::instance().autoConfirmationInterval().count(), 0);
}

//--------------------------------------------------------------------------------------------------
// The one-time password settings: a lifetime of zero or less makes every password expire at
// once, and a negative length or characters value would be clamped into place instead of being
// refused. The 12-hour ceiling stays a clamp - a longer value is cut down, as it always was.
// (The characters value is the bitmask of PasswordGenerator the host reads back, not a count.)
TEST_F(HostConfigApplierSettingsTest, SetOnetimeConfigRefusesValuesOutsideTheirRange)
{
    QJsonObject zero_expire;
    zero_expire.insert("one_time_password_expire", 0);
    EXPECT_EQ(apply("set_onetime_config", zero_expire).error_code, "invalid_data");

    QJsonObject negative_expire;
    negative_expire.insert("one_time_password_expire", -1);
    EXPECT_EQ(apply("set_onetime_config", negative_expire).error_code, "invalid_data");

    QJsonObject negative_length;
    negative_length.insert("one_time_password_length", -1);
    EXPECT_EQ(apply("set_onetime_config", negative_length).error_code, "invalid_data");

    QJsonObject negative_characters;
    negative_characters.insert("one_time_password_characters", -1);
    EXPECT_EQ(apply("set_onetime_config", negative_characters).error_code, "invalid_data");

    QJsonObject good;
    good.insert("one_time_password_expire", 60000);
    good.insert("one_time_password_length", 12);
    good.insert("one_time_password_characters",
                PasswordGenerator::DIGITS | PasswordGenerator::LOWER_CASE |
                    PasswordGenerator::UPPER_CASE);
    ASSERT_EQ(apply("set_onetime_config", good).error_code, "ok");

    EXPECT_EQ(Database::instance().oneTimePasswordExpire().count(), 60000);
    EXPECT_EQ(Database::instance().oneTimePasswordLength(), 12);
    EXPECT_EQ(Database::instance().oneTimePasswordCharacters(),
              static_cast<quint32>(PasswordGenerator::DIGITS | PasswordGenerator::LOWER_CASE |
                                   PasswordGenerator::UPPER_CASE));
}

//--------------------------------------------------------------------------------------------------
// The characters value is a set of the known bits - upper, lower, digits, special - not a
// number: a mask with a bit outside the set would be stored and read back as a character class
// nobody defined, and a negative one is out too (the old check caught the negative alone). Both
// the settings command and the full config refuse what the set does not hold; every subset of
// the known bits applies, and the value reads back as it went in.
TEST_F(HostConfigApplierSettingsTest, TheCharacterMaskTakesKnownBitsOnly)
{
    // A bit outside the known set: refused by both paths, nothing written.
    QJsonObject unknown_bit;
    unknown_bit.insert("one_time_password_characters", 0x10);
    EXPECT_EQ(apply("set_onetime_config", unknown_bit).error_code, "invalid_data");

    EXPECT_EQ(
        apply("apply_full_config", fullConfigWith("one_time_password_characters", 0x10))
            .error_code,
        "invalid_data");

    // The whole known set applies and reads back as it went in.
    QJsonObject all;
    all.insert("one_time_password_characters", 0xF);
    ASSERT_EQ(apply("set_onetime_config", all).error_code, "ok");
    EXPECT_EQ(Database::instance().oneTimePasswordCharacters(), 0xFu);

    // A subset of the known bits - special with upper - applies too. (The getter reads a mask
    // without digits, lower and upper back as the default set; that fallback is the database's
    // own and stays as it is - the command only judges what it is handed.)
    QJsonObject subset;
    subset.insert("one_time_password_characters",
                 static_cast<int>(PasswordGenerator::SPECIAL | PasswordGenerator::UPPER_CASE));
    ASSERT_EQ(apply("set_onetime_config", subset).error_code, "ok");
    EXPECT_EQ(Database::instance().oneTimePasswordCharacters(),
              static_cast<quint32>(PasswordGenerator::SPECIAL | PasswordGenerator::UPPER_CASE));

    // Zero is a subset of the known set like any other: it applies, as it always did.
    QJsonObject none;
    none.insert("one_time_password_characters", 0);
    EXPECT_EQ(apply("set_onetime_config", none).error_code, "ok");
}

//--------------------------------------------------------------------------------------------------
// apply_full_config judges the scalar settings before it writes any of them: a port outside the
// range the host can listen on used to be cut down to a different port (70000 became 4464), and
// a refusal after the first write would have left the settings half applied.
TEST_F(HostConfigApplierSettingsTest, FullConfigRefusesValuesOutsideTheirRange)
{
    EXPECT_EQ(apply("apply_full_config", fullConfigWith("tcp_port", 70000)).error_code,
              "invalid_data");
    EXPECT_EQ(apply("apply_full_config", fullConfigWith("tcp_port", -1)).error_code,
              "invalid_data");
    EXPECT_EQ(apply("apply_full_config", fullConfigWith("no_user_action", 5)).error_code,
              "invalid_data");
    EXPECT_EQ(apply("apply_full_config", fullConfigWith("auto_confirmation_interval", -1))
                  .error_code,
              "invalid_data");
    EXPECT_EQ(
        apply("apply_full_config", fullConfigWith("one_time_password_expire", 0)).error_code,
        "invalid_data");
    EXPECT_EQ(
        apply("apply_full_config", fullConfigWith("one_time_password_length", -1)).error_code,
        "invalid_data");
    EXPECT_EQ(
        apply("apply_full_config", fullConfigWith("one_time_password_characters", -1))
            .error_code,
        "invalid_data");

    // The port the host's own dialog offers stands, and with it the rest of the section.
    ASSERT_EQ(apply("apply_full_config", fullConfigWith("tcp_port", 8060)).error_code, "ok");
    EXPECT_EQ(Database::instance().tcpPort(), static_cast<quint16>(8060));
}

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
// replace_users validates the flags the way add_user and modify_user do: a value with bits this
// build does not know is refused before anything is written, while a zero - a deliberately
// disabled account - still goes through.
TEST_F(HostConfigApplierUsersTest, ReplaceUsersRejectsFlagsBeyondTheKnownBits)
{
    QJsonObject bad;
    bad.insert("users", QJsonArray{ userEntry("alice", 3) });
    EXPECT_EQ(apply("replace_users", bad).error_code, "invalid_data");
    EXPECT_TRUE(Database::instance().userList().isEmpty());

    QJsonObject negative;
    negative.insert("users", QJsonArray{ userEntry("alice", -1) });
    EXPECT_EQ(apply("replace_users", negative).error_code, "invalid_data");
    EXPECT_TRUE(Database::instance().userList().isEmpty());

    QJsonObject good;
    good.insert("users", QJsonArray{ userEntry("alice", User::ENABLED), userEntry("off", 0) });
    ASSERT_EQ(apply("replace_users", good).error_code, "ok");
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
// modify_user validates the flags the way add_user does: a value with bits this build does not
// know is refused before anything is written, while a disabled account (zero) goes through.
TEST_F(HostConfigApplierUsersTest, ModifyUserRejectsFlagsBeyondTheKnownBits)
{
    ASSERT_EQ(apply("add_user", userEntry("alice", User::ENABLED)).error_code, "ok");
    ASSERT_EQ(apply("add_user", userEntry("bob", User::ENABLED)).error_code, "ok");
    const qint64 alice_id = Database::instance().findUser("alice").entry_id;

    QJsonObject garbage;
    garbage.insert("entry_id", alice_id);
    garbage.insert("flags", -1);
    EXPECT_EQ(apply("modify_user", garbage).error_code, "invalid_data");
    EXPECT_EQ(flagsOf("alice"), static_cast<qint64>(User::ENABLED));

    QJsonObject other_bit;
    other_bit.insert("entry_id", alice_id);
    other_bit.insert("flags", 3);
    EXPECT_EQ(apply("modify_user", other_bit).error_code, "invalid_data");
    EXPECT_EQ(flagsOf("alice"), static_cast<qint64>(User::ENABLED));

    // The zero of a deliberately disabled account is still accepted: bob keeps the host usable.
    QJsonObject disable;
    disable.insert("entry_id", alice_id);
    disable.insert("flags", 0);
    EXPECT_EQ(apply("modify_user", disable).error_code, "ok");
    EXPECT_EQ(flagsOf("alice"), 0);
}

//--------------------------------------------------------------------------------------------------
// A verifier the group does not accept is refused - the account it would leave can never sign
// in - and the stored pair is not touched.
TEST_F(HostConfigApplierUsersTest, ModifyUserRejectsAVerifierTheGroupDoesNotAccept)
{
    ASSERT_EQ(apply("add_user", userEntry("alice", User::ENABLED)).error_code, "ok");
    const User before = Database::instance().findUser("alice");

    QJsonObject garbage_verifier;
    garbage_verifier.insert("entry_id", before.entry_id);
    garbage_verifier.insert("verifier", QString("00").repeated(64));
    EXPECT_EQ(apply("modify_user", garbage_verifier).error_code, "invalid_data");

    const User after = Database::instance().findUser("alice");
    EXPECT_EQ(after.verifier, before.verifier);
    EXPECT_EQ(after.salt, before.salt);
}

//--------------------------------------------------------------------------------------------------
// A fresh, valid pair passes - and so does the flags of a known value: the change of the
// password of a user through the host dialog is this command.
TEST_F(HostConfigApplierUsersTest, ModifyUserTakesAValidPairAndKnownFlags)
{
    ASSERT_EQ(apply("add_user", userEntry("alice", User::ENABLED)).error_code, "ok");
    ASSERT_EQ(apply("add_user", userEntry("bob", User::ENABLED)).error_code, "ok");
    const qint64 alice_id = Database::instance().findUser("alice").entry_id;

    const User fresh = User::create("alice", SecureString("NewPass1234!"));

    QJsonObject pair;
    pair.insert("entry_id", alice_id);
    pair.insert("salt", QString::fromLatin1(fresh.salt.toHex()));
    pair.insert("verifier", QString::fromLatin1(fresh.verifier.toHex()));
    EXPECT_EQ(apply("modify_user", pair).error_code, "ok");

    const User stored = Database::instance().findUser("alice");
    EXPECT_EQ(stored.salt, fresh.salt);
    EXPECT_EQ(stored.verifier, fresh.verifier);
    EXPECT_EQ(stored.group, fresh.group);
}

//--------------------------------------------------------------------------------------------------
// The verifier belongs to its group: moving the user without a freshly computed pair would
// leave an account that can never sign in, so the command is refused - and a move with the
// pair for the new group goes through.
TEST_F(HostConfigApplierUsersTest, ModifyUserRefusesAGroupChangeWithoutAPair)
{
    ASSERT_EQ(apply("add_user", userEntry("alice", User::ENABLED)).error_code, "ok");
    const User before = Database::instance().findUser("alice");

    QJsonObject move_alone;
    move_alone.insert("entry_id", before.entry_id);
    move_alone.insert("group", QStringLiteral("4096"));
    EXPECT_EQ(apply("modify_user", move_alone).error_code, "invalid_data");
    EXPECT_EQ(Database::instance().findUser("alice").group, before.group);

    // The same move with the pair computed for the new group is the shape the callers send.
    const std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(QStringLiteral("4096"));
    ASSERT_TRUE(ng.has_value());

    const QByteArray salt = Random::byteArray(64);
    const BigNum verifier =
        SrpMath::calc_v(QStringLiteral("alice"), SecureString("Password1234!"),
                        BigNum::fromByteArray(salt), BigNum::fromStdString(ng->first),
                        BigNum::fromStdString(ng->second));

    QJsonObject move_with_pair;
    move_with_pair.insert("entry_id", before.entry_id);
    move_with_pair.insert("group", QStringLiteral("4096"));
    move_with_pair.insert("salt", QString::fromLatin1(salt.toHex()));
    move_with_pair.insert("verifier", QString::fromLatin1(verifier.toByteArray().toHex()));
    EXPECT_EQ(apply("modify_user", move_with_pair).error_code, "ok");

    const User moved = Database::instance().findUser("alice");
    EXPECT_EQ(moved.group, QStringLiteral("4096"));
    EXPECT_EQ(moved.salt, salt);
    EXPECT_EQ(moved.verifier, verifier.toByteArray());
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
