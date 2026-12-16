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

#ifndef BASE_UPDATE_UPDATE_ADDRESS_HINT_H
#define BASE_UPDATE_UPDATE_ADDRESS_HINT_H

#include <QString>

// The hint next to the [update] address of a configuration file, naming the other update
// server: both servers when no address is configured, only the primary one when the mirror
// itself is configured, and only the mirror for any other configured address. IniFile does
// not keep comments across a rewrite, so the hint is maintained in the file text itself after
// each sync: the lines of either hint are taken out and the current ones are put back
// immediately before the address line, which makes repeated syncs leave exactly the current
// hint set in place. The text is English only, by design - it is a comment in a configuration
// file, not an interface string.
//
// The new content is written to a file beside the config and moved over it, so a failure
// (full disk, permissions) leaves the original untouched; false is returned for such a
// failure, true when the hint stands (or there was nothing to place).
bool ensureUpdateAddressHint(const QString& file_path, const QString& configured_address);

#endif // BASE_UPDATE_UPDATE_ADDRESS_HINT_H
