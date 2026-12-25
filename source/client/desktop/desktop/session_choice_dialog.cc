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

#include "client/desktop/desktop/session_choice_dialog.h"

#include <QAbstractItemView>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include "base/logging.h"
#include "common/desktop/dialog_button_box.h"
#include "common/desktop/session_selection.h"

namespace {

enum Column
{
    COLUMN_USER = 0,
    COLUMN_SESSION = 1,
    COLUMN_STATE = 2,
    COLUMN_CURRENT = 3
};

} // namespace

//--------------------------------------------------------------------------------------------------
SessionChoiceDialog::SessionChoiceDialog(const proto::control::SessionList& sessions, QWidget* parent)
    : QDialog(parent)
{
    LOG(INFO) << "Ctor";

    setWindowTitle(tr("Select Session"));
    setModal(true);

    QLabel* label = new QLabel(
        tr("The host has several interactive sessions. Select the session to connect to:"), this);
    label->setWordWrap(true);

    tree_ = new QTreeWidget(this);
    tree_->setColumnCount(4);
    tree_->setHeaderLabels(
        QStringList{ tr("User"), tr("Session"), tr("State"), tr("Current") });
    tree_->setRootIsDecorated(false);
    tree_->setAlternatingRowColors(true);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
    tree_->header()->setSectionResizeMode(COLUMN_USER, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(COLUMN_SESSION, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(COLUMN_STATE, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(COLUMN_CURRENT, QHeaderView::ResizeToContents);

    const QList<proto::control::Session> interactive =
        session_selection::interactiveSessions(sessions);
    const quint32 default_session_id = session_selection::defaultSessionId(sessions);
    QTreeWidgetItem* default_item = nullptr;

    for (const proto::control::Session& session : interactive)
    {
        const bool is_console = session.session_id() == sessions.console_session_id();
        const bool is_current = session.session_id() == sessions.current_session_id();

        QTreeWidgetItem* item = new QTreeWidgetItem(tree_);
        item->setText(COLUMN_USER, session_selection::userName(session));
        item->setText(COLUMN_SESSION, is_console ?
                          tr("%1 (Console)").arg(session.session_id()) :
                          tr("%1 (RDP)").arg(session.session_id()));
        item->setText(COLUMN_STATE, session.is_locked() ? tr("Locked") :
                                        session.is_active() ? tr("Active") :
                                                              tr("Disconnected"));
        item->setText(COLUMN_CURRENT, is_current ? tr("Current") : QString());
        item->setData(COLUMN_USER, Qt::UserRole, session.session_id());

        if (session.session_id() == default_session_id)
            default_item = item;
    }

    if (!default_item && tree_->topLevelItemCount() > 0)
        default_item = tree_->topLevelItem(0);
    if (default_item)
        tree_->setCurrentItem(default_item);

    DialogButtonBox* button_box = new DialogButtonBox(this);
    connect_button_ = button_box->addButton(tr("Connect"), QDialogButtonBox::AcceptRole);
    connect_button_->setObjectName(QStringLiteral("connect_button"));
    connect_button_->setDefault(true);
    button_box->addButton(QDialogButtonBox::Cancel);

    connect(connect_button_, &QPushButton::clicked, this, &QDialog::accept);
    connect(button_box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(tree_, &QTreeWidget::currentItemChanged, this, &SessionChoiceDialog::updateConnectButton);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item)
    {
        if (!item)
            return;

        tree_->setCurrentItem(item);
        accept();
    });

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(tree_, 1);
    layout->addWidget(button_box);

    updateConnectButton();
    resize(520, 260);
}

//--------------------------------------------------------------------------------------------------
SessionChoiceDialog::~SessionChoiceDialog()
{
    LOG(INFO) << "Dtor";
}

//--------------------------------------------------------------------------------------------------
quint32 SessionChoiceDialog::selectedSessionId() const
{
    const QTreeWidgetItem* item = tree_->currentItem();
    if (!item)
        return 0;

    return item->data(COLUMN_USER, Qt::UserRole).toUInt();
}

//--------------------------------------------------------------------------------------------------
void SessionChoiceDialog::updateConnectButton()
{
    connect_button_->setEnabled(tree_->currentItem() != nullptr);
}
