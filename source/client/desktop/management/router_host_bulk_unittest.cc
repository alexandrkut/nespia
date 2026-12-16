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

#include "client/desktop/management/router_host_bulk.h"

#include <gtest/gtest.h>

//--------------------------------------------------------------------------------------------------
// The dry run of a full-config bulk tells two things apart, and runFullConfigBulk reads both:
// a host that refused the command - status "failed", a refusal the phase that writes may still
// get through - and the run the user stopped - wasCanceled(), a phase that does not start at
// all. Without a router session the runner refuses every host at once, which is the first of
// the two; the second is what cancel() leaves behind.
//
// The full decision lives in runFullConfigBulk, which needs a live router session and spins a
// modal progress dialog, so it is not reachable from a unit test - this pins the two signals
// it reads instead of them drifting apart.
TEST(RouterHostBulkRunnerTest, ARefusedHostAndAStoppedRunAreDifferentThings)
{
    const QList<RouterHostBulkTarget> targets = { { 1, QStringLiteral("one") },
                                                  { 2, QStringLiteral("two") } };
    const RouterHostBulkRunner::ParamsFn params = [](HostId) { return QJsonObject(); };

    RouterHostBulkRunner refused(targets, QStringLiteral("apply_full_config"), params, nullptr);
    refused.start();

    EXPECT_FALSE(refused.wasCanceled());
    ASSERT_EQ(refused.results().size(), 2);
    EXPECT_EQ(refused.results().at(0).status, QStringLiteral("failed"));

    RouterHostBulkRunner stopped(targets, QStringLiteral("apply_full_config"), params, nullptr);
    stopped.start();
    stopped.cancel();

    EXPECT_TRUE(stopped.wasCanceled());

    // A run that never started says nothing about a stop - the flag belongs to one run and
    // start() takes it down for the next.
    stopped.start();
    EXPECT_FALSE(stopped.wasCanceled());
}
