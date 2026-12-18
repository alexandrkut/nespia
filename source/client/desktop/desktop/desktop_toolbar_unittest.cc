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

#include "client/desktop/desktop/desktop_toolbar.h"

#include <QAction>
#include <QFile>
#include <QMenu>
#include <QSignalSpy>

#include <gtest/gtest.h>

#include "client/application.h"
#include "proto/desktop_control.h"

namespace {

// uic names the actions of a .ui file after their identifiers.
QAction* findAction(DesktopToolBar& toolbar, const char* object_name)
{
    return toolbar.findChild<QAction*>(object_name);
}

} // namespace

//--------------------------------------------------------------------------------------------------
class DesktopToolBarTest : public testing::Test
{
protected:
    void SetUp() override
    {
        // The client mode is a process-wide setting; every test starts from the regular client.
        Application::setQuickSupportMode(false);
    }

    void TearDown() override
    {
        Application::setQuickSupportMode(false);
    }
};

//--------------------------------------------------------------------------------------------------
// The regular client shows the audio toggle on the toolbar; switching it emits sig_audioChanged,
// which the desktop window turns into a live config update for the host.
TEST_F(DesktopToolBarTest, RegularModeToggleEmitsSigAudioChanged)
{
    DesktopToolBar toolbar(nullptr);

    QAction* action = findAction(toolbar, "action_audio");
    ASSERT_NE(action, nullptr);
    EXPECT_TRUE(action->isCheckable());
    EXPECT_TRUE(action->isVisible());

    // The icon states of the button reference resources registered in common.qrc.
    EXPECT_TRUE(QFile::exists(":/img/material/volume_up.svg"));
    EXPECT_TRUE(QFile::exists(":/img/material/volume_off.svg"));

    QSignalSpy spy(&toolbar, &DesktopToolBar::sig_audioChanged);
    ASSERT_TRUE(spy.isValid());

    action->setChecked(true);
    ASSERT_EQ(spy.count(), 1);
    EXPECT_TRUE(spy.at(0).at(0).toBool());

    action->setChecked(false);
    ASSERT_EQ(spy.count(), 2);
    EXPECT_FALSE(spy.at(1).at(0).toBool());
}

//--------------------------------------------------------------------------------------------------
// A config reload (session start, profile change) syncs the check without echoing back as a
// user toggle.
TEST_F(DesktopToolBarTest, SetSessionSettingsSyncsCheckWithoutEmitting)
{
    DesktopToolBar toolbar(nullptr);

    QAction* action = findAction(toolbar, "action_audio");
    ASSERT_NE(action, nullptr);

    QSignalSpy spy(&toolbar, &DesktopToolBar::sig_audioChanged);
    ASSERT_TRUE(spy.isValid());

    proto::control::Config config;

    config.set_audio(true);
    toolbar.setSessionSettings(config);
    EXPECT_TRUE(action->isChecked());
    EXPECT_EQ(spy.count(), 0);

    config.set_audio(false);
    toolbar.setSessionSettings(config);
    EXPECT_FALSE(action->isChecked());
    EXPECT_EQ(spy.count(), 0);
}

//--------------------------------------------------------------------------------------------------
// Quick Support keeps the switch in the "Session settings" menu: the toolbar button is hidden,
// the menu item is created, and a config reload syncs both without emitting.
TEST_F(DesktopToolBarTest, QuickSupportHidesButtonAndSyncsTheMenuItem)
{
    Application::setQuickSupportMode(true);

    DesktopToolBar toolbar(nullptr);

    QAction* button = findAction(toolbar, "action_audio");
    ASSERT_NE(button, nullptr);
    EXPECT_FALSE(button->isVisible());

    QAction* menu_action = findAction(toolbar, "action_menu");
    ASSERT_NE(menu_action, nullptr);
    QMenu* menu = menu_action->menu();
    ASSERT_NE(menu, nullptr);

    QList<QAction*> audio_items;
    const QList<QAction*> all_actions = menu->findChildren<QAction*>();
    for (QAction* item : all_actions)
    {
        if (item->isCheckable() && item->text() == QStringLiteral("Audio"))
            audio_items.append(item);
    }
    ASSERT_EQ(audio_items.size(), 1);

    QSignalSpy spy(&toolbar, &DesktopToolBar::sig_audioChanged);
    ASSERT_TRUE(spy.isValid());

    proto::control::Config config;
    config.set_audio(true);
    toolbar.setSessionSettings(config);

    EXPECT_TRUE(button->isChecked());
    EXPECT_TRUE(audio_items.first()->isChecked());
    EXPECT_EQ(spy.count(), 0);
}