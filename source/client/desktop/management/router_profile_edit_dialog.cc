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

#include "client/desktop/management/router_profile_edit_dialog.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "base/auto_qpointer.h"
#include "base/logging.h"
#include "base/peer/router_user.h"
#include "base/peer/user.h"
#include "client/desktop/management/router_host_user_dialog.h"
#include "client/desktop/management/router_profile_params.h"
#include "common/desktop/dialog_button_box.h"
#include "common/desktop/msg_box.h"
#include "proto/peer.h"
#include "proto/router_constants.h"

namespace {

// The kinds of a host profile, as the router keeps them.
const char kKindCredentials[] = "credentials";
const char kKindHostConfig[] = "host_config";

// The payload of a new host_config profile: an empty system section the user fills in.
QJsonObject emptyConfig()
{
    return QJsonObject{ { "system", QJsonObject() } };
}

} // namespace

//--------------------------------------------------------------------------------------------------
RouterProfileEditDialog::RouterProfileEditDialog(bool create_mode,
                                                 const QString& kind,
                                                 const QString& name,
                                                 const QJsonValue& payload,
                                                 QWidget* parent)
    : QDialog(parent),
      create_mode_(create_mode)
{
    setWindowTitle(create_mode_ ? tr("New Host Profile") : tr("Host Profile"));
    setMinimumSize(520, 420);

    auto* layout = new QVBoxLayout(this);

    auto* form = new QFormLayout();
    layout->addLayout(form);

    combo_kind_ = new QComboBox(this);
    combo_kind_->addItem(tr("Credentials"), QLatin1String(kKindCredentials));
    combo_kind_->addItem(tr("Host settings"), QLatin1String(kKindHostConfig));
    combo_kind_->setEnabled(create_mode_);
    const int kind_index = combo_kind_->findData(kind);
    combo_kind_->setCurrentIndex(kind_index >= 0 ? kind_index : 0);
    form->addRow(tr("Kind:"), combo_kind_);

    edit_name_ = new QLineEdit(name, this);
    form->addRow(tr("Name:"), edit_name_);

    stack_ = new QStackedWidget(this);
    layout->addWidget(stack_);

    // The credentials page: the users of the profile, one row per user.
    auto* credentials_page = new QWidget(this);
    auto* credentials_layout = new QVBoxLayout(credentials_page);

    list_users_ = new QListWidget(credentials_page);
    credentials_layout->addWidget(list_users_);

    auto* user_buttons = new QHBoxLayout();
    auto* button_add_user = new QPushButton(tr("Add User..."), credentials_page);
    auto* button_remove_user = new QPushButton(tr("Remove User"), credentials_page);
    auto* button_change_password = new QPushButton(tr("Change Password..."), credentials_page);
    user_buttons->addWidget(button_add_user);
    user_buttons->addWidget(button_remove_user);
    user_buttons->addWidget(button_change_password);
    user_buttons->addStretch();
    credentials_layout->addLayout(user_buttons);

    stack_->addWidget(credentials_page);

    // The host_config page: the configuration as JSON text, loadable and saveable as a file.
    auto* config_page = new QWidget(this);
    auto* config_layout = new QVBoxLayout(config_page);

    edit_config_ = new QPlainTextEdit(config_page);
    config_layout->addWidget(edit_config_);

    auto* config_buttons = new QHBoxLayout();
    auto* button_load_config = new QPushButton(tr("Load from File..."), config_page);
    auto* button_save_config = new QPushButton(tr("Save to File..."), config_page);
    config_buttons->addWidget(button_load_config);
    config_buttons->addWidget(button_save_config);
    config_buttons->addStretch();
    config_layout->addLayout(config_buttons);

    stack_->addWidget(config_page);

    auto* button_box =
        new DialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(button_box);

    if (profileKind() == QLatin1String(kKindHostConfig))
    {
        const QJsonObject config = payload.isObject() ? payload.toObject() : emptyConfig();
        edit_config_->setPlainText(
            QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Indented)));
    }
    else
    {
        users_ = RouterProfileParams::usersOfProfile(payload);
    }

    const int page = combo_kind_->currentData().toString() ==
                             QLatin1String(kKindCredentials)
                         ? 0
                         : 1;
    stack_->setCurrentIndex(page);
    rebuildUsersList();

    connect(combo_kind_, &QComboBox::currentIndexChanged,
            this, &RouterProfileEditDialog::onKindChanged);
    connect(button_add_user, &QPushButton::clicked, this, &RouterProfileEditDialog::onAddUserPressed);
    connect(button_remove_user, &QPushButton::clicked,
            this, &RouterProfileEditDialog::onRemoveUserPressed);
    connect(button_change_password, &QPushButton::clicked,
            this, &RouterProfileEditDialog::onChangePasswordPressed);
    connect(button_load_config, &QPushButton::clicked,
            this, &RouterProfileEditDialog::onLoadConfigPressed);
    connect(button_save_config, &QPushButton::clicked,
            this, &RouterProfileEditDialog::onSaveConfigPressed);
    connect(button_box, &QDialogButtonBox::clicked,
            this, &RouterProfileEditDialog::onButtonBoxClicked);
}

//--------------------------------------------------------------------------------------------------
RouterProfileEditDialog::~RouterProfileEditDialog()
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
QString RouterProfileEditDialog::profileKind() const
{
    return combo_kind_->currentData().toString();
}

//--------------------------------------------------------------------------------------------------
QString RouterProfileEditDialog::profileName() const
{
    return edit_name_->text().trimmed();
}

//--------------------------------------------------------------------------------------------------
QJsonValue RouterProfileEditDialog::profilePayload() const
{
    if (profileKind() == QLatin1String(kKindCredentials))
        return QJsonValue(users_);

    return QJsonValue(configObject());
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onKindChanged(int /* index */)
{
    stack_->setCurrentIndex(profileKind() == QLatin1String(kKindCredentials) ? 0 : 1);

    // A new host_config profile starts from an empty system section when the text is still blank.
    if (profileKind() == QLatin1String(kKindHostConfig) &&
        edit_config_->toPlainText().trimmed().isEmpty())
    {
        edit_config_->setPlainText(
            QString::fromUtf8(QJsonDocument(emptyConfig()).toJson(QJsonDocument::Indented)));
    }
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onAddUserPressed()
{
    AutoQPointer<RouterHostUserDialog> dialog(new RouterHostUserDialog(
        0, QString(), static_cast<quint32>(proto::peer::SESSION_TYPE_ALL),
        User::ENABLED, userNames(), QJsonArray(), this));
    if (dialog->exec() != QDialog::Accepted)
        return;

    // A credentials profile carries enabled users only - the router refuses a disabled one.
    if (!(dialog->flags() & User::ENABLED))
    {
        MsgBox::warning(this, tr("A user of a host profile must be enabled."));
        return;
    }

    const RouterUser user = RouterUser::create(dialog->userName(), dialog->password());
    if (!user.isValid())
    {
        MsgBox::warning(this, tr("Failed to create user credentials."));
        return;
    }

    QJsonObject entry;
    entry.insert("name", user.name);
    entry.insert("group", user.group);
    entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
    entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
    entry.insert("sessions", static_cast<qint64>(dialog->sessions()));
    entry.insert("flags", static_cast<qint64>(User::ENABLED));
    users_.append(entry);

    rebuildUsersList();
    list_users_->setCurrentRow(list_users_->count() - 1);
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onRemoveUserPressed()
{
    const int row = list_users_->currentRow();
    if (row < 0 || row >= users_.size())
    {
        MsgBox::warning(this, tr("Select a user first."));
        return;
    }

    users_.removeAt(row);
    rebuildUsersList();
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onChangePasswordPressed()
{
    const int row = list_users_->currentRow();
    if (row < 0 || row >= users_.size())
    {
        MsgBox::warning(this, tr("Select a user first."));
        return;
    }

    const QString name = users_.at(row).toObject().value("name").toString();

    bool ok = false;
    const QString password = QInputDialog::getText(
        this, tr("Change Password"),
        tr("New password for \"%1\":").arg(name),
        QLineEdit::Password, QString(), &ok);

    if (!ok || password.isEmpty())
        return;

    if (!applyUserPassword(name, SecureString(password)))
    {
        MsgBox::warning(this, tr("The profile holds no user named \"%1\".").arg(name));
        return;
    }

    // The dialog says the save is what writes the new pair: until OK is pressed nothing has
    // been sent anywhere.
    rebuildUsersList();
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onLoadConfigPressed()
{
    const QString file_name = QFileDialog::getOpenFileName(
        this, tr("Open host configuration file"),
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        tr("JSON files (*.json);;All files (*)"));
    if (file_name.isEmpty())
        return;

    QFile file(file_name);
    if (!file.open(QIODevice::ReadOnly))
    {
        MsgBox::warning(this, tr("Cannot open file: %1").arg(file.errorString()));
        return;
    }

    QJsonParseError parse_error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject())
    {
        MsgBox::warning(this, tr("Invalid JSON: %1").arg(parse_error.errorString()));
        return;
    }

    edit_config_->setPlainText(QString::fromUtf8(doc.toJson(QJsonDocument::Indented)));
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onSaveConfigPressed()
{
    const QString file_name = QFileDialog::getSaveFileName(
        this, tr("Save host configuration file"),
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
        tr("JSON files (*.json);;All files (*)"));
    if (file_name.isEmpty())
        return;

    QSaveFile file(file_name);
    if (!file.open(QIODevice::WriteOnly))
    {
        MsgBox::warning(this, tr("Cannot open file: %1").arg(file.errorString()));
        return;
    }

    if (file.write(edit_config_->toPlainText().toUtf8()) < 0 || !file.commit())
    {
        MsgBox::warning(this, tr("Cannot write file: %1").arg(file.errorString()));
        return;
    }
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onButtonBoxClicked(QAbstractButton* button)
{
    auto* button_box = qobject_cast<DialogButtonBox*>(sender());
    if (!button_box || button_box->standardButton(button) != QDialogButtonBox::Ok)
    {
        reject();
        return;
    }

    if (profileName().isEmpty())
    {
        MsgBox::warning(this, tr("The profile name can not be empty."));
        edit_name_->setFocus();
        return;
    }

    if (profileKind() == QLatin1String(kKindCredentials))
    {
        if (users_.isEmpty())
        {
            MsgBox::warning(this, tr("A credentials profile must hold at least one user."));
            return;
        }
    }
    else if (!configIsValid())
    {
        MsgBox::warning(this, tr("Not a host configuration (no system/database sections)."));
        return;
    }

    accept();
}

//--------------------------------------------------------------------------------------------------
bool RouterProfileEditDialog::applyUserPassword(const QString& user_name,
                                                const SecureString& password)
{
    // The same recomputation the bulk dialog of phase 3a used: the pair is rebuilt for the
    // group the user already has, the rest of the list is left as it is, and the new password
    // itself is stored nowhere - only the pair it was computed into.
    const QJsonArray changed = RouterProfileParams::usersWithPassword(users_, user_name, password);
    if (changed.isEmpty())
        return false;

    users_ = changed;
    return true;
}

//--------------------------------------------------------------------------------------------------
bool RouterProfileEditDialog::configIsValid() const
{
    const QJsonObject config = configObject();
    return !config.isEmpty() && (config.contains("system") || config.contains("database"));
}

//--------------------------------------------------------------------------------------------------
QJsonObject RouterProfileEditDialog::configObject() const
{
    const QJsonDocument doc =
        QJsonDocument::fromJson(edit_config_->toPlainText().toUtf8());
    return doc.isObject() ? doc.object() : QJsonObject();
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::rebuildUsersList()
{
    list_users_->clear();

    for (const QJsonValue& value : users_)
    {
        const QJsonObject user = value.toObject();
        list_users_->addItem(QStringLiteral("%1 (%2)")
                                 .arg(user.value("name").toString(),
                                      user.value("group").toString()));
    }
}

//--------------------------------------------------------------------------------------------------
QStringList RouterProfileEditDialog::userNames() const
{
    QStringList names;
    for (const QJsonValue& value : users_)
        names.append(value.toObject().value("name").toString());
    return names;
}
