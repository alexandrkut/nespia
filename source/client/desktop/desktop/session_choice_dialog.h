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

#ifndef CLIENT_DESKTOP_DESKTOP_SESSION_CHOICE_DIALOG_H
#define CLIENT_DESKTOP_DESKTOP_SESSION_CHOICE_DIALOG_H

#include <QDialog>

#include "proto/desktop_control.h"

class QPushButton;
class QTreeWidget;

// Asks the user which Windows interactive session to open when the host has more than one. The
// dialog only shows interactive sessions (those with a signed-in user); the default choice follows
// the current, console, first active and first interactive order.
class SessionChoiceDialog final : public QDialog
{
    Q_OBJECT

public:
    explicit SessionChoiceDialog(const proto::control::SessionList& sessions,
                                 QWidget* parent = nullptr);
    ~SessionChoiceDialog() final;

    // Id of the selected interactive session; 0 when nothing is selected.
    quint32 selectedSessionId() const;

private slots:
    void updateConnectButton();

private:
    QTreeWidget* tree_ = nullptr;
    QPushButton* connect_button_ = nullptr;

    Q_DISABLE_COPY_MOVE(SessionChoiceDialog)
};

#endif // CLIENT_DESKTOP_DESKTOP_SESSION_CHOICE_DIALOG_H
