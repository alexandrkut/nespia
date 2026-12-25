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

#include "router/settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include "base/build_config.h"
#include "base/crypto/secure_byte_array.h"
#include "base/update/update_address_hint.h"
#include "proto/router.h"

class RouterSettingsTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());
        file_path_ = temp_dir_.path() + "/router.conf";
        qputenv("ASPIA_ROUTER_CONFIG_FILE", file_path_.toLocal8Bit());
    }

    void TearDown() override
    {
        qunsetenv("ASPIA_ROUTER_CONFIG_FILE");
    }

    void writeConfig(const QByteArray& content)
    {
        QFile file(file_path_);
        ASSERT_TRUE(file.open(QFile::WriteOnly));
        ASSERT_EQ(file.write(content), content.size());
    }

    QByteArray readConfig() const
    {
        QFile file(file_path_);
        if (!file.open(QFile::ReadOnly))
            return QByteArray();

        return file.readAll();
    }

    // The keys the file mentions, as "section/key", sorted the way IniFile writes them. Sections
    // and keys are written in alphabetical order, so a complete file reads back in one order.
    static QStringList keysOf(const QByteArray& content)
    {
        QStringList result;
        QString section;

        for (const QByteArray& raw_line : content.split('\n'))
        {
            const QString line = QString::fromUtf8(raw_line).trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char(';')) ||
                line.startsWith(QLatin1Char('#')))
            {
                continue;
            }

            if (line.startsWith(QLatin1Char('[')))
            {
                section = line.mid(1, line.indexOf(QLatin1Char(']')) - 1);
                continue;
            }

            const int position = line.indexOf(QLatin1Char('='));
            if (position > 0)
                result.append(section + QLatin1Char('/') + line.left(position));
        }

        result.sort();
        return result;
    }

    QTemporaryDir temp_dir_;
    QString file_path_;
};

//--------------------------------------------------------------------------------------------------
// A configuration written before the access log existed keeps the entries for the default period.
TEST_F(RouterSettingsTest, AccessLogDaysDefaultToFortyFive)
{
    EXPECT_EQ(Settings().accessLogDays(), 45);
}

//--------------------------------------------------------------------------------------------------
// The profile editor is on unless the configuration says otherwise.
TEST_F(RouterSettingsTest, ProfileEditingIsEnabledByDefaultAndReadsBack)
{
    EXPECT_TRUE(Settings().isProfileEditingEnabled());

    {
        Settings settings;
        settings.setProfileEditingEnabled(false);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_FALSE(Settings().isProfileEditingEnabled());
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, AccessLogDaysReadBack)
{
    {
        Settings settings;
        settings.setAccessLogDays(30);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().accessLogDays(), 30);
}

//--------------------------------------------------------------------------------------------------
// --create-config writes the key with its default, so an administrator finds it in the file.
TEST_F(RouterSettingsTest, ResetWritesTheDefaultAccessLogDays)
{
    {
        Settings settings;
        settings.setAccessLogDays(30);
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().accessLogDays(), 45);

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QFile::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("access_log_days"));
}

//--------------------------------------------------------------------------------------------------
// A wrong number in the file does not stop the router. It is taken as the nearest bound of the range.
TEST_F(RouterSettingsTest, AccessLogDaysOutOfRangeAreClamped)
{
    const struct { const char* value; int days; } kCases[] = {
        { "0", 1 },
        { "-5", 1 },
        { "1", 1 },
        { "365", 365 },
        { "366", 365 },
        { "100000", 365 }
    };

    for (const auto& test_case : kCases)
    {
        writeConfig(QByteArray("[router]\naccess_log_days=") + test_case.value + "\n");
        EXPECT_EQ(Settings().accessLogDays(), test_case.days) << test_case.value;
    }
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, AccessLogDaysThatAreNotANumberAreTheDefault)
{
    writeConfig("[router]\naccess_log_days=abc\n");
    EXPECT_EQ(Settings().accessLogDays(), 45);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, DeviceTokenDaysDefaultToFourteen)
{
    EXPECT_EQ(Settings().deviceTokenDays(), 14);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, DeviceTokenDaysReadBack)
{
    {
        Settings settings;
        settings.setDeviceTokenDays(30);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().deviceTokenDays(), 30);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, ResetWritesTheDefaultDeviceTokenDays)
{
    {
        Settings settings;
        settings.setDeviceTokenDays(30);
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().deviceTokenDays(), 14);

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QFile::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("device_token_days"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, DeviceTokenDaysOutOfRangeAreClamped)
{
    const struct { const char* value; int days; } kCases[] = {
        { "0", 1 },
        { "-5", 1 },
        { "1", 1 },
        { "365", 365 },
        { "366", 365 },
        { "100000", 365 }
    };

    for (const auto& test_case : kCases)
    {
        writeConfig(QByteArray("[router]\ndevice_token_days=") + test_case.value + "\n");
        EXPECT_EQ(Settings().deviceTokenDays(), test_case.days) << test_case.value;
    }
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, DeviceTokenDaysThatAreNotANumberAreTheDefault)
{
    writeConfig("[router]\ndevice_token_days=abc\n");
    EXPECT_EQ(Settings().deviceTokenDays(), 14);
}

//--------------------------------------------------------------------------------------------------
// A configuration written before the key existed checks for updates once a day.
TEST_F(RouterSettingsTest, UpdateMirrorCheckIntervalDefaultsToADay)
{
    EXPECT_EQ(Settings().updateMirrorCheckIntervalHours(), 24);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorCheckIntervalReadBack)
{
    {
        Settings settings;
        settings.setUpdateMirrorCheckIntervalHours(6);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().updateMirrorCheckIntervalHours(), 6);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, ResetWritesTheDefaultUpdateMirrorCheckInterval)
{
    {
        Settings settings;
        settings.setUpdateMirrorCheckIntervalHours(6);
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().updateMirrorCheckIntervalHours(), 24);

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QFile::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("check_interval_hours"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorCheckIntervalOutOfRangeIsClamped)
{
    const struct { const char* value; int hours; } kCases[] = {
        { "0", 1 },
        { "-5", 1 },
        { "1", 1 },
        { "24", 24 },
        { "25", 24 },
        { "100000", 24 }
    };

    for (const auto& test_case : kCases)
    {
        writeConfig(QByteArray("[update_mirror]\ncheck_interval_hours=") + test_case.value + "\n");
        EXPECT_EQ(Settings().updateMirrorCheckIntervalHours(), test_case.hours) << test_case.value;
    }
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorCheckIntervalThatIsNotANumberIsTheDefault)
{
    writeConfig("[update_mirror]\ncheck_interval_hours=abc\n");
    EXPECT_EQ(Settings().updateMirrorCheckIntervalHours(), 24);
}

//--------------------------------------------------------------------------------------------------
// A configuration written before the key existed mirrors the stable updates only.
TEST_F(RouterSettingsTest, UpdateMirrorLeastStableChannelDefaultsToStable)
{
    EXPECT_EQ(Settings().updateMirrorLeastStableChannel(), "stable");
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorLeastStableChannelReadBack)
{
    for (const char* channel : { "stable", "beta", "alpha" })
    {
        {
            Settings settings;
            settings.setUpdateMirrorLeastStableChannel(channel);
            ASSERT_TRUE(settings.sync());
        }

        EXPECT_EQ(Settings().updateMirrorLeastStableChannel(), channel);
    }
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, ResetWritesTheDefaultUpdateMirrorLeastStableChannel)
{
    {
        Settings settings;
        settings.setUpdateMirrorLeastStableChannel("alpha");
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().updateMirrorLeastStableChannel(), "stable");

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QFile::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("least_stable_channel=stable"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UnknownUpdateMirrorLeastStableChannelIsTheDefault)
{
    for (const char* channel : { "", "nightly", "Beta" })
    {
        writeConfig(QByteArray("[update_mirror]\nleast_stable_channel=") + channel + "\n");
        EXPECT_EQ(Settings().updateMirrorLeastStableChannel(), "stable") << channel;
    }
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorMaxConcurrentUpdatesDefaultToThree)
{
    EXPECT_EQ(Settings().updateMirrorMaxConcurrentUpdates(), 3);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorMaxConcurrentUpdatesReadBack)
{
    {
        Settings settings;
        settings.setUpdateMirrorMaxConcurrentUpdates(5);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().updateMirrorMaxConcurrentUpdates(), 5);
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, ResetWritesTheDefaultUpdateMirrorMaxConcurrentUpdates)
{
    {
        Settings settings;
        settings.setUpdateMirrorMaxConcurrentUpdates(10);
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().updateMirrorMaxConcurrentUpdates(), 3);

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QFile::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("max_concurrent_updates=3"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateMirrorMaxConcurrentUpdatesOutOfRangeAreClamped)
{
    const struct { int written; int count; } kCases[] = {
        { 0, 1 },
        { -5, 1 },
        { 1, 1 },
        { 10, 10 },
        { 11, 10 },
        { 100000, 10 }
    };

    for (const auto& test_case : kCases)
    {
        {
            Settings settings;
            settings.setUpdateMirrorMaxConcurrentUpdates(test_case.written);
            ASSERT_TRUE(settings.sync());
        }

        EXPECT_EQ(Settings().updateMirrorMaxConcurrentUpdates(), test_case.count) << test_case.written;
    }
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, InstanceKeepsWhatLoadRead)
{
    {
        Settings settings;
        settings.setAccessLogDays(30);
        ASSERT_TRUE(settings.sync());
    }

    Settings::load();
    EXPECT_EQ(Settings::instance().accessLogDays(), 30);

    {
        Settings settings;
        settings.setAccessLogDays(60);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings::instance().accessLogDays(), 30);

    Settings::load();
    EXPECT_EQ(Settings::instance().accessLogDays(), 60);
}

//--------------------------------------------------------------------------------------------------
// --create-config writes the section with an empty server, so the emails stay off until an
// administrator fills it in.
TEST_F(RouterSettingsTest, ResetWritesTheSmtpDefaults)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    Settings settings;
    EXPECT_TRUE(settings.smtpServer().isEmpty());
    EXPECT_EQ(settings.smtpPort(), 587);
    EXPECT_EQ(settings.smtpSecurity(), Settings::SmtpSecurity::STARTTLS);

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QFile::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("[smtp]"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, SmtpSecurityReadBack)
{
    const struct { const char* value; Settings::SmtpSecurity security; } kCases[] = {
        { "none", Settings::SmtpSecurity::NONE },
        { "starttls", Settings::SmtpSecurity::STARTTLS },
        { "tls", Settings::SmtpSecurity::TLS },
        { "ssl", Settings::SmtpSecurity::STARTTLS },
        { "", Settings::SmtpSecurity::STARTTLS }
    };

    for (const auto& test_case : kCases)
    {
        writeConfig(QByteArray("[smtp]\nsecurity=") + test_case.value + "\n");
        EXPECT_EQ(Settings().smtpSecurity(), test_case.security) << test_case.value;
    }
}

//--------------------------------------------------------------------------------------------------
// The three switches are independent: switching one role off must not carry the other two with it.
TEST_F(RouterSettingsTest, TwoFactorRolesAreSwitchedOffOneByOne)
{
    writeConfig("[router]\ntwo_factor_manager=false\n");

    const Settings settings;

    EXPECT_TRUE(settings.isTwoFactorForAdminEnabled());
    EXPECT_FALSE(settings.isTwoFactorForManagerEnabled());
    EXPECT_TRUE(settings.isTwoFactorForOperatorEnabled());

    writeConfig("[router]\ntwo_factor_admin=false\ntwo_factor_operator=false\n");

    const Settings second;

    EXPECT_FALSE(second.isTwoFactorForAdminEnabled());
    EXPECT_TRUE(second.isTwoFactorForManagerEnabled());
    EXPECT_FALSE(second.isTwoFactorForOperatorEnabled());
}

//--------------------------------------------------------------------------------------------------
// Both the hand written spelling and the 1/0 the ini writer produces have to mean the same thing.
TEST_F(RouterSettingsTest, TwoFactorValuesAreReadInBothSpellings)
{
    writeConfig("[router]\ntwo_factor_admin=true\ntwo_factor_manager=0\n"
                "two_factor_operator=false\n");

    const Settings settings;

    EXPECT_TRUE(settings.isTwoFactorForAdminEnabled());
    EXPECT_FALSE(settings.isTwoFactorForManagerEnabled());
    EXPECT_FALSE(settings.isTwoFactorForOperatorEnabled());
}

//--------------------------------------------------------------------------------------------------
// A value that is neither true nor false is not a request to let anybody in.
TEST_F(RouterSettingsTest, UnreadableTwoFactorValueKeepsTheRoleProtected)
{
    writeConfig("[router]\ntwo_factor_admin=yes\ntwo_factor_manager=\ntwo_factor_operator=2\n");

    const Settings settings;

    EXPECT_TRUE(settings.isTwoFactorForAdminEnabled());
    EXPECT_TRUE(settings.isTwoFactorForManagerEnabled());
    EXPECT_TRUE(settings.isTwoFactorForOperatorEnabled());
}

//--------------------------------------------------------------------------------------------------
// The role a session opens as is the value the switch is looked up by.
TEST_F(RouterSettingsTest, TheSessionRoleDecidesTheTwoFactorValue)
{
    writeConfig("[router]\ntwo_factor_operator=false\n");

    const Settings settings;

    EXPECT_TRUE(settings.isTwoFactorEnabledFor(proto::router::SESSION_TYPE_ADMIN));
    EXPECT_TRUE(settings.isTwoFactorEnabledFor(proto::router::SESSION_TYPE_MANAGER));
    EXPECT_FALSE(settings.isTwoFactorEnabledFor(proto::router::SESSION_TYPE_OPERATOR));
}

//--------------------------------------------------------------------------------------------------
// A role this build does not name keeps its second factor.
TEST_F(RouterSettingsTest, UnknownRoleKeepsTheSecondFactor)
{
    const Settings settings;

    EXPECT_TRUE(settings.isTwoFactorEnabledFor(proto::router::SESSION_TYPE_UNKNOWN));
    EXPECT_TRUE(settings.isTwoFactorEnabledFor(9999));
}

//--------------------------------------------------------------------------------------------------
// What the router writes has to be what it reads back.
TEST_F(RouterSettingsTest, WrittenTwoFactorValuesAreReadBack)
{
    {
        Settings settings;
        settings.setTwoFactorForAdmin(false);
        settings.setTwoFactorForManager(true);
        settings.setTwoFactorForOperator(false);
        ASSERT_TRUE(settings.sync());
    }

    const Settings reread;

    EXPECT_FALSE(reread.isTwoFactorForAdminEnabled());
    EXPECT_TRUE(reread.isTwoFactorForManagerEnabled());
    EXPECT_FALSE(reread.isTwoFactorForOperatorEnabled());
}

//--------------------------------------------------------------------------------------------------
// A fresh configuration carries the protected values for every role.
TEST_F(RouterSettingsTest, FreshConfigurationProtectsEveryRole)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    const Settings reread;

    EXPECT_TRUE(reread.isTwoFactorForAdminEnabled());
    EXPECT_TRUE(reread.isTwoFactorForManagerEnabled());
    EXPECT_TRUE(reread.isTwoFactorForOperatorEnabled());
}

//--------------------------------------------------------------------------------------------------
// The three keys have to be present in the file the router writes itself.
TEST_F(RouterSettingsTest, ResetWritesTheThreeTwoFactorKeysIntoTheFile)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    QFile file(file_path_);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const QString written = QString::fromUtf8(file.readAll());

    EXPECT_TRUE(written.contains(QStringLiteral("two_factor_admin")));
    EXPECT_TRUE(written.contains(QStringLiteral("two_factor_manager")));
    EXPECT_TRUE(written.contains(QStringLiteral("two_factor_operator")));

    EXPECT_TRUE(Settings().isTwoFactorEnabledFor(proto::router::SESSION_TYPE_ADMIN));
    EXPECT_TRUE(Settings().isTwoFactorEnabledFor(proto::router::SESSION_TYPE_MANAGER));
    EXPECT_TRUE(Settings().isTwoFactorEnabledFor(proto::router::SESSION_TYPE_OPERATOR));
}

//--------------------------------------------------------------------------------------------------
// The seeds of hosts, relays and clients are kept apart, in the sections of their own.

TEST_F(RouterSettingsTest, MlkemSeedsReadBack)
{
    const SecureByteArray host_seed(QByteArray(64, '\x01'));
    const SecureByteArray relay_seed(QByteArray(64, '\x02'));
    const SecureByteArray client_seed(QByteArray(64, '\x03'));

    {
        Settings settings;
        settings.setHostMlkemSeed(host_seed);
        settings.setRelayMlkemSeed(relay_seed);
        settings.setClientMlkemSeed(client_seed);
        ASSERT_TRUE(settings.sync());
    }

    Settings settings;
    EXPECT_TRUE(settings.hostMlkemSeed() == host_seed);
    EXPECT_TRUE(settings.relayMlkemSeed() == relay_seed);
    EXPECT_TRUE(settings.clientMlkemSeed() == client_seed);
}

//--------------------------------------------------------------------------------------------------
// A host key that does not read is not a missing one.
TEST_F(RouterSettingsTest, DamagedHostPrivateKeyIsNotMissing)
{
    writeConfig(QByteArray("[host]\nprivate_key=\n"));
    EXPECT_FALSE(Settings().hostPrivateKey().has_value());

    writeConfig(QByteArray("[host]\nprivate_key=0123456789abcdeg\n"));

    const std::optional<SecureByteArray> private_key = Settings().hostPrivateKey();
    ASSERT_TRUE(private_key.has_value());
    EXPECT_TRUE(private_key->isEmpty());
}

//--------------------------------------------------------------------------------------------------
// A configuration written before the keys existed gains every key the code reads, and the key it
// already has keeps its value.
TEST_F(RouterSettingsTest, MinimalConfigGetsEveryKnownKey)
{
    writeConfig("[router]\naccess_log_days=10\n");

    Settings::load();

    const QStringList expected =
    {
        "client/listen_interface", "client/port", "client/white_list",
        "host/listen_interface", "host/port", "host/white_list",
        "relay/listen_interface", "relay/port", "relay/white_list",
        "router/access_log_days",
        "router/device_token_days", "router/profile_editing", "router/two_factor_admin",
        "router/two_factor_manager", "router/two_factor_operator",
        "smtp/from", "smtp/port", "smtp/security", "smtp/server", "smtp/user",
        "stun/enabled", "stun/listen_interface", "stun/port",
        "update/address", "update/channel",
        "update_mirror/check_interval_hours", "update_mirror/least_stable_channel",
        "update_mirror/listen_interface", "update_mirror/max_concurrent_updates",
        "update_mirror/offline", "update_mirror/port"
    };

    EXPECT_EQ(keysOf(readConfig()), expected);

    // The key the file mentioned is not overwritten by the fill.
    EXPECT_EQ(Settings().accessLogDays(), 10);
}

//--------------------------------------------------------------------------------------------------
// A file that mentions every key has nothing to gain from a load, so it is not written: the
// comment below would not survive a rewrite.
TEST_F(RouterSettingsTest, CompleteConfigIsNotRewritten)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    QByteArray complete = readConfig();
    ASSERT_FALSE(complete.isEmpty());
    complete += "; kept by the operator\n";
    writeConfig(complete);

    Settings::load();

    EXPECT_EQ(readConfig(), complete);
}

//--------------------------------------------------------------------------------------------------
// The fill happens once: the second load finds every key and writes nothing.
TEST_F(RouterSettingsTest, SecondLoadChangesNothing)
{
    writeConfig("[router]\n");

    Settings::load();
    const QByteArray filled = readConfig();
    ASSERT_FALSE(filled.isEmpty());

    Settings::load();

    EXPECT_EQ(readConfig(), filled);
}

//--------------------------------------------------------------------------------------------------
// What the fill writes is what the getters fall back to, so no value of the running router
// changes when the keys appear.
TEST_F(RouterSettingsTest, FilledValuesAreTheGettersDefaults)
{
    writeConfig("[router]\n");

    Settings::load();

    const Settings settings;

    EXPECT_EQ(settings.hostPort(), kDefaultRouterHostTcpPort);
    EXPECT_EQ(settings.clientPort(), kDefaultRouterClientTcpPort);
    EXPECT_EQ(settings.relayPort(), kDefaultRouterRelayTcpPort);

    EXPECT_TRUE(settings.hostListenInterface().isEmpty());
    EXPECT_TRUE(settings.clientListenInterface().isEmpty());
    EXPECT_TRUE(settings.relayListenInterface().isEmpty());
    EXPECT_TRUE(settings.stunListenInterface().isEmpty());

    EXPECT_TRUE(settings.hostWhiteList().isEmpty());
    EXPECT_TRUE(settings.clientWhiteList().isEmpty());
    EXPECT_TRUE(settings.relayWhiteList().isEmpty());

    EXPECT_TRUE(settings.isStunEnabled());
    EXPECT_EQ(settings.stunPort(), kDefaultStunPort);

    EXPECT_EQ(settings.accessLogDays(), 45);
    EXPECT_EQ(settings.deviceTokenDays(), 14);

    EXPECT_TRUE(settings.isTwoFactorForAdminEnabled());
    EXPECT_TRUE(settings.isTwoFactorForManagerEnabled());
    EXPECT_TRUE(settings.isTwoFactorForOperatorEnabled());

    EXPECT_TRUE(settings.smtpServer().isEmpty());
    EXPECT_EQ(settings.smtpPort(), 587);
    EXPECT_EQ(settings.smtpSecurity(), Settings::SmtpSecurity::STARTTLS);
    EXPECT_TRUE(settings.smtpUser().isEmpty());
    EXPECT_TRUE(settings.smtpFrom().isEmpty());
}

//--------------------------------------------------------------------------------------------------
// No file means no configuration at all. It is written by --create-config, which also writes the
// secrets a file of defaults could not, so a load must not conjure one up.
TEST_F(RouterSettingsTest, MissingFileIsNotCreated)
{
    ASSERT_FALSE(QFileInfo::exists(file_path_));

    Settings::load();

    EXPECT_FALSE(QFileInfo::exists(file_path_));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateAddressDefaultsToThePrimaryServer)
{
    EXPECT_EQ(Settings().updateAddress(), QString(kUpdateServer));

    writeConfig("[update]\naddress=\n");
    EXPECT_EQ(Settings().updateAddress(), QString(kUpdateServer));

    // A trailing slash is not part of the address.
    writeConfig("[update]\naddress=https://example.org/updates/\n");
    EXPECT_EQ(Settings().updateAddress(), QStringLiteral("https://example.org/updates"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RouterSettingsTest, UpdateChannelDefaultsAndIsValidated)
{
    EXPECT_EQ(Settings().updateChannel(), QString(kStableUpdateChannel));

    {
        Settings settings;
        settings.setUpdateChannel(kBetaUpdateChannel);
        ASSERT_TRUE(settings.sync());
    }
    EXPECT_EQ(Settings().updateChannel(), QString(kBetaUpdateChannel));

    writeConfig("[update]\nchannel=no_such_channel\n");
    EXPECT_EQ(Settings().updateChannel(), QString(kStableUpdateChannel));
}

//--------------------------------------------------------------------------------------------------
// The hint next to [update] address names the other server - and with no address configured
// (reset leaves it empty) it names both, primary first. Written once, right before the address
// line, and a repeated sync does not double either.
TEST_F(RouterSettingsTest, UpdateAddressHintIsWrittenOnceBeforeTheAddress)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
        ASSERT_TRUE(settings.sync());
    }

    const QString content = QString::fromUtf8(readConfig());
    EXPECT_EQ(content.count(QLatin1String("; primary:")), 1);
    EXPECT_EQ(content.count(QLatin1String("; mirror:")), 1);
    EXPECT_TRUE(content.contains(QStringLiteral("; primary: %1\n; mirror: %2\naddress=")
                                     .arg(QString(kUpdateServer), QString(kMirrorUpdateServer))));

    // The hint went in through its own temp file, which is gone with the rename.
    EXPECT_FALSE(QFileInfo(file_path_ + QLatin1String(".tmp")).exists());

    // The same through a fresh settings object (a restart rewriting the file).
    {
        Settings settings;
        ASSERT_TRUE(settings.sync());
    }

    const QString rewritten = QString::fromUtf8(readConfig());
    EXPECT_EQ(rewritten.count(QLatin1String("; primary:")), 1);
    EXPECT_EQ(rewritten.count(QLatin1String("; mirror:")), 1);
}

//--------------------------------------------------------------------------------------------------
// The hint is written beside the config and moved over it: when the move cannot happen, the
// config stays byte for byte what it was and the caller is told - nothing is left half-written.
TEST_F(RouterSettingsTest, AHintThatCannotBeWrittenLeavesTheConfigUntouched)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    const QByteArray original = readConfig();
    ASSERT_FALSE(original.isEmpty());

    // The path the hint writes through is occupied by a directory: the write fails before
    // anything of the config is touched.
    ASSERT_TRUE(QDir().mkpath(file_path_ + QLatin1String(".tmp")));

    EXPECT_FALSE(
        ensureUpdateAddressHint(file_path_, QStringLiteral("https://example.org/updates")));

    EXPECT_EQ(readConfig(), original);
    EXPECT_TRUE(QFileInfo(file_path_ + QLatin1String(".tmp")).isDir());

    ASSERT_TRUE(QDir().rmdir(file_path_ + QLatin1String(".tmp")));
}

//--------------------------------------------------------------------------------------------------
// With the mirror itself configured, the hint names the primary server instead.
TEST_F(RouterSettingsTest, UpdateAddressHintNamesThePrimaryWhenTheMirrorIsConfigured)
{
    writeConfig(QByteArray("[update]\naddress=") + kMirrorUpdateServer.data() + "/\n");

    {
        Settings settings;
        ASSERT_TRUE(settings.sync());
    }

    const QString content = QString::fromUtf8(readConfig());
    EXPECT_EQ(content.count(QLatin1String("; primary:")), 1);
    EXPECT_EQ(content.count(QLatin1String("; mirror:")), 0);
    EXPECT_TRUE(content.contains(QStringLiteral("; primary: %1\naddress=").arg(
        QString(kUpdateServer))));
}

//--------------------------------------------------------------------------------------------------
// Any other configured address - an unknown server, or the primary one itself - names only the
// mirror: the hint always shows the server that is not configured.
TEST_F(RouterSettingsTest, UpdateAddressHintNamesOnlyTheMirrorForOtherAddresses)
{
    for (const QByteArray& address :
         { QByteArray("https://example.com/updates"), QByteArray(kUpdateServer.data()) })
    {
        writeConfig(QByteArray("[update]\naddress=") + address + "\n");

        {
            Settings settings;
            ASSERT_TRUE(settings.sync());
        }

        const QString content = QString::fromUtf8(readConfig());
        EXPECT_EQ(content.count(QLatin1String("; mirror:")), 1) << address.constData();
        EXPECT_EQ(content.count(QLatin1String("; primary:")), 0) << address.constData();
        EXPECT_TRUE(content.contains(QStringLiteral("; mirror: %1\naddress=").arg(
            QString(kMirrorUpdateServer)))) << address.constData();
    }
}

//--------------------------------------------------------------------------------------------------
// A configuration written by an older build carries the hint of that build's server pair. The
// hints are replaced by the current ones, not doubled with the old lines kept beside them.
TEST_F(RouterSettingsTest, OldHintLinesAreReplacedByTheCurrentOnes)
{
    writeConfig("[update]\n"
                "; primary: https://aspia.kn1ght.ru/updates\n"
                "; mirror: https://nespia.org/updates\n"
                "address=\n"
                "channel=stable\n");

    {
        Settings settings;
        ASSERT_TRUE(settings.sync());
    }

    const QString content = QString::fromUtf8(readConfig());
    EXPECT_EQ(content.count(QLatin1String("; primary:")), 1);
    EXPECT_EQ(content.count(QLatin1String("; mirror:")), 1);
    EXPECT_FALSE(content.contains(QLatin1String("aspia.kn1ght.ru")));
    EXPECT_TRUE(content.contains(QStringLiteral("; primary: %1\n; mirror: %2\naddress=")
                                     .arg(QString(kUpdateServer), QString(kMirrorUpdateServer))));
}

//--------------------------------------------------------------------------------------------------
// A configuration that predates [update] gains its keys on load, hint included.
TEST_F(RouterSettingsTest, LoadAddsTheUpdateKeysWithTheirHint)
{
    writeConfig("[router]\n");

    Settings::load();

    const QString content = QString::fromUtf8(readConfig());
    EXPECT_TRUE(content.contains(QLatin1String("[update]")));
    EXPECT_TRUE(content.contains(QLatin1String("\naddress=")));
    EXPECT_TRUE(content.contains(QLatin1String("\nchannel=stable")));
    // No address was configured, so both servers are named.
    EXPECT_EQ(content.count(QLatin1String("; primary:")), 1);
    EXPECT_EQ(content.count(QLatin1String("; mirror:")), 1);
}

//--------------------------------------------------------------------------------------------------
// An empty [update] section - one that ends the file, or one followed by another section - is
// a place for the hint too: without that the hint finds no insertion point and appends a
// second [update] section below the first. The hint stands inside the section it belongs to,
// and the section below stays where it is.
TEST_F(RouterSettingsTest, TheHintLandsInAnEmptyUpdateSectionInsteadOfDuplicatingIt)
{
    // The file ends with the [update] header and no keys.
    writeConfig("[router]\nhost_port=8060\n\n[update]\n");

    ASSERT_TRUE(ensureUpdateAddressHint(file_path_, QString()));

    const QString content = QString::fromUtf8(readConfig());
    EXPECT_EQ(content.count(QLatin1String("[update]")), 1);
    EXPECT_EQ(content.count(QLatin1String("; primary:")), 1);
    EXPECT_EQ(content.count(QLatin1String("; mirror:")), 1);
    EXPECT_TRUE(content.contains(QStringLiteral("[update]\n; primary: %1\n; mirror: %2\n")
                                     .arg(QString(kUpdateServer),
                                          QString(kMirrorUpdateServer))));

    // The same empty section with another section below it: the hint still lands inside
    // [update], before the section that follows.
    writeConfig("[update]\n\n[smtp]\nserver=mail.example.org\n");

    ASSERT_TRUE(ensureUpdateAddressHint(file_path_, QString()));

    const QString moved = QString::fromUtf8(readConfig());
    EXPECT_EQ(moved.count(QLatin1String("[update]")), 1);
    EXPECT_EQ(moved.count(QLatin1String("[smtp]")), 1);
    EXPECT_TRUE(moved.contains(QStringLiteral("[update]\n; primary: %1\n; mirror: %2\n[smtp]")
                                     .arg(QString(kUpdateServer),
                                          QString(kMirrorUpdateServer))));
}
