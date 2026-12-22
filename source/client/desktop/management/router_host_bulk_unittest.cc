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

#include "client/desktop/management/router_host_bulk.h"
#include "client/desktop/management/router_host_bulk_config_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>

#include <gtest/gtest.h>

#include "base/build_config.h"

//--------------------------------------------------------------------------------------------------
// The dry run of a full-config bulk tells two things apart, and runFullConfigBulk reads both:
// a host that refused the command - status "failed", a refusal the phase that writes may still
// get through - and the run the user stopped - wasCanceled(), a phase that does not start at
// all. Without a router session the runner refuses every host at once, which is the first of
// the two; the second is what cancel() leaves behind.
//
// The full decision lives in runFullConfigBulk, which needs a live router session and spins a
// modal progress dialog, so it is not reachable from a unit test - this pins the two signals
// it reads instead of them drifting apart.
TEST(RouterHostBulkRunnerTest, ARefusedHostAndAStoppedRunAreDifferentThings)
{
    const QList<RouterHostBulkTarget> targets = { { 1, QStringLiteral("one") },
                                                  { 2, QStringLiteral("two") } };
    const RouterHostBulkRunner::ParamsFn params = [](HostId) { return QJsonObject(); };

    RouterHostBulkRunner refused(targets, QStringLiteral("apply_full_config"), params, nullptr);
    refused.start();

    EXPECT_FALSE(refused.wasCanceled());
    ASSERT_EQ(refused.results().size(), 2);
    EXPECT_EQ(refused.results().at(0).status, QStringLiteral("failed"));

    RouterHostBulkRunner stopped(targets, QStringLiteral("apply_full_config"), params, nullptr);
    stopped.start();
    stopped.cancel();

    EXPECT_TRUE(stopped.wasCanceled());

    // A run that never started says nothing about a stop - the flag belongs to one run and
    // start() takes it down for the next.
    stopped.start();
    EXPECT_FALSE(stopped.wasCanceled());
}

//--------------------------------------------------------------------------------------------------
// The server preset combo mirrors the address field: picking a known server fills the field,
// "Custom server" leaves it as it is, and the "Server address" checkbox gates both of them. A
// fresh dialog holds an empty field - the built-in server - which reads as the nespia preset.
TEST(RouterHostBulkConfigDialogTest, TheServerPresetMirrorsTheAddressField)
{
    RouterHostBulkConfigDialog dialog(QStringLiteral("fleet"), 1);

    QComboBox* preset = dialog.findChild<QComboBox*>(QStringLiteral("preset_update_server"));
    QLineEdit* edit = dialog.findChild<QLineEdit*>(QStringLiteral("editor_update_server"));
    QCheckBox* check = dialog.findChild<QCheckBox*>(QStringLiteral("check_server"));
    ASSERT_TRUE(preset);
    ASSERT_TRUE(edit);
    ASSERT_TRUE(check);

    // A fresh dialog: the empty field reads as the nespia preset, and the unchecked checkbox
    // keeps both the field and the combo off.
    EXPECT_EQ(preset->currentIndex(), 0);
    EXPECT_TRUE(edit->text().isEmpty());
    EXPECT_FALSE(preset->isEnabled());
    EXPECT_FALSE(edit->isEnabled());

    check->setChecked(true);
    EXPECT_TRUE(preset->isEnabled());
    EXPECT_TRUE(edit->isEnabled());

    // Picking a known server fills the field with its URL.
    preset->setCurrentIndex(1);
    EXPECT_EQ(edit->text(), QString(kMirrorUpdateServer));
    preset->setCurrentIndex(0);
    EXPECT_EQ(edit->text(), QString(kUpdateServer));

    // "Custom server" leaves the field as it is.
    edit->setText(QStringLiteral("https://updates.example"));
    preset->setCurrentIndex(2);
    EXPECT_EQ(edit->text(), QStringLiteral("https://updates.example"));

    // A manual edit reads as "Custom server"; choosing a known server fills the field again,
    // even when the combo's index does not change (the user activates the same item).
    edit->setText(QStringLiteral("https://updates.example"));
    edit->textEdited(edit->text());
    EXPECT_EQ(preset->currentIndex(), 2);
    preset->activated(1);
    EXPECT_EQ(edit->text(), QString(kMirrorUpdateServer));

    // A known address with a trailing slash is still that known item.
    edit->setText(QString(kUpdateServer) + "/");
    edit->textEdited(edit->text());
    EXPECT_EQ(preset->currentIndex(), 0);
}
