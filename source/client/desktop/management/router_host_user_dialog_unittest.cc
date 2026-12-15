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

#include "client/desktop/management/router_host_user_dialog.h"

#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>

#include <gtest/gtest.h>

#include "base/crypto/secure_string.h"
#include "base/peer/user.h"
#include "client/desktop/management/router_profile_params.h"
#include "proto/peer.h"

class RouterHostUserDialogTestPeer
{
public:
    static QComboBox* sourceBox(RouterHostUserDialog& dialog) { return dialog.combo_source_; }
    static QComboBox* profileBox(RouterHostUserDialog& dialog) { return dialog.combo_profile_; }
    static void setUserName(RouterHostUserDialog& dialog, const QString& name)
    {
        dialog.edit_username_->setText(name);
    }
    static int checkName(RouterHostUserDialog& dialog)
    {
        return static_cast<int>(dialog.checkUserName());
    }
    static const int kNone = static_cast<int>(RouterHostUserDialog::NameIssue::NONE);
    static const int kInvalid = static_cast<int>(RouterHostUserDialog::NameIssue::INVALID);
    static const int kDuplicateHere =
        static_cast<int>(RouterHostUserDialog::NameIssue::DUPLICATE_HERE);
    static const int kTakenElsewhere =
        static_cast<int>(RouterHostUserDialog::NameIssue::TAKEN_ELSEWHERE);
};

namespace {

//--------------------------------------------------------------------------------------------------
// The profiles the bulk dialog offers, in the shape RouterProfileParams::profilesOfKind gives
// them: a credentials profile first, a host_config one second.
QJsonArray profileSources()
{
    const User user = User::create("alice", SecureString("Password1234!"));

    QJsonObject entry;
    entry.insert("name", user.name);
    entry.insert("group", user.group);
    entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
    entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
    entry.insert("sessions", 63);
    entry.insert("flags", User::ENABLED);

    QJsonArray users;
    users.append(entry);

    QJsonObject credentials;
    credentials.insert("id", "7");
    credentials.insert("name", "office");
    credentials.insert("version", 3);
    credentials.insert("payload", users);

    QJsonObject config;
    config.insert("id", "8");
    config.insert("name", "servers");
    config.insert("version", 1);
    config.insert("payload", QJsonObject{ { "system", QJsonObject() } });

    QJsonArray sources;
    sources.append(credentials);
    sources.append(config);
    return sources;
}

} // namespace

//--------------------------------------------------------------------------------------------------
// Without profiles to offer the dialog leaves the source out entirely: no source box, no profile
// box, and the answers about a profile all say "there is none" - which is what keeps the callers
// in the mode they had.
TEST(RouterHostUserDialogTest, WithoutProfilesTheSourceIsNotBuilt)
{
    RouterHostUserDialog dialog(0, QString(), proto::peer::SESSION_TYPE_ALL, User::ENABLED,
                                QStringList(), QJsonArray(), nullptr);

    EXPECT_EQ(RouterHostUserDialogTestPeer::sourceBox(dialog), nullptr);
    EXPECT_EQ(RouterHostUserDialogTestPeer::profileBox(dialog), nullptr);
    EXPECT_FALSE(dialog.fromProfile());
    EXPECT_TRUE(dialog.profileId().isEmpty());
    EXPECT_EQ(dialog.profileVersion(), 0);
    EXPECT_FALSE(dialog.profilePayload().isObject());
}

//--------------------------------------------------------------------------------------------------
// With profiles to offer the dialog starts in the manual mode, and the profile it answers with
// is the one of the box: id, version (the base version an edit is built on) and payload.
TEST(RouterHostUserDialogTest, TheChosenProfileIsWhatTheDialogAnswersWith)
{
    RouterHostUserDialog dialog(0, QString(), proto::peer::SESSION_TYPE_ALL, User::ENABLED,
                                QStringList(), profileSources(), nullptr);

    QComboBox* source = RouterHostUserDialogTestPeer::sourceBox(dialog);
    QComboBox* profile = RouterHostUserDialogTestPeer::profileBox(dialog);
    ASSERT_NE(source, nullptr);
    ASSERT_NE(profile, nullptr);
    ASSERT_EQ(profile->count(), 2);

    // The dialog opens in the manual mode: nothing is written anywhere before the source is
    // switched.
    EXPECT_EQ(source->currentIndex(), 0);
    EXPECT_FALSE(dialog.fromProfile());

    source->setCurrentIndex(1);
    EXPECT_TRUE(dialog.fromProfile());
    EXPECT_EQ(dialog.profileId(), "7");
    EXPECT_EQ(dialog.profileVersion(), 3);
    EXPECT_TRUE(dialog.profilePayload().isArray());

    // The second profile of the list is the second in the box.
    profile->setCurrentIndex(1);
    EXPECT_EQ(dialog.profileId(), "8");
    EXPECT_EQ(dialog.profileVersion(), 1);
    EXPECT_TRUE(dialog.profilePayload().isObject());

    // Back to the manual mode: the answers say "no profile" again.
    source->setCurrentIndex(0);
    EXPECT_FALSE(dialog.fromProfile());
    EXPECT_TRUE(dialog.profileId().isEmpty());
    EXPECT_EQ(dialog.profileVersion(), 0);
}

//--------------------------------------------------------------------------------------------------
// The early user-name check of the add-user dialog: a name the current list already holds and
// a name another credentials profile holds are refused at the name check - in that order -
// before any password is even looked at.
TEST(RouterHostUserDialogTest, EarlyNameCheckCatchesDuplicatesAndTakenNames)
{
    using Issue = RouterHostUserDialogTestPeer;

    RouterHostUserDialog dialog(0, QString(), proto::peer::SESSION_TYPE_ALL, User::ENABLED,
                                QStringList{ "bob" }, QJsonArray(), nullptr,
                                QHash<QString, QString>{ { "alice", "office" } });

    RouterHostUserDialogTestPeer::setUserName(dialog, "Alice");
    EXPECT_EQ(RouterHostUserDialogTestPeer::checkName(dialog), Issue::kTakenElsewhere);

    RouterHostUserDialogTestPeer::setUserName(dialog, "BOB");
    EXPECT_EQ(RouterHostUserDialogTestPeer::checkName(dialog), Issue::kDuplicateHere);

    RouterHostUserDialogTestPeer::setUserName(dialog, "12345");
    EXPECT_EQ(RouterHostUserDialogTestPeer::checkName(dialog), Issue::kInvalid);

    RouterHostUserDialogTestPeer::setUserName(dialog, "carol");
    EXPECT_EQ(RouterHostUserDialogTestPeer::checkName(dialog), Issue::kNone);

    // Editing an existing user under its own name is not a duplicate of itself.
    RouterHostUserDialog editing(5, "bob", proto::peer::SESSION_TYPE_ALL, User::ENABLED,
                                 QStringList{ "bob", "alice" }, QJsonArray(), nullptr,
                                 QHash<QString, QString>{ { "alice", "office" } });

    RouterHostUserDialogTestPeer::setUserName(editing, "bob");
    EXPECT_EQ(RouterHostUserDialogTestPeer::checkName(editing), Issue::kNone);

    RouterHostUserDialogTestPeer::setUserName(editing, "alice");
    EXPECT_EQ(RouterHostUserDialogTestPeer::checkName(editing), Issue::kDuplicateHere);
}
