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
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include <climits>

#include "base/auto_qpointer.h"
#include "base/build_config.h"
#include "base/crypto/password_hash.h"
#include "base/crypto/random.h"
#include "base/logging.h"
#include "base/peer/router_user.h"
#include "base/peer/user.h"
#include "client/desktop/management/router_host_user_dialog.h"
#include "client/desktop/management/router_profile_params.h"
#include "common/desktop/dialog_button_box.h"
#include "common/desktop/msg_box.h"
#include "common/desktop/password_edit.h"
#include "proto/peer.h"
#include "proto/router_constants.h"

namespace {

// The kinds of a host profile, as the router keeps them.
const char kKindCredentials[] = "credentials";
const char kKindHostConfig[] = "host_config";

// The presets of the update server combo, in the order the items are added: the built-in server
// and the public mirror carry the URL they write into the address field; "Custom server" carries
// none and leaves the field as it is.
enum ServerPreset { kServerPresetNespia = 0, kServerPresetGitHub, kServerPresetCustom };

// The payload of a new host_config profile: an empty system section the user fills in.
QJsonObject emptyConfig()
{
    return QJsonObject{ { "system", QJsonObject() } };
}

//--------------------------------------------------------------------------------------------------
// Whether an update server address is one the host would store: empty (the built-in server) or
// a valid http(s) URL. The same rule the host applies in apply_full_config.
bool isValidUrl(const QString& url)
{
    if (url.isEmpty())
        return true;

    const QUrl parsed(url, QUrl::StrictMode);
    return parsed.isValid() && !parsed.host().isEmpty() &&
           (parsed.scheme() == "https" || parsed.scheme() == "http");
}

} // namespace

//--------------------------------------------------------------------------------------------------
RouterProfileEditDialog::RouterProfileEditDialog(bool create_mode,
                                                 const QString& kind,
                                                 const QString& name,
                                                 const QJsonValue& payload,
                                                 QWidget* parent,
                                                 const QJsonArray& profiles,
                                                 const QString& profile_id)
    : QDialog(parent),
      create_mode_(create_mode),
      profiles_(profiles),
      profile_id_(profile_id)
{
    // Window-modal, not application-modal: the section that owns this dialog is blocked while
    // it is up, detached session windows keep working.
    setWindowModality(Qt::WindowModal);
    setWindowTitle(create_mode_ ? tr("New Host Profile") : tr("Host Profile"));
    setMinimumSize(560, 600);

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
    auto* button_edit_user = new QPushButton(tr("Edit User..."), credentials_page);
    auto* button_remove_user = new QPushButton(tr("Remove User"), credentials_page);
    auto* button_change_password = new QPushButton(tr("Change Password..."), credentials_page);
    user_buttons->addWidget(button_add_user);
    user_buttons->addWidget(button_edit_user);
    user_buttons->addWidget(button_remove_user);
    user_buttons->addWidget(button_change_password);
    user_buttons->addStretch();
    credentials_layout->addLayout(user_buttons);

    stack_->addWidget(credentials_page);

    // The host_config page: a form of the settings the profile carries, or the configuration as
    // JSON text - the mode combo on top switches between the two stacked pages. The JSON page
    // is the full form of the configuration, loadable and saveable as a file.
    auto* config_page = new QWidget(this);
    auto* config_layout = new QVBoxLayout(config_page);

    combo_config_mode_ = new QComboBox(config_page);
    combo_config_mode_->setObjectName(QStringLiteral("combo_config_mode"));
    combo_config_mode_->addItem(tr("Form"));
    combo_config_mode_->addItem(tr("Advanced mode (JSON)"));
    config_layout->addWidget(combo_config_mode_);

    config_stack_ = new QStackedWidget(config_page);
    config_layout->addWidget(config_stack_);

    // The form page.
    auto* form_page = new QWidget(config_page);
    auto* form_layout = new QVBoxLayout(form_page);

    auto* updates_group = new QGroupBox(tr("Updates"), form_page);
    auto* updates_form = new QFormLayout(updates_group);

    check_update_channel_ = new QCheckBox(tr("Update channel:"), updates_group);
    check_update_channel_->setObjectName(QStringLiteral("include_update_channel"));
    combo_update_channel_ = new QComboBox(updates_group);
    combo_update_channel_->setObjectName(QStringLiteral("editor_update_channel"));
    combo_update_channel_->addItem("stable", QStringLiteral("stable"));
    combo_update_channel_->addItem("beta", QStringLiteral("beta"));
    combo_update_channel_->addItem("alpha", QStringLiteral("alpha"));
    updates_form->addRow(check_update_channel_, combo_update_channel_);

    combo_server_preset_ = new QComboBox(updates_group);
    combo_server_preset_->setObjectName(QStringLiteral("preset_update_server"));
    combo_server_preset_->addItem(tr("Nespia.org (default)"), QString(kUpdateServer));
    combo_server_preset_->addItem(tr("GitHub"), QString(kMirrorUpdateServer));
    combo_server_preset_->addItem(tr("Custom server"));
    updates_form->addRow(tr("Update server preset:"), combo_server_preset_);

    const auto apply_preset = [this](int index)
    {
        if (index == kServerPresetCustom)
            return;
        edit_update_server_->setText(combo_server_preset_->itemData(index).toString());
    };
    connect(combo_server_preset_, &QComboBox::currentIndexChanged, this, apply_preset);
    connect(combo_server_preset_, &QComboBox::activated, this, apply_preset);

    check_update_server_ = new QCheckBox(tr("Update server address:"), updates_group);
    check_update_server_->setObjectName(QStringLiteral("include_update_server"));
    edit_update_server_ = new QLineEdit(updates_group);
    edit_update_server_->setObjectName(QStringLiteral("editor_update_server"));
    edit_update_server_->setPlaceholderText(tr("https://... (empty = built-in)"));
    updates_form->addRow(check_update_server_, edit_update_server_);
    connect(edit_update_server_, &QLineEdit::textEdited, this,
            &RouterProfileEditDialog::syncServerPreset);
    syncServerPreset(edit_update_server_->text());

    check_update_frequency_ = new QCheckBox(tr("Check updates every (days):"), updates_group);
    check_update_frequency_->setObjectName(QStringLiteral("include_update_check_frequency"));
    combo_update_frequency_ = new QComboBox(updates_group);
    combo_update_frequency_->setObjectName(QStringLiteral("editor_update_check_frequency"));
    combo_update_frequency_->addItem(tr("Once a day"), 1);
    combo_update_frequency_->addItem(tr("Once a week"), 7);
    combo_update_frequency_->addItem(tr("Once a month"), 30);
    combo_update_frequency_->setCurrentIndex(1);
    updates_form->addRow(check_update_frequency_, combo_update_frequency_);

    check_auto_update_ = new QCheckBox(tr("Auto-update:"), updates_group);
    check_auto_update_->setObjectName(QStringLiteral("include_auto_update_enabled"));
    checkbox_auto_update_ = new QCheckBox(tr("Enabled"), updates_group);
    checkbox_auto_update_->setObjectName(QStringLiteral("editor_auto_update_enabled"));
    updates_form->addRow(check_auto_update_, checkbox_auto_update_);

    form_layout->addWidget(updates_group);

    auto* login_group = new QGroupBox(tr("Login"), form_page);
    auto* login_form = new QFormLayout(login_group);

    check_one_time_password_ = new QCheckBox(tr("One-time password:"), login_group);
    check_one_time_password_->setObjectName(QStringLiteral("include_one_time_password"));
    checkbox_one_time_password_ = new QCheckBox(tr("Enabled"), login_group);
    checkbox_one_time_password_->setObjectName(QStringLiteral("editor_one_time_password"));
    login_form->addRow(check_one_time_password_, checkbox_one_time_password_);

    check_one_time_length_ = new QCheckBox(tr("Password length:"), login_group);
    check_one_time_length_->setObjectName(QStringLiteral("include_one_time_password_length"));
    spin_one_time_length_ = new QSpinBox(login_group);
    spin_one_time_length_->setObjectName(QStringLiteral("editor_one_time_password_length"));
    spin_one_time_length_->setRange(0, 1000);
    spin_one_time_length_->setValue(12);
    login_form->addRow(check_one_time_length_, spin_one_time_length_);

    check_one_time_characters_ =
        new QCheckBox(tr("Characters:"), login_group);
    check_one_time_characters_->setObjectName(
        QStringLiteral("include_one_time_password_characters"));
    spin_one_time_characters_ = new QSpinBox(login_group);
    spin_one_time_characters_->setObjectName(
        QStringLiteral("editor_one_time_password_characters"));
    spin_one_time_characters_->setRange(0, INT_MAX);
    login_form->addRow(check_one_time_characters_, spin_one_time_characters_);

    check_one_time_expire_ = new QCheckBox(tr("Password lifetime (ms):"), login_group);
    check_one_time_expire_->setObjectName(QStringLiteral("include_one_time_password_expire"));
    spin_one_time_expire_ = new QSpinBox(login_group);
    spin_one_time_expire_->setObjectName(QStringLiteral("editor_one_time_password_expire"));
    spin_one_time_expire_->setRange(0, INT_MAX);
    login_form->addRow(check_one_time_expire_, spin_one_time_expire_);

    check_connect_confirmation_ = new QCheckBox(tr("Connection confirmation:"), login_group);
    check_connect_confirmation_->setObjectName(QStringLiteral("include_connect_confirmation"));
    checkbox_connect_confirmation_ = new QCheckBox(tr("Require confirmation"), login_group);
    checkbox_connect_confirmation_->setObjectName(
        QStringLiteral("editor_connect_confirmation"));
    login_form->addRow(check_connect_confirmation_, checkbox_connect_confirmation_);

    check_no_user_action_ = new QCheckBox(tr("No user action:"), login_group);
    check_no_user_action_->setObjectName(QStringLiteral("include_no_user_action"));
    checkbox_no_user_action_ = new QCheckBox(tr("Reject connection"), login_group);
    checkbox_no_user_action_->setObjectName(QStringLiteral("editor_no_user_action"));
    login_form->addRow(check_no_user_action_, checkbox_no_user_action_);

    check_auto_confirmation_ =
        new QCheckBox(tr("Auto-confirmation (sec):"), login_group);
    check_auto_confirmation_->setObjectName(
        QStringLiteral("include_auto_confirmation_interval"));
    spin_auto_confirmation_ = new QSpinBox(login_group);
    spin_auto_confirmation_->setObjectName(
        QStringLiteral("editor_auto_confirmation_interval"));
    spin_auto_confirmation_->setRange(0, INT_MAX / 1000);
    login_form->addRow(check_auto_confirmation_, spin_auto_confirmation_);

    form_layout->addWidget(login_group);

    auto* behavior_group = new QGroupBox(tr("Behavior"), form_page);
    auto* behavior_layout = new QVBoxLayout(behavior_group);

    // One checkbox, both the inclusion and the value: checked writes
    // application_shutdown_disabled=true, unchecked writes nothing at all - the host keeps
    // whatever it has, exactly as a profile that never mentions the key. (An explicit false
    // remains available in the JSON mode.)
    check_shutdown_disabled_ = new QCheckBox(tr("Disable host shutdown"), behavior_group);
    check_shutdown_disabled_->setObjectName(
        QStringLiteral("include_application_shutdown_disabled"));
    behavior_layout->addWidget(check_shutdown_disabled_);

    form_layout->addWidget(behavior_group);

    auto* protection_group = new QGroupBox(tr("Protection"), form_page);
    auto* protection_form = new QFormLayout(protection_group);

    check_protect_settings_ =
        new QCheckBox(tr("Protect host settings with password"), protection_group);
    check_protect_settings_->setObjectName(QStringLiteral("protect_settings"));
    protection_form->addRow(check_protect_settings_);

    label_password_set_hint_ = new QLabel(
        tr("A password is already set. Enter a new password to change it."), protection_group);
    label_password_set_hint_->setWordWrap(true);
    label_password_set_hint_->setVisible(false);
    protection_form->addRow(label_password_set_hint_);

    edit_unlock_password_ = new PasswordEdit(protection_group);
    edit_unlock_password_->setObjectName(QStringLiteral("editor_unlock_password"));
    protection_form->addRow(tr("New password:"), edit_unlock_password_);

    edit_unlock_password_repeat_ = new PasswordEdit(protection_group);
    edit_unlock_password_repeat_->setObjectName(
        QStringLiteral("editor_unlock_password_repeat"));
    protection_form->addRow(tr("Repeat password:"), edit_unlock_password_repeat_);

    form_layout->addWidget(protection_group);

    auto* form_hint = new QLabel(
        tr("Fields not listed here are not written by the form. Use the advanced mode (JSON) "
           "for them."),
        form_page);
    form_hint->setWordWrap(true);
    form_layout->addWidget(form_hint);

    config_stack_->addWidget(form_page);

    // The JSON page.
    auto* json_page = new QWidget(config_page);
    auto* json_layout = new QVBoxLayout(json_page);

    edit_config_ = new QPlainTextEdit(json_page);
    json_layout->addWidget(edit_config_);

    auto* config_buttons = new QHBoxLayout();
    auto* button_load_config = new QPushButton(tr("Load from File..."), json_page);
    auto* button_save_config = new QPushButton(tr("Save to File..."), json_page);
    config_buttons->addWidget(button_load_config);
    config_buttons->addWidget(button_save_config);
    config_buttons->addStretch();
    json_layout->addLayout(config_buttons);

    config_stack_->addWidget(json_page);

    stack_->addWidget(config_page);

    auto* button_box =
        new DialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(button_box);

    if (profileKind() == QLatin1String(kKindHostConfig))
    {
        const QJsonObject config = payload.isObject() ? payload.toObject() : emptyConfig();
        edit_config_->setPlainText(
            QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Indented)));

        // The form opens filled from the payload: the keys it carries stand checked.
        QJsonObject settings;
        if (RouterProfileParams::hostConfigToSettings(config, &settings))
            applySettingsToForm(settings);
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
    connect(combo_config_mode_, &QComboBox::currentIndexChanged,
            this, &RouterProfileEditDialog::onConfigModeChanged);
    for (QCheckBox* check : { check_update_channel_, check_update_server_,
                              check_update_frequency_, check_auto_update_,
                              check_one_time_password_, check_one_time_length_,
                              check_one_time_characters_, check_one_time_expire_,
                              check_connect_confirmation_, check_no_user_action_,
                              check_auto_confirmation_, check_protect_settings_,
                              checkbox_one_time_password_,
                              checkbox_connect_confirmation_ })
    {
        connect(check, &QCheckBox::toggled, this, &RouterProfileEditDialog::updateFormEditors);
    }
    updateFormEditors();
    connect(button_add_user, &QPushButton::clicked, this, &RouterProfileEditDialog::onAddUserPressed);
    connect(button_edit_user, &QPushButton::clicked, this, &RouterProfileEditDialog::onEditUserPressed);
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

    // Open at the size of the content. The first show of a window that was never resized goes
    // through QWidget::adjustSize(), which caps the window at 2/3 of the screen
    // (QWidgetPrivate::adjustedSize()) - less than the form of this dialog needs on common
    // screens, so the window used to open shorter than its content and the layout crushed the
    // fields (the spin boxes of the Login group down to a few pixels) until the window was
    // resized by hand. Setting the size here marks the widget resized, so the first show keeps
    // it; it is bounded by the screen so the window never grows past it.
    if (const QScreen* screen = QGuiApplication::primaryScreen())
        resize(sizeHint().boundedTo(screen->availableGeometry().size()));
    else
        resize(sizeHint());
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

    if (combo_config_mode_->currentIndex() == 0)
        return QJsonValue(formMergedConfig());

    return QJsonValue(configObject());
}

//--------------------------------------------------------------------------------------------------
QJsonObject RouterProfileEditDialog::formMergedConfig() const
{
    // The JSON view holds the payload the dialog was opened with - and whatever was typed in
    // the JSON mode - so it is the base the form writes over: the form's keys win or leave, the
    // keys the form does not show stay.
    QJsonObject base;
    const QJsonDocument doc = QJsonDocument::fromJson(edit_config_->toPlainText().toUtf8());
    if (doc.isObject())
        base = doc.object();

    return RouterProfileParams::hostConfigMerged(
        base, RouterProfileParams::hostConfigFromSettings(settingsFromForm()));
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
        applySettingsToForm(QJsonObject());
    }
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onAddUserPressed()
{
    // The names the other credentials profiles already hold ride along into the add-user
    // dialog, so a taken name is refused at its OK button - with the holding profile named -
    // instead of at the save of this profile. The loaded list is all there is to check
    // against; a race is still caught by the router at the save, as before.
    AutoQPointer<RouterHostUserDialog> dialog(new RouterHostUserDialog(
        0, QString(), static_cast<quint32>(proto::peer::SESSION_TYPE_ALL),
        User::ENABLED, userNames(), QJsonArray(), this,
        RouterProfileParams::takenUserNames(profiles_, profile_id_)));
    if (dialog->exec() != QDialog::Accepted)
        return;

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
    entry.insert("flags", static_cast<qint64>(dialog->flags()));
    users_.append(entry);

    rebuildUsersList();
    list_users_->setCurrentRow(list_users_->count() - 1);
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onEditUserPressed()
{
    const int row = list_users_->currentRow();
    if (row < 0 || row >= users_.size())
    {
        MsgBox::warning(this, tr("Select a user first."));
        return;
    }

    const QJsonObject current = users_.at(row).toObject();

    AutoQPointer<RouterHostUserDialog> dialog(new RouterHostUserDialog(
        row + 1, current.value("name").toString(),
        static_cast<quint32>(current.value("sessions").toInteger()),
        static_cast<quint32>(current.value("flags").toInteger()),
        userNames(), QJsonArray(), this,
        RouterProfileParams::takenUserNames(profiles_, profile_id_)));
    if (dialog->exec() != QDialog::Accepted)
        return;

    QJsonObject entry = current;
    entry.insert("name", dialog->userName());
    entry.insert("sessions", static_cast<qint64>(dialog->sessions()));
    entry.insert("flags", static_cast<qint64>(dialog->flags()));

    QJsonArray updated = users_;
    updated.replace(row, entry);

    if (dialog->passwordChanged())
    {
        // The pair for the new name (and password) is computed in the group the user already has;
        // changing the name without a new password is refused by the dialog itself.
        updated = RouterProfileParams::usersWithPassword(
            updated, entry.value("name").toString(), dialog->password());
        if (updated.isEmpty())
        {
            MsgBox::warning(this, tr("Failed to create user credentials."));
            return;
        }
    }

    users_ = updated;
    rebuildUsersList();
    list_users_->setCurrentRow(row);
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

    // Two fields and the same checks the add-user dialog applies to a new password - the
    // length, the match of the pair, and the safety question - in the same words. Nothing is
    // recomputed until the pair passes.
    AutoQPointer<QDialog> dialog(new QDialog(this));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(tr("Change Password"));

    auto* dialog_layout = new QFormLayout(dialog);

    auto* edit_new_password = new PasswordEdit(dialog);
    dialog_layout->addRow(tr("New password:"), edit_new_password);

    auto* edit_repeat_password = new PasswordEdit(dialog);
    dialog_layout->addRow(tr("New password (repeat):"), edit_repeat_password);

    auto* button_box =
        new DialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    dialog_layout->addRow(button_box);

    SecureString new_password;

    connect(button_box, &QDialogButtonBox::clicked, dialog.get(),
            [box = button_box, dialog = dialog.get(), edit_new_password,
             edit_repeat_password, &new_password](QAbstractButton* button)
    {
        if (box->standardButton(button) != QDialogButtonBox::Ok)
        {
            dialog->reject();
            return;
        }

        const SecureString password = edit_new_password->password();
        const SecureString password_repeat = edit_repeat_password->password();

        switch (RouterProfileParams::checkPasswordPair(password, password_repeat))
        {
            case RouterProfileParams::PasswordIssue::MISMATCH:
            {
                MsgBox::warning(dialog, tr("The passwords you entered do not match."));
                edit_new_password->selectAll();
                edit_new_password->setFocus();
                return;
            }
            case RouterProfileParams::PasswordIssue::TOO_SHORT:
            {
                MsgBox::warning(dialog,
                    tr("The password can not be shorter than %n characters.",
                       "", static_cast<int>(User::kMinPasswordLength)));
                edit_new_password->selectAll();
                edit_new_password->setFocus();
                return;
            }
            case RouterProfileParams::PasswordIssue::TOO_LONG:
            {
                MsgBox::warning(dialog,
                    tr("The password can not be longer than %n characters.",
                       "", static_cast<int>(User::kMaxPasswordLength)));
                edit_new_password->selectAll();
                edit_new_password->setFocus();
                return;
            }
            case RouterProfileParams::PasswordIssue::UNSAFE:
            {
                QString unsafe =
                    tr("Password you entered does not meet the security requirements!");

                QString safe =
                    tr("The password must contain lowercase and uppercase characters, "
                       "numbers and should not be shorter than %n characters.",
                       "", static_cast<int>(User::kSafePasswordLength));

                QString question = tr("Do you want to enter a different password?");

                AutoQPointer<MsgBox> message_box(new MsgBox(MsgBox::Warning,
                    tr("Warning"),
                    QString("<b>%1</b><br/>%2<br/>%3").arg(unsafe, safe, question),
                    MsgBox::Yes | MsgBox::No,
                    dialog));

                if (message_box->exec() == MsgBox::Yes)
                {
                    edit_new_password->clear();
                    edit_repeat_password->clear();
                    edit_new_password->setFocus();
                    return;
                }
                break;
            }
            case RouterProfileParams::PasswordIssue::NONE:
            {
                break;
            }
        }

        new_password = password;
        dialog->accept();
    });

    if (dialog->exec() != QDialog::Accepted)
        return;

    if (!applyUserPassword(name, new_password))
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

    // The name is unique on the router whatever the kind - the same rule the storage stores
    // by, checked here first so the user hears it before the dialog closes and the draft
    // stages it. A profile being edited does not count against itself.
    const QString conflicting = RouterProfileParams::conflictingProfileNameForProfileName(
        profiles_, profileName(), profile_id_);
    if (!conflicting.isEmpty())
    {
        MsgBox::warning(this, RouterProfileParams::profileErrorText(
            proto::router::kErrorAlreadyExists));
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
    else if (combo_config_mode_->currentIndex() == 0)
    {
        const QString error = formValidationError();
        if (!error.isEmpty())
        {
            MsgBox::warning(this, error);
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
    if (combo_config_mode_ && combo_config_mode_->currentIndex() == 0)
        return formValidationError().isEmpty();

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
QJsonObject RouterProfileEditDialog::settingsFromForm() const
{
    QJsonObject settings;

    if (check_update_channel_->isChecked())
        settings.insert("update_channel", combo_update_channel_->currentData().toString());
    if (check_update_server_->isChecked())
        settings.insert("update_server", edit_update_server_->text().trimmed());
    if (check_update_frequency_->isChecked())
    {
        settings.insert("update_check_frequency",
                        combo_update_frequency_->currentData().toInt());
    }
    if (check_auto_update_->isChecked())
        settings.insert("auto_update_enabled", checkbox_auto_update_->isChecked());

    if (check_one_time_password_->isChecked())
        settings.insert("one_time_password", checkbox_one_time_password_->isChecked());

    // The fields of the one-time password stand only while it is enabled - the same gating the
    // host's own dialog applies to its editors.
    if (checkbox_one_time_password_->isChecked())
    {
        if (check_one_time_length_->isChecked())
            settings.insert("one_time_password_length", spin_one_time_length_->value());
        if (check_one_time_characters_->isChecked())
        {
            settings.insert("one_time_password_characters",
                            spin_one_time_characters_->value());
        }
        if (check_one_time_expire_->isChecked())
            settings.insert("one_time_password_expire", spin_one_time_expire_->value());
    }

    if (check_connect_confirmation_->isChecked())
    {
        settings.insert("connect_confirmation", checkbox_connect_confirmation_->isChecked());
    }

    if (check_no_user_action_->isChecked())
    {
        settings.insert("no_user_action", checkbox_no_user_action_->isChecked() ? 1 : 0);
    }

    // The interval goes out under the same gates its own editors stand behind (see
    // updateFormEditors): the confirmation is part of the profile and is required, and the
    // interval itself is checked for. Gating it on the value of the "Require confirmation"
    // box instead let an interval travel without the confirmation it configures - the box is
    // only disabled when the confirmation is not included, its state is not reset.
    if (check_connect_confirmation_->isChecked() &&
        checkbox_connect_confirmation_->isChecked() &&
        check_auto_confirmation_->isChecked())
    {
        settings.insert("auto_confirmation_interval", spin_auto_confirmation_->value());
    }

    if (check_shutdown_disabled_->isChecked())
        settings.insert("application_shutdown_disabled", true);

    // The unlock password: computed here, from the entered password, the same way the host
    // dialog computes it - a fresh 256-byte salt and the SCRYPT hash from base. The open
    // password never reaches the settings map.
    if (check_protect_settings_->isChecked())
    {
        const SecureString password = edit_unlock_password_->password();
        const SecureString password_repeat = edit_unlock_password_repeat_->password();

        if (password.isEmpty() && password_repeat.isEmpty() &&
            !original_password_hash_.isEmpty() && !original_password_salt_.isEmpty())
        {
            // Kept as it was: the protection stands, the password is not re-entered.
            settings.insert("password_hash", original_password_hash_);
            settings.insert("password_hash_salt", original_password_salt_);
        }
        else
        {
            const QByteArray salt = Random::byteArray(256);
            const QByteArray hash = PasswordHash::hash(PasswordHash::SCRYPT, password, salt);
            settings.insert("password_hash", QString::fromLatin1(hash.toHex()));
            settings.insert("password_hash_salt", QString::fromLatin1(salt.toHex()));
        }
    }
    else if (!original_password_hash_.isEmpty() || !original_password_salt_.isEmpty())
    {
        // Taken off: both keys empty, the way the host's own clear writes them.
        settings.insert("password_hash", QString());
        settings.insert("password_hash_salt", QString());
    }

    return settings;
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::applySettingsToForm(const QJsonObject& settings)
{
    const auto present = [&settings](const char* key) { return settings.contains(key); };

    check_update_channel_->setChecked(present("update_channel"));
    if (present("update_channel"))
    {
        const QString channel = settings.value("update_channel").toString();
        int index = combo_update_channel_->findData(channel);
        if (index < 0)
        {
            combo_update_channel_->addItem(channel, channel);
            index = combo_update_channel_->count() - 1;
        }
        combo_update_channel_->setCurrentIndex(index);
    }

    check_update_server_->setChecked(present("update_server"));
    if (present("update_server"))
        edit_update_server_->setText(settings.value("update_server").toString());
    syncServerPreset(edit_update_server_->text());

    check_update_frequency_->setChecked(present("update_check_frequency"));
    if (present("update_check_frequency"))
    {
        const int frequency = settings.value("update_check_frequency").toInt();
        int index = combo_update_frequency_->findData(frequency);
        if (index < 0)
        {
            // A value the host would refuse: keep it visible so the validation can say so
            // instead of silently changing it to a valid one.
            combo_update_frequency_->addItem(QString::number(frequency), frequency);
            index = combo_update_frequency_->count() - 1;
        }
        combo_update_frequency_->setCurrentIndex(index);
    }

    check_auto_update_->setChecked(present("auto_update_enabled"));
    if (present("auto_update_enabled"))
        checkbox_auto_update_->setChecked(settings.value("auto_update_enabled").toBool());

    check_one_time_password_->setChecked(present("one_time_password"));
    if (present("one_time_password"))
        checkbox_one_time_password_->setChecked(settings.value("one_time_password").toBool());

    check_one_time_length_->setChecked(present("one_time_password_length"));
    if (present("one_time_password_length"))
    {
        spin_one_time_length_->setValue(
            static_cast<int>(settings.value("one_time_password_length").toInteger()));
    }

    check_one_time_characters_->setChecked(present("one_time_password_characters"));
    if (present("one_time_password_characters"))
    {
        spin_one_time_characters_->setValue(
            static_cast<int>(settings.value("one_time_password_characters").toInteger()));
    }

    check_one_time_expire_->setChecked(present("one_time_password_expire"));
    if (present("one_time_password_expire"))
    {
        spin_one_time_expire_->setValue(
            static_cast<int>(settings.value("one_time_password_expire").toInteger()));
    }

    check_connect_confirmation_->setChecked(present("connect_confirmation"));
    if (present("connect_confirmation"))
    {
        checkbox_connect_confirmation_->setChecked(
            settings.value("connect_confirmation").toBool());
    }

    check_no_user_action_->setChecked(present("no_user_action"));
    if (present("no_user_action"))
        checkbox_no_user_action_->setChecked(settings.value("no_user_action").toInt() == 1);

    check_auto_confirmation_->setChecked(present("auto_confirmation_interval"));
    if (present("auto_confirmation_interval"))
    {
        spin_auto_confirmation_->setValue(
            static_cast<int>(settings.value("auto_confirmation_interval").toInteger()));
    }

    check_shutdown_disabled_->setChecked(
        settings.value("application_shutdown_disabled").toBool());

    original_password_hash_ = settings.value("password_hash").toString();
    original_password_salt_ = settings.value("password_hash_salt").toString();
    check_protect_settings_->setChecked(!original_password_hash_.isEmpty() &&
                                        !original_password_salt_.isEmpty());
    edit_unlock_password_->setPassword(SecureString());
    edit_unlock_password_repeat_->setPassword(SecureString());
    label_password_set_hint_->setVisible(check_protect_settings_->isChecked());

    updateFormEditors();
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::updateFormEditors()
{
    combo_update_channel_->setEnabled(check_update_channel_->isChecked());
    edit_update_server_->setEnabled(check_update_server_->isChecked());
    combo_server_preset_->setEnabled(check_update_server_->isChecked());
    combo_update_frequency_->setEnabled(check_update_frequency_->isChecked());
    checkbox_auto_update_->setEnabled(check_auto_update_->isChecked());
    checkbox_one_time_password_->setEnabled(check_one_time_password_->isChecked());

    const bool one_time_enabled = check_one_time_password_->isChecked() &&
                                  checkbox_one_time_password_->isChecked();
    check_one_time_length_->setEnabled(one_time_enabled);
    check_one_time_characters_->setEnabled(one_time_enabled);
    check_one_time_expire_->setEnabled(one_time_enabled);
    spin_one_time_length_->setEnabled(one_time_enabled && check_one_time_length_->isChecked());
    spin_one_time_characters_->setEnabled(one_time_enabled &&
                                          check_one_time_characters_->isChecked());
    spin_one_time_expire_->setEnabled(one_time_enabled && check_one_time_expire_->isChecked());

    checkbox_connect_confirmation_->setEnabled(check_connect_confirmation_->isChecked());
    checkbox_no_user_action_->setEnabled(check_no_user_action_->isChecked());

    const bool confirmation_enabled = check_connect_confirmation_->isChecked() &&
                                      checkbox_connect_confirmation_->isChecked();
    check_auto_confirmation_->setEnabled(confirmation_enabled);
    spin_auto_confirmation_->setEnabled(confirmation_enabled &&
                                        check_auto_confirmation_->isChecked());

    edit_unlock_password_->setEnabled(check_protect_settings_->isChecked());
    edit_unlock_password_repeat_->setEnabled(check_protect_settings_->isChecked());
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::syncServerPreset(const QString& url)
{
    // The combo mirrors the address field. An empty field is the built-in server, so it reads as
    // the nespia preset; an address that is not one of the two known ones is a custom server.
    // Trailing slashes do not tell a known address apart - UpdateChecker strips them too.
    QString normalized = url.trimmed();
    while (normalized.endsWith(QLatin1Char('/')))
        normalized.chop(1);

    int preset = kServerPresetCustom;
    if (normalized.isEmpty() || normalized == QString(kUpdateServer))
        preset = kServerPresetNespia;
    else if (normalized == QString(kMirrorUpdateServer))
        preset = kServerPresetGitHub;

    const QSignalBlocker blocker(combo_server_preset_);
    combo_server_preset_->setCurrentIndex(preset);
}

//--------------------------------------------------------------------------------------------------
QString RouterProfileEditDialog::formValidationError() const
{
    const QJsonObject settings = settingsFromForm();

    if (settings.isEmpty())
        return tr("Select at least one field to include in the host profile.");

    const RouterProfileParams::HostConfigSettingsError settings_error =
        RouterProfileParams::checkHostConfigSettings(settings);
    if (settings_error != RouterProfileParams::HostConfigSettingsError::kNone)
    {
        // Every refusal gets its own words, named after the rule that refused it. The old
        // reply blamed the check frequency for everything else too - including a password
        // pair this dialog cannot save at all - which sent the user looking in the wrong
        // place for a problem that is not there.
        using Error = RouterProfileParams::HostConfigSettingsError;

        switch (settings_error)
        {
            case Error::kUpdateCheckFrequency:
                return tr("The check frequency can be 1, 7 or 30 days.");

            case Error::kOneTimePasswordLength:
                return tr("The one-time password length cannot be negative.");

            case Error::kOneTimePasswordCharacters:
                return tr("The number of one-time password characters cannot be negative.");

            case Error::kOneTimePasswordExpire:
                return tr("The one-time password lifetime must be greater than zero.");

            case Error::kAutoConfirmationInterval:
                return tr("The connection confirmation interval cannot be negative.");

            case Error::kPasswordPairIncomplete:
                return tr("The protection password and its salt must be set together.");

            case Error::kPasswordPairFormat:
                return tr(
                    "The protection password hash and salt are not in the format "
                    "the host writes.");

            case Error::kNone:
            case Error::kEmpty:
            default:
                break;
        }

        // Nothing above names it: an empty settings map is answered at the top of this
        // function, so this is a refusal no rule of the dialog repeats.
        return tr("Select at least one field to include in the host profile.");
    }

    if (settings.contains("update_server") &&
        !isValidUrl(settings.value("update_server").toString()))
    {
        return tr("Invalid update server URL.");
    }

    // The unlock password, by the host's own rules: non-empty and repeated exactly - nothing
    // about length or composition. Both fields empty is fine only when a password is already
    // set in the profile being edited (it is then kept as it stands).
    if (check_protect_settings_->isChecked())
    {
        const SecureString password = edit_unlock_password_->password();
        const SecureString password_repeat = edit_unlock_password_repeat_->password();

        if (password.isEmpty() && password_repeat.isEmpty())
        {
            if (original_password_hash_.isEmpty() && original_password_salt_.isEmpty())
                return tr("Password cannot be empty.");
        }
        else if (password != password_repeat)
        {
            return tr("The passwords you entered do not match.");
        }
    }

    return QString();
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::onConfigModeChanged(int index)
{
    if (index == 1)
    {
        // To the JSON: what OK would write - the form's keys over the view - so a key the form
        // does not show is not lost by the switch.
        const QJsonObject config = formMergedConfig();
        edit_config_->setPlainText(
            QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Indented)));
        config_stack_->setCurrentIndex(1);
        return;
    }

    // To the form: parse the text first; what does not parse stays in the JSON mode.
    const QJsonDocument doc =
        QJsonDocument::fromJson(edit_config_->toPlainText().toUtf8());
    if (!doc.isObject())
    {
        MsgBox::warning(this, tr("Not a host configuration (no system/database sections)."));
        const QSignalBlocker blocker(combo_config_mode_);
        combo_config_mode_->setCurrentIndex(1);
        return;
    }

    QJsonObject settings;
    if (!RouterProfileParams::hostConfigToSettings(doc.object(), &settings))
    {
        MsgBox::warning(this, tr("Not a host configuration (no system/database sections)."));
        const QSignalBlocker blocker(combo_config_mode_);
        combo_config_mode_->setCurrentIndex(1);
        return;
    }

    applySettingsToForm(settings);
    config_stack_->setCurrentIndex(0);
}

//--------------------------------------------------------------------------------------------------
void RouterProfileEditDialog::rebuildUsersList()
{
    list_users_->clear();

    for (const QJsonValue& value : users_)
    {
        list_users_->addItem(RouterProfileParams::userListLabel(value.toObject()));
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
