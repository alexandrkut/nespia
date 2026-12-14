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

#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QPlainTextEdit>

#include <gtest/gtest.h>

#include "base/crypto/secure_string.h"
#include "base/peer/user.h"
#include "client/desktop/management/router_profile_params.h"

class RouterProfileEditDialogTestPeer
{
public:
    static QComboBox* kindBox(RouterProfileEditDialog& dialog) { return dialog.combo_kind_; }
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
    EXPECT_TRUE(RouterProfileEditDialogTestPeer::configIsValid(dialog));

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
