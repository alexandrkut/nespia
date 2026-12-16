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

#include "client/desktop/management/router_profile_edit_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSpinBox>

#include <gtest/gtest.h>

#include "base/crypto/password_hash.h"
#include "base/crypto/secure_string.h"
#include "base/peer/user.h"
#include "client/desktop/management/router_profile_params.h"
#include "common/desktop/password_edit.h"

class RouterProfileEditDialogTestPeer
{
public:
    static QComboBox* kindBox(RouterProfileEditDialog& dialog) { return dialog.combo_kind_; }
    static QComboBox* modeBox(RouterProfileEditDialog& dialog) { return dialog.combo_config_mode_; }
    static QPlainTextEdit* configEdit(RouterProfileEditDialog& dialog)
    {
        return dialog.edit_config_;
    }
    static bool applyPassword(RouterProfileEditDialog& dialog, const QString& user_name,
                              const SecureString& password)
    {
        return dialog.applyUserPassword(user_name, password);
    }
    static bool configIsValid(RouterProfileEditDialog& dialog)
    {
        return dialog.configIsValid();
    }
};

namespace {

//--------------------------------------------------------------------------------------------------
// Two users of a credentials profile, built the way the router stores them.
QJsonArray twoUsers()
{
    const User alice = User::create("alice", SecureString("Password1234!"));
    const User bob = User::create("bob", SecureString("AnotherPass1!"));

    const auto entry = [](const User& user)
    {
        QJsonObject object;
        object.insert("name", user.name);
        object.insert("group", user.group);
        object.insert("salt", QString::fromLatin1(user.salt.toHex()));
        object.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
        object.insert("sessions", 63);
        object.insert("flags", User::ENABLED);
        return object;
    };

    return QJsonArray{ entry(alice), entry(bob) };
}

} // namespace

//--------------------------------------------------------------------------------------------------
// Editing a credentials profile: the kind is fixed, and changing the password of one user
// recomputes only that pair - the same flow the bulk dialog of phase 3a had, now behind the
// save of the edit dialog.
TEST(RouterProfileEditDialogTest, ChangingAPasswordInTheEditDialogRecomputesOnePair)
{
    const QJsonArray before = twoUsers();

    RouterProfileEditDialog dialog(false, "credentials", "office", before, nullptr);

    EXPECT_EQ(dialog.profileKind(), "credentials");
    EXPECT_FALSE(RouterProfileEditDialogTestPeer::kindBox(dialog)->isEnabled());
    EXPECT_EQ(dialog.profileName(), "office");
    EXPECT_EQ(dialog.profilePayload().toArray(), before);

    ASSERT_TRUE(RouterProfileEditDialogTestPeer::applyPassword(
        dialog, "alice", SecureString("NewPass5678!")));

    const QJsonArray after = dialog.profilePayload().toArray();
    ASSERT_EQ(after.size(), 2);

    EXPECT_NE(after.at(0).toObject().value("salt").toString(),
              before.at(0).toObject().value("salt").toString());
    EXPECT_NE(after.at(0).toObject().value("verifier").toString(),
              before.at(0).toObject().value("verifier").toString());
    EXPECT_EQ(after.at(0).toObject().value("group").toString(),
              before.at(0).toObject().value("group").toString());
    EXPECT_EQ(after.at(1), before.at(1));

    EXPECT_FALSE(RouterProfileEditDialogTestPeer::applyPassword(
        dialog, "nobody", SecureString("NewPass5678!")));
}

//--------------------------------------------------------------------------------------------------
// Creating a profile offers the kind, and a host_config profile is valid only as a configuration
// the host would take: JSON object with a system or a database section.
TEST(RouterProfileEditDialogTest, AHostConfigProfileIsValidatedAsAConfiguration)
{
    RouterProfileEditDialog dialog(true, "host_config", QString(),
                                   QJsonValue(QJsonObject{ { "system", QJsonObject() } }),
                                   nullptr);

    EXPECT_EQ(dialog.profileKind(), "host_config");
    EXPECT_TRUE(RouterProfileEditDialogTestPeer::kindBox(dialog)->isEnabled());

    // The JSON text is checked in the advanced mode - the dialog opens on the form.
    RouterProfileEditDialogTestPeer::modeBox(dialog)->setCurrentIndex(1);

    QPlainTextEdit* edit = RouterProfileEditDialogTestPeer::configEdit(dialog);

    edit->setPlainText(QStringLiteral("{}"));
    EXPECT_FALSE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    edit->setPlainText(QStringLiteral("not json"));
    EXPECT_FALSE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    edit->setPlainText(QStringLiteral(R"({"database":{"tcp_port":8060}})"));
    EXPECT_TRUE(RouterProfileEditDialogTestPeer::configIsValid(dialog));
    EXPECT_EQ(dialog.profilePayload().toObject().value("database").toObject().value("tcp_port")
                  .toInteger(),
              8060);
}

//--------------------------------------------------------------------------------------------------
// The form opens filled from the payload of an existing profile - the keys it carries stand
// checked with their values - and writes back its own fields over the payload: the settings the
// form does not offer stay in it, opening and saving must not drop them.
TEST(RouterProfileEditDialogTest, TheFormIsFilledFromThePayloadAndKeepsTheExcludedKeys)
{
    const QJsonObject payload{
        { "system",
          QJsonObject{ { "update_channel", "beta" },
                       { "update_check_frequency", 30 },
                       { "auto_update_enabled", true },
                       { "application_shutdown_disabled", true } } },
        { "database",
          QJsonObject{ { "one_time_password", true },
                       { "one_time_password_length", 10 },
                       { "connect_confirmation", true },
                       { "auto_confirmation_interval", 45000 },
                       { "preferred_video_capturer", 2 } } }
    };

    RouterProfileEditDialog dialog(false, "host_config", "servers", payload, nullptr);

    const auto check = [&dialog](const char* name)
    { return dialog.findChild<QCheckBox*>(QLatin1String(name)); };
    const auto combo = [&dialog](const char* name)
    { return dialog.findChild<QComboBox*>(QLatin1String(name)); };
    const auto spin = [&dialog](const char* name)
    { return dialog.findChild<QSpinBox*>(QLatin1String(name)); };

    EXPECT_TRUE(check("include_update_channel")->isChecked());
    EXPECT_EQ(combo("editor_update_channel")->currentData().toString(), "beta");
    EXPECT_TRUE(check("include_update_check_frequency")->isChecked());
    EXPECT_EQ(combo("editor_update_check_frequency")->currentData().toInt(), 30);
    EXPECT_TRUE(check("include_auto_update_enabled")->isChecked());
    EXPECT_TRUE(check("editor_auto_update_enabled")->isChecked());
    EXPECT_FALSE(check("include_update_server")->isChecked());

    EXPECT_TRUE(check("include_one_time_password")->isChecked());
    EXPECT_TRUE(check("editor_one_time_password")->isChecked());
    EXPECT_EQ(spin("editor_one_time_password_length")->value(), 10);
    EXPECT_FALSE(check("include_one_time_password_expire")->isChecked());
    EXPECT_TRUE(check("include_connect_confirmation")->isChecked());
    EXPECT_EQ(spin("editor_auto_confirmation_interval")->value(), 45);
    EXPECT_TRUE(check("include_application_shutdown_disabled")->isChecked());

    const QJsonObject built = dialog.profilePayload().toObject();
    const QJsonObject system = built.value("system").toObject();
    const QJsonObject database = built.value("database").toObject();

    EXPECT_EQ(system.value("update_channel").toString(), "beta");
    EXPECT_EQ(system.value("update_check_frequency").toInteger(), 30);
    EXPECT_TRUE(system.value("auto_update_enabled").toBool());
    EXPECT_TRUE(system.value("application_shutdown_disabled").toBool());

    EXPECT_TRUE(database.value("one_time_password").toBool());
    EXPECT_EQ(database.value("one_time_password_length").toInteger(), 10);
    EXPECT_EQ(database.value("auto_confirmation_interval").toInteger(), 45000);
    EXPECT_FALSE(database.contains("one_time_password_expire"));

    // The keys the form never shows are still there after an open-and-save.
    EXPECT_EQ(database.value("preferred_video_capturer").toInteger(), 2);
    EXPECT_FALSE(system.contains("preferred_video_capturer"));
}

//--------------------------------------------------------------------------------------------------
// Opening a profile with keys outside the form and pressing OK keeps them, while the fields the
// form does know stay the form's to change - and switching to the JSON view shows what OK
// would write, so the switch alone loses nothing either.
TEST(RouterProfileEditDialogTest, FormModeKeepsWhatTheFormCannotShow)
{
    const QJsonObject payload{
        { "system", QJsonObject{ { "update_channel", "beta" },
                                 { "preferred_video_capturer", 2 } } },
        { "database", QJsonObject{ { "tcp_port", 8060 },
                                   { "users", QJsonArray{ QJsonObject{ { "name", "alice" } } } } } }
    };

    RouterProfileEditDialog dialog(false, "host_config", "servers", payload, nullptr);

    const auto check = [&dialog](const char* name)
    { return dialog.findChild<QCheckBox*>(QLatin1String(name)); };
    const auto edit = [&dialog](const char* name)
    { return dialog.findChild<QLineEdit*>(QLatin1String(name)); };

    // As opened: the keys outside the form survive the roundtrip through the form.
    QJsonObject built = dialog.profilePayload().toObject();
    EXPECT_EQ(built.value("system").toObject().value("preferred_video_capturer").toInteger(), 2);
    EXPECT_EQ(built.value("system").toObject().value("update_channel").toString(), "beta");
    EXPECT_EQ(built.value("database").toObject().value("tcp_port").toInteger(), 8060);
    ASSERT_TRUE(built.value("database").toObject().value("users").isArray());
    EXPECT_EQ(built.value("database").toObject().value("users").toArray().size(), 1);

    // A field the form knows is the form's to write - over whatever the payload carried.
    check("include_update_server")->setChecked(true);
    edit("editor_update_server")->setText(QStringLiteral("https://updates.example"));

    built = dialog.profilePayload().toObject();
    EXPECT_EQ(built.value("system").toObject().value("update_server").toString(),
              QStringLiteral("https://updates.example"));
    EXPECT_EQ(built.value("database").toObject().value("tcp_port").toInteger(), 8060);

    // Unchecking a field takes its key out of the profile - the form decides the keys it
    // knows - and takes nothing else with it.
    check("include_update_channel")->setChecked(false);

    built = dialog.profilePayload().toObject();
    EXPECT_FALSE(built.value("system").toObject().contains("update_channel"));
    EXPECT_EQ(built.value("system").toObject().value("preferred_video_capturer").toInteger(), 2);
    EXPECT_EQ(built.value("database").toObject().value("tcp_port").toInteger(), 8060);

    // The JSON view shows what OK would write: the keys outside the form are in the text, so
    // the switch alone loses nothing.
    RouterProfileEditDialogTestPeer::modeBox(dialog)->setCurrentIndex(1);
    const QString text = RouterProfileEditDialogTestPeer::configEdit(dialog)->toPlainText();
    EXPECT_TRUE(text.contains(QLatin1String("tcp_port")));
    EXPECT_TRUE(text.contains(QLatin1String("preferred_video_capturer")));
    EXPECT_TRUE(text.contains(QLatin1String("updates.example")));
    EXPECT_FALSE(text.contains(QLatin1String("update_channel")));

    // JSON mode as before: what the text says is what the payload is.
    const QJsonObject text_object = QJsonDocument::fromJson(text.toUtf8()).object();
    EXPECT_FALSE(text_object.isEmpty());
    EXPECT_EQ(dialog.profilePayload().toObject(), text_object);
}

//--------------------------------------------------------------------------------------------------
// Only the checked fields go into the payload, and the form refuses what the host would refuse:
// a lifetime of zero included, a check frequency outside 1/7/30 loaded from a payload.
TEST(RouterProfileEditDialogTest, TheFormBuildsItsPayloadFromTheCheckedFieldsOnly)
{
    RouterProfileEditDialog dialog(true, "host_config", QString(), QJsonValue(QJsonObject()),
                                   nullptr);

    const auto check = [&dialog](const char* name)
    { return dialog.findChild<QCheckBox*>(QLatin1String(name)); };
    const auto combo = [&dialog](const char* name)
    { return dialog.findChild<QComboBox*>(QLatin1String(name)); };
    const auto spin = [&dialog](const char* name)
    { return dialog.findChild<QSpinBox*>(QLatin1String(name)); };

    // Nothing checked: no payload worth sending.
    EXPECT_FALSE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    check("include_update_channel")->setChecked(true);
    combo("editor_update_channel")->setCurrentIndex(1); // beta
    check("include_one_time_password")->setChecked(true);
    check("editor_one_time_password")->setChecked(true);
    check("include_one_time_password_length")->setChecked(true);
    spin("editor_one_time_password_length")->setValue(14);
    check("include_one_time_password_expire")->setChecked(true);
    spin("editor_one_time_password_expire")->setValue(0);

    // A lifetime of zero is refused at the dialog, not by the host later.
    EXPECT_FALSE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    spin("editor_one_time_password_expire")->setValue(60000);
    EXPECT_TRUE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    // Without the shutdown checkbox the key is absent - the host keeps its own setting.
    EXPECT_FALSE(check("include_application_shutdown_disabled")->isChecked());
    EXPECT_FALSE(dialog.profilePayload()
                     .toObject()
                     .value("system")
                     .toObject()
                     .contains("application_shutdown_disabled"));

    check("include_application_shutdown_disabled")->setChecked(true);

    const QJsonObject built = dialog.profilePayload().toObject();
    EXPECT_EQ(built.value("system").toObject().value("update_channel").toString(), "beta");
    EXPECT_TRUE(built.value("system")
                    .toObject()
                    .value("application_shutdown_disabled")
                    .toBool());
    EXPECT_FALSE(built.value("system").toObject().contains("update_server"));

    const QJsonObject database = built.value("database").toObject();
    EXPECT_TRUE(database.value("one_time_password").toBool());
    EXPECT_EQ(database.value("one_time_password_length").toInteger(), 14);
    EXPECT_EQ(database.value("one_time_password_expire").toInteger(), 60000);
    EXPECT_FALSE(database.contains("one_time_password_characters"));
}

//--------------------------------------------------------------------------------------------------
// The shutdown field is its own inclusion: checked writes the key true, unchecked writes
// nothing at all - a profile that never mentions it leaves the host's own setting alone.
TEST(RouterProfileEditDialogTest, ShutdownFieldWritesOnlyWhenChecked)
{
    RouterProfileEditDialog dialog(false, "host_config", "servers",
                                   QJsonValue(QJsonObject{ { "system", QJsonObject() } }),
                                   nullptr);

    QCheckBox* toggle = dialog.findChild<QCheckBox*>(
        QStringLiteral("include_application_shutdown_disabled"));
    ASSERT_NE(toggle, nullptr);

    EXPECT_FALSE(toggle->isChecked());
    EXPECT_FALSE(dialog.profilePayload()
                     .toObject()
                     .value("system")
                     .toObject()
                     .contains("application_shutdown_disabled"));

    toggle->setChecked(true);
    EXPECT_TRUE(dialog.profilePayload()
                    .toObject()
                    .value("system")
                    .toObject()
                    .value("application_shutdown_disabled")
                    .toBool());
}

//--------------------------------------------------------------------------------------------------
// A check frequency the host does not accept, loaded from an existing payload, is shown in the
// form as it stands - and the form refuses to save it back.
TEST(RouterProfileEditDialogTest, AnInvalidFrequencyFromAPayloadIsRefused)
{
    const QJsonObject payload{
        { "system", QJsonObject{ { "update_check_frequency", 5 } } }
    };

    RouterProfileEditDialog dialog(false, "host_config", "servers", payload, nullptr);

    EXPECT_FALSE(RouterProfileEditDialogTestPeer::configIsValid(dialog));
}

//--------------------------------------------------------------------------------------------------
// The unlock password of the form: an existing pair stands checked with empty fields and is
// kept byte for byte; a new password is hashed the host's way (a fresh 256-byte salt, the
// SCRYPT hash from base - the parity check recomputes it from the payload); unchecking writes
// both keys empty. Validation is the host's: non-empty and repeated exactly.
TEST(RouterProfileEditDialogTest, UnlockPasswordRoundTripsAndHashesLikeTheHost)
{
    const QString existing_hash = QString(64, QLatin1Char('a'));
    const QString existing_salt = QString(512, QLatin1Char('b'));
    const QJsonObject payload{
        { "database",
          QJsonObject{ { "password_hash", existing_hash },
                       { "password_hash_salt", existing_salt } } }
    };

    RouterProfileEditDialog dialog(false, "host_config", "servers", payload, nullptr);

    QCheckBox* protect = dialog.findChild<QCheckBox*>(QStringLiteral("protect_settings"));
    auto* edit_new = dialog.findChild<PasswordEdit*>(QStringLiteral("editor_unlock_password"));
    auto* edit_repeat =
        dialog.findChild<PasswordEdit*>(QStringLiteral("editor_unlock_password_repeat"));
    ASSERT_NE(protect, nullptr);
    ASSERT_NE(edit_new, nullptr);
    ASSERT_NE(edit_repeat, nullptr);

    // Existing pair: checked, fields empty, payload keeps the pair untouched.
    EXPECT_TRUE(protect->isChecked());
    EXPECT_TRUE(edit_new->password().isEmpty());
    EXPECT_TRUE(edit_repeat->password().isEmpty());
    EXPECT_TRUE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    QJsonObject database = dialog.profilePayload().toObject().value("database").toObject();
    EXPECT_EQ(database.value("password_hash").toString(), existing_hash);
    EXPECT_EQ(database.value("password_hash_salt").toString(), existing_salt);

    // Uncheck: both keys empty - the protection comes off.
    protect->setChecked(false);
    database = dialog.profilePayload().toObject().value("database").toObject();
    EXPECT_TRUE(database.contains("password_hash"));
    EXPECT_TRUE(database.value("password_hash").toString().isEmpty());
    EXPECT_TRUE(database.value("password_hash_salt").toString().isEmpty());

    // Check again and enter a new password: mismatch is refused, matching is hashed.
    protect->setChecked(true);
    edit_new->setPassword(SecureString(QStringLiteral("UnlockPass1234")));
    edit_repeat->setPassword(SecureString(QStringLiteral("UnlockPass9999")));
    EXPECT_FALSE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    edit_repeat->setPassword(SecureString(QStringLiteral("UnlockPass1234")));
    EXPECT_TRUE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

    database = dialog.profilePayload().toObject().value("database").toObject();
    const QByteArray salt =
        QByteArray::fromHex(database.value("password_hash_salt").toString().toLatin1());
    const QByteArray hash =
        QByteArray::fromHex(database.value("password_hash").toString().toLatin1());
    ASSERT_EQ(salt.size(), 256);
    ASSERT_EQ(hash.size(), static_cast<int>(PasswordHash::kBytesSize));

    // Parity with the host: the same computation Database::setPassword/verifyPassword makes.
    EXPECT_EQ(PasswordHash::hash(PasswordHash::SCRYPT,
                                 SecureString("UnlockPass1234"), salt),
              hash);
    EXPECT_NE(database.value("password_hash").toString(), existing_hash);
}
