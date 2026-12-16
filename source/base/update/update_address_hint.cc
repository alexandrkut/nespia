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

#include <QFile>
#include <QStringList>

#include "base/build_config.h"
#include "base/logging.h"

//--------------------------------------------------------------------------------------------------
void ensureUpdateAddressHint(const QString& file_path, const QString& configured_address)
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
        return;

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

    lines.removeAll(primary_hint);
    lines.removeAll(mirror_hint);

    int insert_at = -1;
    bool in_update = false;

    for (int i = 0; i < lines.size(); ++i)
    {
        const QString trimmed = lines.at(i).trimmed();

        if (trimmed.startsWith(QLatin1Char('[')))
        {
            in_update = trimmed == QStringLiteral("[update]");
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

    if (!file.open(QFile::WriteOnly))
    {
        LOG(WARNING) << "Unable to write the update address hint to" << file_path << ":"
                     << file.errorString();
        return;
    }

    file.write(content.toUtf8());
}
