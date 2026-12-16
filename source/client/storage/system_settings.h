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

#ifndef CLIENT_STORAGE_SYSTEM_SETTINGS_H
#define CLIENT_STORAGE_SYSTEM_SETTINGS_H

#include <QSettings>

// Machine-wide client settings. Readable by any user and writable only by administrators.
class SystemSettings
{
public:
    SystemSettings();
    ~SystemSettings();

    // Returns false when the settings did not reach the file.
    bool sync();

    // Whether the machine-wide file carries the key at all: the default a missing key falls
    // back to is not the same as a value somebody chose.
    bool containsCheckUpdates() const;
    bool containsUpdateChannel() const;

    bool isCheckUpdatesEnabled() const;
    void setCheckUpdatesEnabled(bool enable);

    QString updateServer() const;
    void setUpdateServer(const QString& server);

    QString updateChannel() const;
    void setUpdateChannel(const QString& channel);

    // One-time move of the update keys the per-user client.ini carried before they became
    // machine-wide: each key is copied over only when the machine-wide file does not carry it
    // yet, and the old keys are dropped from the user file either way - a second start sees
    // nothing to move and never overwrites a choice made in the new dialog. An empty
    // |user_file_path| names the real per-user file.
    static void importLegacyUpdateSettings(const QString& user_file_path = QString());

    // Points the settings at |file_path|; an empty path restores the real one. Tests only.
    static void setFilePathForTesting(const QString& file_path);

private:
    QSettings settings_;

    Q_DISABLE_COPY_MOVE(SystemSettings)
};

#endif // CLIENT_STORAGE_SYSTEM_SETTINGS_H
