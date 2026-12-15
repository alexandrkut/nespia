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

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_APPLY_DIALOG_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_APPLY_DIALOG_H

#include <QDialog>
#include <QList>

#include "client/desktop/management/router_profile_draft.h"

class QAbstractButton;

// The confirmation of a staged draft of the Host Profiles section: what will be created,
// changed and deleted, where it will be assigned, whose users leave which hosts, and where a
// host_config payload will land - as four grouped lists. Nothing is sent from here: Accepted
// means the caller sends the draft, Rejected means the draft stays as it is.
//
// The dialog is window-modal, not application-modal: the section it belongs to is blocked
// while it is up, detached session windows keep working.
class RouterProfileApplyDialog final : public QDialog
{
    Q_OBJECT

public:
    RouterProfileApplyDialog(const QList<RouterProfileDraft::Entry>& ordered_entries,
                             const RouterProfileDraft::DescribeContext& context,
                             QWidget* parent = nullptr);
    ~RouterProfileApplyDialog() final;

private slots:
    void onButtonBoxClicked(QAbstractButton* button);

private:
    Q_DISABLE_COPY_MOVE(RouterProfileApplyDialog)
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_APPLY_DIALOG_H
