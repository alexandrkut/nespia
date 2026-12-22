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

#include "relay/settings.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include "base/build_config.h"

class RelaySettingsTest : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(temp_dir_.isValid());
        file_path_ = temp_dir_.path() + "/relay.conf";
        qputenv("ASPIA_RELAY_CONFIG_FILE", file_path_.toLocal8Bit());
    }

    void TearDown() override
    {
        qunsetenv("ASPIA_RELAY_CONFIG_FILE");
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

    // The keys the file mentions, as "section/key", sorted the way IniFile writes them.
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
// A configuration written before the keys existed gains every key the code reads, and the key it
// already has keeps its value.
TEST_F(RelaySettingsTest, MinimalConfigGetsEveryKnownKey)
{
    writeConfig("[peer]\nmax_count=42\n");

    Settings::load();

    const QStringList expected =
    {
        "peer/idle_timeout", "peer/listen_interface", "peer/max_count", "peer/port",
        "peer/public_address", "router/address", "router/port", "update/address", "update/channel"
    };

    EXPECT_EQ(keysOf(readConfig()), expected);

    // The key the file mentioned is not overwritten by the fill.
    EXPECT_EQ(Settings().maxPeerCount(), 42u);
}

//--------------------------------------------------------------------------------------------------
// What the fill writes is what the getters fall back to, so no value of the running relay
// changes when the keys appear. The address of the router is the empty text the getter returns,
// not the "127.0.0.1" that --create-config writes.
TEST_F(RelaySettingsTest, FilledValuesAreTheGettersDefaults)
{
    writeConfig("[router]\n");

    Settings::load();

    const Settings settings;

    EXPECT_TRUE(settings.routerAddress().isEmpty());
    EXPECT_EQ(settings.routerPort(), kDefaultRouterRelayTcpPort);
    EXPECT_TRUE(settings.listenInterface().isEmpty());
    EXPECT_TRUE(settings.peerAddress().isEmpty());
    EXPECT_EQ(settings.peerPort(), kDefaultRelayPeerTcpPort);
    EXPECT_EQ(settings.peerIdleTimeout().count(), 5);
    EXPECT_EQ(settings.maxPeerCount(), 100u);
    EXPECT_EQ(settings.updateAddress(), QString(kUpdateServer));
    EXPECT_EQ(settings.updateChannel(), QString(kStableUpdateChannel));
}

//--------------------------------------------------------------------------------------------------
// The fill happens once: the second load finds every key and writes nothing.
TEST_F(RelaySettingsTest, SecondLoadChangesNothing)
{
    writeConfig("[router]\n");

    Settings::load();
    const QByteArray filled = readConfig();
    ASSERT_FALSE(filled.isEmpty());

    Settings::load();

    EXPECT_EQ(readConfig(), filled);
}

//--------------------------------------------------------------------------------------------------
// No file means no configuration at all: it is written by --create-config, so a load must not
// conjure one up.
TEST_F(RelaySettingsTest, MissingFileIsNotCreated)
{
    ASSERT_FALSE(QFileInfo::exists(file_path_));

    Settings::load();

    EXPECT_FALSE(QFileInfo::exists(file_path_));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RelaySettingsTest, UpdateDefaultsAreThePrimaryAddressAndStableChannel)
{
    EXPECT_EQ(Settings().updateAddress(), QString(kUpdateServer));
    EXPECT_EQ(Settings().updateChannel(), QString(kStableUpdateChannel));

    writeConfig("[update]\naddress=\n");
    EXPECT_EQ(Settings().updateAddress(), QString(kUpdateServer));
}

//--------------------------------------------------------------------------------------------------
// A trailing slash is not part of the address, the same normalization the router applies.
TEST_F(RelaySettingsTest, UpdateAddressStripsTrailingSlashes)
{
    writeConfig("[update]\naddress=https://example.org/updates//\n");
    EXPECT_EQ(Settings().updateAddress(), QStringLiteral("https://example.org/updates"));
}

//--------------------------------------------------------------------------------------------------
TEST_F(RelaySettingsTest, UpdateChannelReadsBackAndValidates)
{
    {
        Settings settings;
        settings.setUpdateAddress(QStringLiteral("https://example.org/updates"));
        settings.setUpdateChannel(kBetaUpdateChannel);
        ASSERT_TRUE(settings.sync());
    }

    EXPECT_EQ(Settings().updateAddress(), QStringLiteral("https://example.org/updates"));
    EXPECT_EQ(Settings().updateChannel(), QString(kBetaUpdateChannel));

    writeConfig("[update]\nchannel=no_such_channel\n");
    EXPECT_EQ(Settings().updateChannel(), QString(kStableUpdateChannel));
}

//--------------------------------------------------------------------------------------------------
// --create-config writes the [update] keys with their defaults.
TEST_F(RelaySettingsTest, ResetWritesTheUpdateKeys)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
    }

    const QByteArray content = readConfig();
    EXPECT_TRUE(content.contains("[update]"));
    EXPECT_TRUE(content.contains("\naddress="));
    EXPECT_TRUE(content.contains("\nchannel=stable"));
}

//--------------------------------------------------------------------------------------------------
// The hint next to [update] address names the other server, exactly once, right before the
// address line - and repeated syncs do not double it. The text is the English line itself.
TEST_F(RelaySettingsTest, UpdateAddressHintIsWrittenOnceBeforeTheAddress)
{
    {
        Settings settings;
        settings.reset();
        ASSERT_TRUE(settings.sync());
        ASSERT_TRUE(settings.sync());
    }

    // reset() leaves the address empty, so both servers are named, primary first.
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
// With the mirror itself configured, the hint names the primary server instead.
TEST_F(RelaySettingsTest, UpdateAddressHintNamesThePrimaryWhenTheMirrorIsConfigured)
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
TEST_F(RelaySettingsTest, UpdateAddressHintNamesOnlyTheMirrorForOtherAddresses)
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
TEST_F(RelaySettingsTest, OldHintLinesAreReplacedByTheCurrentOnes)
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
TEST_F(RelaySettingsTest, LoadAddsTheUpdateKeysWithTheirHint)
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
