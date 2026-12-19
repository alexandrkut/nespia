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

#include "base/version_constants.h"

#include <gtest/gtest.h>

//--------------------------------------------------------------------------------------------------
// The version-mismatch protection compares the first segment only: a counterpart of a newer
// minor line of the same major may be talked to, another major may not - in either direction.
TEST(IsHostVersionCompatibleTest, SameMajorIsCompatibleWhateverTheMinorIs)
{
    const QVersionNumber client = QVersionNumber::fromString("3.8.3.1");

    // The case the client change exists for: a 3.8 client against a 3.9 host.
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber::fromString("3.9.1"), client));
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber::fromString("3.8.0"), client));
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber::fromString("3.0.0"), client));
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber::fromString("3.8.3.1"), client));

    // The case the host change exists for: a 3.9.3.1 host against a 3.9.1.1 client.
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber::fromString("3.9.3.1"),
                                        QVersionNumber::fromString("3.9.1.1")));
}

//--------------------------------------------------------------------------------------------------
TEST(IsHostVersionCompatibleTest, AnotherMajorIsRefusedInEitherDirection)
{
    const QVersionNumber client = QVersionNumber::fromString("3.8.3.1");

    EXPECT_FALSE(isHostVersionCompatible(QVersionNumber::fromString("2.7.0"), client));
    EXPECT_FALSE(isHostVersionCompatible(QVersionNumber::fromString("4.0.0"), client));
}

//--------------------------------------------------------------------------------------------------
// The comparison is by the first segment as a number, not by the strings: 10 is not 1, and a
// version with no segments at all has major zero on both sides.
TEST(IsHostVersionCompatibleTest, TheFirstSegmentIsComparedAsANumber)
{
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber(10, 0), QVersionNumber(10, 2)));
    EXPECT_FALSE(isHostVersionCompatible(QVersionNumber(10, 0), QVersionNumber(1, 0)));
    EXPECT_TRUE(isHostVersionCompatible(QVersionNumber(), QVersionNumber()));
}
