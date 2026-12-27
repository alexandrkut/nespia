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

#ifndef BASE_VERSION_CONSTANTS_H
#define BASE_VERSION_CONSTANTS_H

#include <QVersionNumber>

extern const QVersionNumber kCurrentVersion;
extern const QVersionNumber kMinimumSupportedVersion;
extern const QVersionNumber kVersion_3_0_0;
extern const QVersionNumber kVersion_3_0_34;

// Returns the version as the three numbers that tell whether the programs of two builds are
// compatible with each other. The fourth number is the number of the build of the line of the
// versions, and it tells nothing about the compatibility: the builds of the same line of the
// versions work with each other.
QVersionNumber compatibilityVersion(const QVersionNumber& version);

// Whether two sides of a connection may talk to each other under the version-mismatch
// protection (on the client and the host, and between a client and a router): the first
// segment of the version must be the same on both sides. A counterpart of a newer minor line
// (3.9 for a 3.8 client, 3.9.1.1 client for a 3.9.3.1 host) is compatible, the remaining
// segments say nothing about the compatibility of the wire protocol the handshake already
// agreed on; another major line (2.x, 4.x) is not.
bool isHostVersionCompatible(const QVersionNumber& host_version,
                             const QVersionNumber& client_version);
extern const QVersionNumber kVersion_3_2_0;
extern const QVersionNumber kVersion_3_3_0;
extern const QVersionNumber kVersion_3_7_0;
extern const QVersionNumber kVersion_3_8_0;

#endif // BASE_VERSION_CONSTANTS_H
