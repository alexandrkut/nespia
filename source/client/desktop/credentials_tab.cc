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

#include "client/desktop/credentials_tab.h"

#include <QAction>
#include <QEvent>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>

#include <utility>

#include "base/auto_qpointer.h"
#include "base/logging.h"
#include "client/desktop/ui_credentials_tab.h"
#include "client/desktop/credentials/credential_dialog.h"
#include "client/desktop/credentials/credential_export_dialog.h"
#include "client/desktop/credentials/credential_import_dialog.h"
#include "client/desktop/credentials/credential_list_model.h"
#include "client/desktop/management/router_profile_params.h"
#include "client/router/router_controller.h"
#include "client/storage/credential_store.h"
#include "common/desktop/msg_box.h"
#include "proto/router_admin.h"
#include "proto/router_constants.h"

namespace {

const char kColumnsKey[] = "columns";

} // namespace

//--------------------------------------------------------------------------------------------------
CredentialsTab::CredentialsTab(QWidget* parent)
    : Tab(Type::CREDENTIALS, "credentials", parent),
      ui(std::make_unique<Ui::CredentialsTab>())
{
    LOG(INFO) << "Ctor";
    ui->setupUi(this);

    model_ = new CredentialListModel(this);
    ui->tree_credentials->setModel(model_);

    ui->tree_credentials->setSortingEnabled(true);
    ui->tree_credentials->sortByColumn(
        static_cast<int>(CredentialListModel::Column::NAME), Qt::AscendingOrder);
    ui->tree_credentials->header()->resizeSection(
        static_cast<int>(CredentialListModel::Column::NAME), 200);
    ui->tree_credentials->header()->resizeSection(
        static_cast<int>(CredentialListModel::Column::USERNAME), 150);

    connect(ui->tree_credentials->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &CredentialsTab::onSelectionChanged);
    connect(ui->tree_credentials, &QAbstractItemView::activated,
            this, [this](const QModelIndex&) { onEditAction(); });
    ui->tree_credentials->installEventFilter(this);

    ui->tree_credentials->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->tree_credentials, &QWidget::customContextMenuRequested,
            this, &CredentialsTab::onContextMenu);

    connect(ui->action_export, &QAction::triggered, this, &CredentialsTab::onExportAction);
    connect(ui->action_import, &QAction::triggered, this, &CredentialsTab::onImportAction);
    connect(ui->action_add, &QAction::triggered, this, &CredentialsTab::onAddAction);
    connect(ui->action_edit, &QAction::triggered, this, &CredentialsTab::onEditAction);
    connect(ui->action_delete, &QAction::triggered, this, &CredentialsTab::onDeleteAction);
    connect(ui->action_save_profile, &QAction::triggered,
            this, &CredentialsTab::onSaveProfileAction);

    connect(RouterController::instance(), &RouterController::sig_credentialsChanged, this, [this]()
    {
        if (!isVisibleTo(window()))
            return;

        const CredentialConfig* credential = selectedCredential();
        reload(credential ? credential->id() : -1);
    });

    // The router can turn its profile editor off; saving credentials as a router profile is a
    // profile change and the action goes away with the rest of the profile interface then.
    connect(RouterController::instance(), &RouterController::sig_statusChanged, this,
            [this]() { updateProfileAction(); });
    updateProfileAction();

    addActions(ActionRole::FILE, { ui->action_export, ui->action_import,
                                   ui->action_save_profile });
    addActions(ActionRole::EDIT, { ui->action_add, ui->action_edit, ui->action_delete });

    onSelectionChanged();
}

//--------------------------------------------------------------------------------------------------
CredentialsTab::~CredentialsTab()
{
    LOG(INFO) << "Dtor";
}

//--------------------------------------------------------------------------------------------------
QVariantMap CredentialsTab::saveState()
{
    QVariantMap state;
    state.insert(kColumnsKey, ui->tree_credentials->header()->saveState());
    return state;
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::restoreState(const QVariantMap& state)
{
    const QByteArray columns_state = state.value(kColumnsKey).toByteArray();
    if (!columns_state.isEmpty())
        ui->tree_credentials->header()->restoreState(columns_state);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::activate()
{
    updateProfileAction();

    const CredentialConfig* credential = selectedCredential();
    reload(credential ? credential->id() : -1);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::deactivate()
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
bool CredentialsTab::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == ui->tree_credentials && event->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent*>(event)->key() == Qt::Key_F2)
    {
        onEditAction();
        return true;
    }

    return Tab::eventFilter(watched, event);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onExportAction()
{
    LOG(INFO) << "[ACTION] Export credentials";

    AutoQPointer<CredentialExportDialog> dialog(new CredentialExportDialog(this));
    dialog->exec();
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onImportAction()
{
    LOG(INFO) << "[ACTION] Import credentials";

    AutoQPointer<CredentialImportDialog> dialog(new CredentialImportDialog(this));
    dialog->exec();
    reload(-1);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onAddAction()
{
    LOG(INFO) << "[ACTION] Add credentials";

    AutoQPointer<CredentialDialog> dialog(new CredentialDialog(-1, this));
    if (dialog->exec() == CredentialDialog::Rejected)
    {
        LOG(INFO) << "[ACTION] Rejected by user";
        return;
    }

    reload(dialog->credentialId());
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onEditAction()
{
    LOG(INFO) << "[ACTION] Edit credentials";

    const CredentialConfig* credential = selectedCredential();
    if (!credential)
        return;

    const qint64 credential_id = credential->id();

    AutoQPointer<CredentialDialog> dialog(new CredentialDialog(credential_id, this));
    if (dialog->exec() == CredentialDialog::Rejected)
    {
        LOG(INFO) << "[ACTION] Rejected by user";
        return;
    }

    reload(credential_id);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onDeleteAction()
{
    LOG(INFO) << "[ACTION] Delete credentials";

    const CredentialConfig* credential = selectedCredential();
    if (!credential)
        return;

    const qint64 credential_id = credential->id();

    if (MsgBox::question(this,
            tr("Are you sure you want to delete credentials \"%1\"?").arg(credential->displayName()),
            MsgBox::Yes | MsgBox::No) != MsgBox::Yes)
    {
        return;
    }

    if (!CredentialStore().remove(credential_id))
    {
        MsgBox::warning(this, tr("Unable to delete credentials."));
        return;
    }

    RouterController::startSyncRecordExchange();
    reload(-1);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onSaveProfileAction()
{
    LOG(INFO) << "[ACTION] Save credentials as router profile";

    RouterSession* session = RouterController::session();
    if (!session)
    {
        MsgBox::warning(this, tr("No session to the router."));
        return;
    }

    // The router refuses the profile changes while its profile editor is off. The action is
    // hidden then, so this only guards a call that got here anyway.
    if (session->isProfileEditingDisabled())
        return;

    // The records to put into the profile: the selected ones, and the whole list when nothing is
    // selected - which is what saving here means.
    QList<CredentialConfig> chosen;
    const QModelIndexList rows = ui->tree_credentials->selectionModel()->selectedRows();
    for (const QModelIndex& index : rows)
    {
        if (const CredentialConfig* credential = model_->credentialAt(index.row()))
            chosen.append(*credential);
    }
    if (chosen.isEmpty())
    {
        for (int row = 0; row < model_->rowCount(); ++row)
        {
            if (const CredentialConfig* credential = model_->credentialAt(row))
                chosen.append(*credential);
        }
    }

    // Only a record with a name and a password has a pair to compute: the others are left out
    // with a word about it instead of quietly going missing from the profile.
    QList<CredentialConfig> records;
    int unusable = 0;
    for (const CredentialConfig& credential : std::as_const(chosen))
    {
        if (credential.username().isEmpty() || credential.password().isEmpty())
            ++unusable;
        else
            records.append(credential);
    }

    if (records.isEmpty())
    {
        MsgBox::warning(this, tr("None of the selected records has a name and a password."));
        return;
    }

    if (unusable > 0)
    {
        MsgBox::information(this, tr("%n record(s) without a name or password skipped.",
                                     "", unusable));
    }

    // The pair is computed here and only here: the password of a record never leaves this
    // machine, and what goes out is a salt and a verifier.
    const QJsonArray users = RouterProfileParams::usersFromRecords(records);
    if (users.isEmpty())
    {
        MsgBox::warning(this, tr("Failed to build the credentials of the profile."));
        return;
    }

    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("Save as Router Profile"), tr("Profile name:"),
        QLineEdit::Normal, records.first().displayName(), &ok);
    if (!ok)
        return;

    const QString trimmed_name = name.trimmed();
    if (trimmed_name.isEmpty())
    {
        MsgBox::warning(this, tr("The profile name can not be empty."));
        return;
    }

    QJsonObject params;
    params["kind"] = "credentials";
    params["name"] = trimmed_name;
    params["payload"] = users;

    session->profileCommand(
        proto::router::kCommandProfileAdd,
        QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact)).toStdString(),
        {this, [this, trimmed_name](const proto::router::ProfileResult& result)
        {
            if (result.error_code() == proto::router::kErrorOk)
            {
                // The profile now lives on the router. Assigning it to hosts is the job of the
                // profiles section (phase 3b) - here it is saved and ready for it.
                MsgBox::information(this,
                    tr("Profile \"%1\" saved to the router.").arg(trimmed_name));
                return;
            }

            if (result.error_code() == proto::router::kErrorAlreadyExists)
            {
                MsgBox::warning(this,
                    tr("A profile named \"%1\" already exists on the router.")
                        .arg(trimmed_name));
            }
            else
            {
                // A refused user name comes back with the reason and the profile that holds the
                // name - shown as the router wrote it, not as a bare code.
                const QString text = RouterProfileParams::profileErrorText(
                    QString::fromStdString(result.error_code()),
                    QString::fromStdString(result.result()));
                MsgBox::warning(this, text.isEmpty()
                    ? tr("Failed to save the profile: %1")
                          .arg(QString::fromStdString(result.error_code()))
                    : text);
            }
        }});
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onSelectionChanged()
{
    const bool selected = selectedCredential() != nullptr;
    ui->action_edit->setEnabled(selected);
    ui->action_delete->setEnabled(selected);
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::onContextMenu(const QPoint& pos)
{
    const QModelIndex index = ui->tree_credentials->indexAt(pos);
    const bool can_save_profile = ui->action_save_profile->isVisible();

    AutoQPointer<QMenu> menu(new QMenu(this));

    if (index.isValid())
    {
        ui->tree_credentials->setCurrentIndex(index);
        menu->addAction(ui->action_edit);
        menu->addAction(ui->action_delete);
        if (can_save_profile)
            menu->addAction(ui->action_save_profile);
    }
    else
    {
        menu->addAction(ui->action_add);
        if (can_save_profile)
            menu->addAction(ui->action_save_profile);
    }

    menu->exec(ui->tree_credentials->viewport()->mapToGlobal(pos));
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::updateProfileAction()
{
    // Without a session the action stays as it was: the click says there is no session to the
    // router. A router with the profile editor turned off has no profile changes from the client.
    RouterSession* session = RouterController::session();
    ui->action_save_profile->setVisible(!session || !session->isProfileEditingDisabled());
}

//--------------------------------------------------------------------------------------------------
void CredentialsTab::reload(qint64 credential_id)
{
    QList<CredentialConfig> credentials;
    const Database::ReadResult result = CredentialStore().list(&credentials);

    if (result == Database::ReadResult::FAILED)
    {
        LOG(ERROR) << "Unable to read credentials";
        MsgBox::warning(this, tr("Failed to read data. The list may be out of date."));
        return;
    }

    if (result == Database::ReadResult::INCOMPLETE)
        LOG(ERROR) << "Unable to read some of the credentials";

    model_->setCredentials(credentials);

    const int row = model_->rowOf(credential_id);
    if (row >= 0)
        ui->tree_credentials->setCurrentIndex(model_->index(row, 0));

    onSelectionChanged();
}

//--------------------------------------------------------------------------------------------------
const CredentialConfig* CredentialsTab::selectedCredential() const
{
    const QModelIndexList rows = ui->tree_credentials->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return nullptr;

    return model_->credentialAt(rows.front().row());
}
