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

#include "client/router/router_types.h"

#include <gtest/gtest.h>

//--------------------------------------------------------------------------------------------------
// The fourth number is the build of the line of the versions, and only the mod has one: the
// sources of an upstream release define no ASPIA_VERSION_BUILD, so theirs is three-segmented.
TEST(RouterTypesTest, FourSegmentVersionIsAModBuild)
{
    EXPECT_TRUE(isModHostVersion(QStringLiteral("3.8.3.1")));
    EXPECT_TRUE(isModHostVersion(QStringLiteral("3.2.2.5")));
}

//--------------------------------------------------------------------------------------------------
TEST(RouterTypesTest, ThreeSegmentVersionIsNotAModBuild)
{
    EXPECT_FALSE(isModHostVersion(QStringLiteral("3.8.3")));
    EXPECT_FALSE(isModHostVersion(QStringLiteral("3.7.1")));
}

//--------------------------------------------------------------------------------------------------
// The builds of the 3.1.x-3.7.1 line lost the fourth number in the packages but kept the mark of
// the mod in the version, so they are still recognised.
TEST(RouterTypesTest, LegacyMarkIsAModBuild)
{
    EXPECT_TRUE(isModHostVersion(QStringLiteral("3.5.2.1-mod")));
    EXPECT_TRUE(isModHostVersion(QStringLiteral("3.7.1.1-mod")));
}

//--------------------------------------------------------------------------------------------------
// A string that is not a version at all is not a mod build, four segments or not.
TEST(RouterTypesTest, GarbageIsNotAModBuild)
{
    EXPECT_FALSE(isModHostVersion(QString()));
    EXPECT_FALSE(isModHostVersion(QStringLiteral("not a version")));
    EXPECT_FALSE(isModHostVersion(QStringLiteral("a.b.c.d")));
    EXPECT_FALSE(isModHostVersion(QStringLiteral("3.8.3.")));
}
