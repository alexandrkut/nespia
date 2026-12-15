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

#include "host/user_message_filter.h"

#include <gtest/gtest.h>

#include "proto/desktop_channel.h"

//--------------------------------------------------------------------------------------------------
// The suppression predicate of the user channel: only a quiet client's recording state is
// dropped - started or stopped alike, because the channel carries nothing but that state.
TEST(UserMessageFilterTest, QuietClientRecordingIsSuppressed)
{
    EXPECT_TRUE(shouldSuppressUserMessage(true, proto::desktop::CHANNEL_ID_USER));
}

//--------------------------------------------------------------------------------------------------
TEST(UserMessageFilterTest, LoudClientAndOtherChannelsAreForwarded)
{
    EXPECT_FALSE(shouldSuppressUserMessage(false, proto::desktop::CHANNEL_ID_USER));
    EXPECT_FALSE(shouldSuppressUserMessage(true, proto::desktop::CHANNEL_ID_CLIPBOARD));
    EXPECT_FALSE(shouldSuppressUserMessage(true, proto::desktop::CHANNEL_ID_SCREEN));
    EXPECT_FALSE(shouldSuppressUserMessage(false, proto::desktop::CHANNEL_ID_CLIPBOARD));
}
