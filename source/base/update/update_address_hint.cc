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

#include "base/update/update_address_hint.h"

#include <QDir>
#include <QFile>
#include <QStringList>

#include <algorithm>
#include <cstdio>

#if defined(Q_OS_WINDOWS)
#include <qt_windows.h>
#endif

#include "base/build_config.h"
#include "base/logging.h"

namespace {

//--------------------------------------------------------------------------------------------------
// Moves |from| over |to|, replacing it: the config must never be without a copy of itself for
// longer than the rename takes. QFile::rename refuses to overwrite, so the platforms go their
// own way - MoveFileEx replaces on Windows, POSIX rename replaces atomically.
bool replaceFile(const QString& from, const QString& to)
{
#if defined(Q_OS_WINDOWS)
    return MoveFileExW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(from).utf16()),
                       reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(to).utf16()),
                       MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return ::rename(QFile::encodeName(from).constData(),
                    QFile::encodeName(to).constData()) == 0;
#endif
}

} // namespace

//--------------------------------------------------------------------------------------------------
bool ensureUpdateAddressHint(const QString& file_path, const QString& configured_address)
{
    const auto strip_slashes = [](QString value)
    {
        while (value.endsWith('/'))
            value.chop(1);
        return value;
    };

    const QString primary_hint = QStringLiteral("; primary: %1").arg(QString(kUpdateServer));
    const QString mirror_hint = QStringLiteral("; mirror: %1").arg(QString(kMirrorUpdateServer));

    // Which hints the file carries: an empty address names both servers (nothing is
    // configured yet, so both are worth showing), the mirror itself names only the primary
    // one, and any other configured address names the mirror.
    QStringList hints;
    if (strip_slashes(configured_address).isEmpty())
        hints = { primary_hint, mirror_hint };
    else if (strip_slashes(configured_address) == strip_slashes(QString(kMirrorUpdateServer)))
        hints = { primary_hint };
    else
        hints = { mirror_hint };

    // Binary on both sides, with the '\n' joins below written out as they are: a text-mode
    // rewrite would translate the endings of a file IniFile wrote with its own, and the hint
    // would land a carriage return away from the line it belongs to.
    QFile file(file_path);
    if (!file.open(QFile::ReadOnly))
        return true; // nothing read, nothing to place - the config is not ours to touch here

    QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    file.close();

    for (QString& line : lines)
    {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
    }

    // Blank lines carry nothing in an ini file (IniFile itself rewrites the file without
    // keeping them), so they go: the hint then stands immediately before the address line.
    lines.removeAll(QString());

    // The hint lines are removed by their prefix, not by their exact text: a configuration
    // synced by an older build carries the hint of that build's server pair. Removing the
    // current pair alone would keep those old lines and leave two sets of hints behind.
    const auto is_hint_line = [](const QString& line)
    {
        const QString trimmed = line.trimmed();
        return trimmed.startsWith(QLatin1String("; primary:")) ||
               trimmed.startsWith(QLatin1String("; mirror:"));
    };
    lines.erase(std::remove_if(lines.begin(), lines.end(), is_hint_line), lines.end());

    int insert_at = -1;
    bool in_update = false;

    for (int i = 0; i < lines.size(); ++i)
    {
        const QString trimmed = lines.at(i).trimmed();

        if (trimmed.startsWith(QLatin1Char('[')))
        {
            in_update = trimmed == QStringLiteral("[update]");

            // An empty [update] section - one that ends the file, or one followed by another
            // section - is a place for the hint too: without this the loop would leave
            // insert_at at -1 and append a second [update] section below the first.
            if (in_update && insert_at < 0)
                insert_at = i + 1;
            continue;
        }

        if (!in_update)
            continue;

        const int equal = trimmed.indexOf(QLatin1Char('='));
        if (equal > 0 && trimmed.left(equal).trimmed() == QStringLiteral("address"))
        {
            insert_at = i;
            break;
        }

        if (insert_at < 0)
            insert_at = i + 1;
    }

    if (insert_at < 0)
    {
        // No [update] section in the file at all: the hint rides with a fresh one.
        while (!lines.isEmpty() && lines.last().isEmpty())
            lines.removeLast();

        lines.append(QStringLiteral("[update]"));
        lines.append(hints);
        lines.append(QStringLiteral("address=") + configured_address);
        insert_at = lines.size();
    }
    else
    {
        for (int i = hints.size() - 1; i >= 0; --i)
            lines.insert(insert_at, hints.at(i));
    }

    QString content = lines.join(QLatin1Char('\n'));
    if (!content.endsWith(QLatin1Char('\n')))
        content += QLatin1Char('\n');

    // Written beside the config and moved over it: open(WriteOnly) on the config itself would
    // truncate it before the first byte is there, and a crash mid-write would leave the
    // configuration of the router or the relay half a file. The temp file carries the whole
    // new content before anything of the old one is replaced; any failure leaves the original
    // exactly as it was and takes the temp away.
    const QString temp_path = file_path + QLatin1String(".tmp");

    {
        QFile out(temp_path);
        if (!out.open(QFile::WriteOnly | QFile::Truncate))
        {
            LOG(WARNING) << "Unable to write the update address hint to" << temp_path << ":"
                         << out.errorString();
            return false;
        }

        const QByteArray bytes = content.toUtf8();
        const bool written = out.write(bytes) == bytes.size() && out.flush();
        const QFileDevice::FileError error = out.error();
        const QString error_text = out.errorString();
        out.close();

        if (!written || error != QFileDevice::NoError)
        {
            LOG(WARNING) << "Unable to write the update address hint to" << temp_path << ":"
                         << (error != QFileDevice::NoError
                                 ? error_text
                                 : QStringLiteral("a short write"));
            QFile::remove(temp_path);
            return false;
        }
    }

    if (!replaceFile(temp_path, file_path))
    {
        LOG(WARNING) << "Unable to move the update address hint into" << file_path;
        QFile::remove(temp_path);
        return false;
    }

    return true;
}
