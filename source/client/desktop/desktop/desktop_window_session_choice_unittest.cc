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

#include "client/desktop/desktop/desktop_window.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QList>
#include <QPair>

#include <optional>

#include <gtest/gtest.h>

#include "base/serialization.h"
#include "client/desktop/status_overlay.h"
#include "client/router/router_controller.h"
#include "common/desktop_session_constants.h"
#include "proto/desktop_channel.h"
#include "proto/desktop_control.h"

namespace {

//--------------------------------------------------------------------------------------------------
QByteArray hostCapabilities(bool session_selection, bool windows = true, bool portable = false)
{
    proto::control::HostToClient message;
    proto::control::Capabilities* capabilities = message.mutable_capabilities();

    auto add_flag = [capabilities](const char* name, bool value)
    {
        proto::control::Capabilities::Flag* flag = capabilities->add_flag();
        flag->set_name(name);
        flag->set_value(value);
    };

    add_flag(windows ? kFlagOSWindows : kFlagOSLinux, true);
    add_flag(kFlagPortable, portable);
    add_flag(kFlagSessionSelection, session_selection);

    return serialize(message);
}

//--------------------------------------------------------------------------------------------------
QByteArray sessionListMessage(const proto::control::SessionList& list)
{
    proto::control::HostToClient message;
    message.mutable_session_list()->CopyFrom(list);
    return serialize(message);
}

//--------------------------------------------------------------------------------------------------
proto::control::SessionList twoInteractiveSessions()
{
    proto::control::SessionList list;
    list.set_console_session_id(1);
    list.set_current_session_id(1);

    proto::control::Session* console = list.add_session();
    console->set_session_id(1);
    console->set_user_name("alice");
    console->set_domain_name("DOM");
    console->set_is_active(true);

    proto::control::Session* rdp = list.add_session();
    rdp->set_session_id(2);
    rdp->set_user_name("bob");
    rdp->set_is_active(true);

    return list;
}

//--------------------------------------------------------------------------------------------------
QByteArray errorMessage(quint32 session_id, proto::control::SessionErrorCode error_code)
{
    proto::control::HostToClient message;
    proto::control::SessionError* error = message.mutable_session_error();
    error->set_session_id(session_id);
    error->set_error_code(error_code);
    return serialize(message);
}

//--------------------------------------------------------------------------------------------------
QList<proto::control::ClientToHost> clientControlMessages(
    const QList<QPair<quint8, QByteArray>>& sent)
{
    QList<proto::control::ClientToHost> result;

    for (const auto& item : sent)
    {
        if (item.first != proto::desktop::CHANNEL_ID_CONTROL)
            continue;

        proto::control::ClientToHost message;
        if (parse(item.second, &message))
            result.append(message);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
std::optional<proto::control::ClientToHost> lastConfig(
    const QList<proto::control::ClientToHost>& messages)
{
    for (int i = messages.size() - 1; i >= 0; --i)
    {
        if (messages.at(i).has_config())
            return messages.at(i);
    }
    return std::nullopt;
}

//--------------------------------------------------------------------------------------------------
bool hasSessionsRequest(const QList<proto::control::ClientToHost>& messages)
{
    for (const proto::control::ClientToHost& message : messages)
    {
        if (message.has_sessions_request())
            return true;
    }
    return false;
}

} // namespace

class DesktopWindowTestPeer
{
public:
    static void controlMessage(DesktopWindow& window, const QByteArray& buffer)
    {
        window.onControlMessage(buffer);
    }
};

class DesktopWindowSessionChoiceTest : public testing::Test
{
protected:
    // The desktop window's credentials panel connects to the router controller singleton.
    RouterController controller_;
};

//--------------------------------------------------------------------------------------------------
// An old host does not advertise the session choice: the client sends its config at once and does
// not ask for sessions or show a dialog.
TEST_F(DesktopWindowSessionChoiceTest, OldHostStartsWithoutChoice)
{
    DesktopWindow window{ proto::control::Config() };

    int chooser_calls = 0;
    window.setSessionChooser([&chooser_calls](QWidget*,
                                              const proto::control::SessionList&)
        -> std::optional<quint32>
    {
        ++chooser_calls;
        return 2;
    });

    QList<QPair<quint8, QByteArray>> sent;
    QObject::connect(&window, &ClientWindow::sig_sendMessage,
                     [&sent](quint8 channel_id, const QByteArray& buffer)
    {
        sent.append(qMakePair(channel_id, buffer));
    });

    DesktopWindowTestPeer::controlMessage(window, hostCapabilities(false));

    EXPECT_EQ(chooser_calls, 0);
    const QList<proto::control::ClientToHost> messages = clientControlMessages(sent);
    const std::optional<proto::control::ClientToHost> config = lastConfig(messages);
    ASSERT_TRUE(config.has_value());
    EXPECT_EQ(config->config().session_id(), 0u);
}

//--------------------------------------------------------------------------------------------------
// Portable and non-Windows hosts keep the old path even if the choice flag were present.
TEST_F(DesktopWindowSessionChoiceTest, PortableAndNonWindowsHostsStartWithoutChoice)
{
    for (int variant = 0; variant < 2; ++variant)
    {
        DesktopWindow window{ proto::control::Config() };

        int chooser_calls = 0;
        window.setSessionChooser([&chooser_calls](QWidget*,
                                                  const proto::control::SessionList&)
            -> std::optional<quint32>
        {
            ++chooser_calls;
            return 2;
        });

        QList<QPair<quint8, QByteArray>> sent;
        QObject::connect(&window, &ClientWindow::sig_sendMessage,
                         [&sent](quint8 channel_id, const QByteArray& buffer)
        {
            sent.append(qMakePair(channel_id, buffer));
        });

        const bool windows = variant == 0;
        const bool portable = variant == 0;
        DesktopWindowTestPeer::controlMessage(
            window, hostCapabilities(true, /* windows= */ windows, /* portable= */ portable));

        EXPECT_EQ(chooser_calls, 0);
        const std::optional<proto::control::ClientToHost> config =
            lastConfig(clientControlMessages(sent));
        ASSERT_TRUE(config.has_value());
        EXPECT_EQ(config->config().session_id(), 0u);
    }
}

//--------------------------------------------------------------------------------------------------
// More than one interactive session: the config is held back, the list is requested, the dialog
// chooses the session and only the first config carries the chosen id. Later capability updates
// (a reattached agent) send a normal config without pinning the session again.
TEST_F(DesktopWindowSessionChoiceTest, MoreThanOneSessionAsksAndSendsTheChosenIdOnce)
{
    DesktopWindow window{ proto::control::Config() };

    int chooser_calls = 0;
    int chooser_sessions = 0;
    window.setSessionChooser([&chooser_calls, &chooser_sessions](
        QWidget*, const proto::control::SessionList& sessions) -> std::optional<quint32>
    {
        ++chooser_calls;
        chooser_sessions = sessions.session_size();
        return 2;
    });

    QList<QPair<quint8, QByteArray>> sent;
    QObject::connect(&window, &ClientWindow::sig_sendMessage,
                     [&sent](quint8 channel_id, const QByteArray& buffer)
    {
        sent.append(qMakePair(channel_id, buffer));
    });

    DesktopWindowTestPeer::controlMessage(window, hostCapabilities(true));

    EXPECT_EQ(chooser_calls, 0);
    QList<proto::control::ClientToHost> messages = clientControlMessages(sent);
    EXPECT_TRUE(hasSessionsRequest(messages));
    EXPECT_FALSE(lastConfig(messages).has_value());

    DesktopWindowTestPeer::controlMessage(window, sessionListMessage(twoInteractiveSessions()));

    EXPECT_EQ(chooser_calls, 1);
    EXPECT_EQ(chooser_sessions, 2);
    messages = clientControlMessages(sent);
    std::optional<proto::control::ClientToHost> config = lastConfig(messages);
    ASSERT_TRUE(config.has_value());
    EXPECT_EQ(config->config().session_id(), 2u);

    sent.clear();
    DesktopWindowTestPeer::controlMessage(window, hostCapabilities(true));

    EXPECT_EQ(chooser_calls, 1);
    config = lastConfig(clientControlMessages(sent));
    ASSERT_TRUE(config.has_value());
    EXPECT_EQ(config->config().session_id(), 0u);
}

//--------------------------------------------------------------------------------------------------
// One interactive session (the non-interactive listener does not count): no dialog and the
// usual config without a selected session id.
TEST_F(DesktopWindowSessionChoiceTest, OneInteractiveSessionStartsWithoutDialog)
{
    DesktopWindow window{ proto::control::Config() };

    int chooser_calls = 0;
    window.setSessionChooser([&chooser_calls](QWidget*,
                                              const proto::control::SessionList&)
        -> std::optional<quint32>
    {
        ++chooser_calls;
        return 1;
    });

    QList<QPair<quint8, QByteArray>> sent;
    QObject::connect(&window, &ClientWindow::sig_sendMessage,
                     [&sent](quint8 channel_id, const QByteArray& buffer)
    {
        sent.append(qMakePair(channel_id, buffer));
    });

    DesktopWindowTestPeer::controlMessage(window, hostCapabilities(true));

    proto::control::SessionList list;
    list.set_console_session_id(1);
    list.set_current_session_id(1);

    proto::control::Session* console = list.add_session();
    console->set_session_id(1);
    console->set_user_name("alice");
    console->set_is_active(true);

    proto::control::Session* listener = list.add_session();
    listener->set_session_id(3);

    DesktopWindowTestPeer::controlMessage(window, sessionListMessage(list));

    EXPECT_EQ(chooser_calls, 0);
    const std::optional<proto::control::ClientToHost> config =
        lastConfig(clientControlMessages(sent));
    ASSERT_TRUE(config.has_value());
    EXPECT_EQ(config->config().session_id(), 0u);
}

//--------------------------------------------------------------------------------------------------
// Closing the dialog cancels the connection: no config is sent and the desktop window is closed.
TEST_F(DesktopWindowSessionChoiceTest, CancelClosesTheWindowWithoutConfig)
{
    DesktopWindow window{ proto::control::Config() };
    window.show();

    window.setSessionChooser([](QWidget*, const proto::control::SessionList&)
        -> std::optional<quint32>
    {
        return std::nullopt;
    });

    QList<QPair<quint8, QByteArray>> sent;
    QObject::connect(&window, &ClientWindow::sig_sendMessage,
                     [&sent](quint8 channel_id, const QByteArray& buffer)
    {
        sent.append(qMakePair(channel_id, buffer));
    });

    DesktopWindowTestPeer::controlMessage(window, hostCapabilities(true));
    DesktopWindowTestPeer::controlMessage(window, sessionListMessage(twoInteractiveSessions()));

    for (int i = 0; i < 5 && window.isVisible(); ++i)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);

    EXPECT_FALSE(window.isVisible());
    EXPECT_FALSE(lastConfig(clientControlMessages(sent)).has_value());
}

//--------------------------------------------------------------------------------------------------
// The host reports that the selected session is gone: a clear error is shown on the overlay and
// the connection is stopped so a reconnect offers the selection again.
TEST_F(DesktopWindowSessionChoiceTest, VanishedSessionShowsError)
{
    DesktopWindow window{ proto::control::Config() };

    window.setSessionChooser([](QWidget*, const proto::control::SessionList&)
        -> std::optional<quint32>
    {
        return 2;
    });

    QList<QPair<quint8, QByteArray>> sent;
    QObject::connect(&window, &ClientWindow::sig_sendMessage,
                     [&sent](quint8 channel_id, const QByteArray& buffer)
    {
        sent.append(qMakePair(channel_id, buffer));
    });

    DesktopWindowTestPeer::controlMessage(window, hostCapabilities(true));
    DesktopWindowTestPeer::controlMessage(window, sessionListMessage(twoInteractiveSessions()));
    ASSERT_TRUE(lastConfig(clientControlMessages(sent)).has_value());

    DesktopWindowTestPeer::controlMessage(
        window, errorMessage(2, proto::control::SESSION_ERROR_NOT_FOUND));

    const StatusOverlay* overlay = window.statusOverlay();
    ASSERT_NE(overlay, nullptr);
    EXPECT_FALSE(overlay->isBusy());
    EXPECT_TRUE(overlay->message().contains(QStringLiteral("no longer available")));
}
