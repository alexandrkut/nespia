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

#include "client/storage/system_settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include "base/build_config.h"
#include "base/logging.h"
#include "base/files/base_paths.h"

namespace {

const QString kCheckUpdatesParam = "update/check_updates";
const QString kUpdateServerParam = "update/address";
const QString kUpdateChannelParam = "update/channel";

// The keys of the per-user client.ini they moved out of, and the file itself.
const char kLegacyCheckUpdatesKey[] = "check_updates";
const char kLegacyUpdateChannelKey[] = "update_channel";

QString g_test_file_path;

//--------------------------------------------------------------------------------------------------
QString filePath()
{
    if (!g_test_file_path.isEmpty())
        return g_test_file_path;

#if defined(Q_OS_WINDOWS)
    // Only administrators can write next to the installed application.
    return QCoreApplication::applicationDirPath() + "/client.ini";
#else
    return BasePaths::appConfigDir() + "/client.ini";
#endif
}

} // namespace

//--------------------------------------------------------------------------------------------------
SystemSettings::SystemSettings()
    : settings_(filePath(), QSettings::IniFormat)
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
SystemSettings::~SystemSettings() = default;

//--------------------------------------------------------------------------------------------------
// static
void SystemSettings::setFilePathForTesting(const QString& file_path)
{
    g_test_file_path = file_path;
}

//--------------------------------------------------------------------------------------------------
// static
void SystemSettings::importLegacyUpdateSettings(const QString& user_file_path)
{
    const QString user_path = user_file_path.isEmpty()
        ? QSettings(QSettings::IniFormat, QSettings::UserScope, "aspia", "client").fileName()
        : user_file_path;

    QSettings user(user_path, QSettings::IniFormat);
    if (user.status() != QSettings::NoError)
        return;

    const bool has_check = user.contains(kLegacyCheckUpdatesKey);
    const bool has_channel = user.contains(kLegacyUpdateChannelKey);

    if (!has_check && !has_channel)
        return;

    SystemSettings settings;
    bool changed = false;

    if (has_check && !settings.containsCheckUpdates())
    {
        settings.setCheckUpdatesEnabled(user.value(kLegacyCheckUpdatesKey).toBool());
        changed = true;
    }

    if (has_channel && !settings.containsUpdateChannel())
    {
        const QString channel = user.value(kLegacyUpdateChannelKey).toString();
        if (!channel.isEmpty())
        {
            settings.setUpdateChannel(channel);
            changed = true;
        }
    }

    if (changed && !settings.sync())
        LOG(ERROR) << "Unable to move the update settings to the machine-wide file";

    // The old keys are dropped either way: the machine-wide file carries the value now (or the
    // user never wanted one), and a second start must not see them again.
    user.remove(kLegacyCheckUpdatesKey);
    user.remove(kLegacyUpdateChannelKey);
    user.sync();
}

//--------------------------------------------------------------------------------------------------
bool SystemSettings::containsCheckUpdates() const
{
    return settings_.contains(kCheckUpdatesParam);
}

//--------------------------------------------------------------------------------------------------
bool SystemSettings::sync()
{
    const QString file_path = settings_.fileName();

    if (!QDir().mkpath(QFileInfo(file_path).absolutePath()))
    {
        LOG(ERROR) << "Unable to create the directory for" << file_path;
        return false;
    }

    settings_.sync();
    if (settings_.status() != QSettings::NoError)
    {
        LOG(ERROR) << "Unable to write" << file_path;
        return false;
    }

    return true;
}

//--------------------------------------------------------------------------------------------------
bool SystemSettings::isCheckUpdatesEnabled() const
{
    return settings_.value(kCheckUpdatesParam, true).toBool();
}

//--------------------------------------------------------------------------------------------------
void SystemSettings::setCheckUpdatesEnabled(bool enable)
{
    settings_.setValue(kCheckUpdatesParam, enable);
}

//--------------------------------------------------------------------------------------------------
QString SystemSettings::updateServer() const
{
    return settings_.value(kUpdateServerParam).toString();
}

//--------------------------------------------------------------------------------------------------
void SystemSettings::setUpdateServer(const QString& server)
{
    settings_.setValue(kUpdateServerParam, server);
}

//--------------------------------------------------------------------------------------------------
QString SystemSettings::updateChannel() const
{
    QString channel = settings_.value(kUpdateChannelParam).toString();
    if (channel.isEmpty())
        channel = kStableUpdateChannel;
    return channel;
}

//--------------------------------------------------------------------------------------------------
void SystemSettings::setUpdateChannel(const QString& channel)
{
    settings_.setValue(kUpdateChannelParam, channel);
}

//--------------------------------------------------------------------------------------------------
bool SystemSettings::containsUpdateChannel() const
{
    return settings_.contains(kUpdateChannelParam);
}
