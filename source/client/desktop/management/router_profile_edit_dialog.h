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

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_EDIT_DIALOG_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_EDIT_DIALOG_H

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include "base/crypto/secure_string.h"

class QAbstractButton;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class PasswordEdit;
class QPlainTextEdit;
class QSpinBox;
class QStackedWidget;

class RouterProfileEditDialogTestPeer;

// The editor of one host profile of the router: its name and, by kind, either the list of its
// users or its settings. The dialog sends nothing itself - the caller reads
// profileName() and profilePayload() back and writes them with profile_add or profile_modify,
// the latter built on the version the edit started from.
//
// A credentials profile is edited user by user: a user is added with a typed account (the pair
// is computed from the entered password, which is never stored), edited - the rights, the flag
// of the account and the name, the latter with a new password because the pair belongs to the
// name, so a rename asks for it - removed, or given a new password by re-entering it - the pair
// is recomputed for the group the user already has and the old password is not needed. A
// host_config profile is edited either as a form - the update
// and login settings, each with its own "include" checkbox, only the checked fields go into
// the payload and the host keeps the rest - or as raw JSON, with the file of a host
// configuration loadable into it and saveable from it. The two settings the form does not offer
// (application_shutdown_disabled, preferred_video_capturer) are written by the JSON mode only.
class RouterProfileEditDialog final : public QDialog
{
    Q_OBJECT

public:
    // |kind| is "credentials" or "host_config"; changing it is offered only in create mode.
    // |payload| is the payload of the profile in the shape RouterProfileParams::profilesOf
    // gives it (a users array for credentials, a config object for host_config).
    // |profiles| is the loaded list of the section (for the early user-name check of the
    // add-user dialog) and |profile_id| the profile being edited - empty when creating, so
    // its own names never count as taken by another profile.
    RouterProfileEditDialog(bool create_mode,
                            const QString& kind,
                            const QString& name,
                            const QJsonValue& payload,
                            QWidget* parent,
                            const QJsonArray& profiles = QJsonArray(),
                            const QString& profile_id = QString());
    ~RouterProfileEditDialog() final;

    QString profileKind() const;
    QString profileName() const;
    QJsonValue profilePayload() const;

private slots:
    void onKindChanged(int index);
    void onAddUserPressed();
    void onEditUserPressed();
    void onRemoveUserPressed();
    void onChangePasswordPressed();
    void onConfigModeChanged(int index);
    void onLoadConfigPressed();
    void onSaveConfigPressed();
    void onButtonBoxClicked(QAbstractButton* button);

private:
    bool applyUserPassword(const QString& user_name, const SecureString& password);
    bool configIsValid() const;
    QJsonObject configObject() const;
    void rebuildUsersList();
    QStringList userNames() const;

    // The form mode of the host_config page.
    QJsonObject settingsFromForm() const;
    // What OK writes in Form mode: the keys of the form over the JSON view, so the keys the
    // form cannot show survive an open-and-save (see RouterProfileParams::hostConfigMerged).
    QJsonObject formMergedConfig() const;
    void applySettingsToForm(const QJsonObject& settings);
    void updateFormEditors();
    void syncServerPreset(const QString& url);
    QString formValidationError() const;

    bool create_mode_ = false;
    QJsonArray profiles_;
    QString profile_id_;

    QComboBox* combo_kind_ = nullptr;
    QLineEdit* edit_name_ = nullptr;
    QStackedWidget* stack_ = nullptr;

    QListWidget* list_users_ = nullptr;
    QJsonArray users_;

    QComboBox* combo_config_mode_ = nullptr;
    QStackedWidget* config_stack_ = nullptr;
    QPlainTextEdit* edit_config_ = nullptr;

    // The "include" checkboxes of the form fields, one per key of the payload.
    QCheckBox* check_update_channel_ = nullptr;
    QCheckBox* check_update_server_ = nullptr;
    QCheckBox* check_update_frequency_ = nullptr;
    QCheckBox* check_auto_update_ = nullptr;
    QCheckBox* check_one_time_password_ = nullptr;
    QCheckBox* check_one_time_length_ = nullptr;
    QCheckBox* check_one_time_characters_ = nullptr;
    QCheckBox* check_one_time_expire_ = nullptr;
    QCheckBox* check_connect_confirmation_ = nullptr;
    QCheckBox* check_no_user_action_ = nullptr;
    QCheckBox* check_auto_confirmation_ = nullptr;
    QCheckBox* check_shutdown_disabled_ = nullptr;

    // The value editors beside them.
    QComboBox* combo_update_channel_ = nullptr;
    QLineEdit* edit_update_server_ = nullptr;
    QComboBox* combo_server_preset_ = nullptr;
    QComboBox* combo_update_frequency_ = nullptr;
    QCheckBox* checkbox_auto_update_ = nullptr;
    QCheckBox* checkbox_one_time_password_ = nullptr;
    QSpinBox* spin_one_time_length_ = nullptr;
    QSpinBox* spin_one_time_characters_ = nullptr;
    QSpinBox* spin_one_time_expire_ = nullptr;
    QCheckBox* checkbox_connect_confirmation_ = nullptr;
    QCheckBox* checkbox_no_user_action_ = nullptr;
    QSpinBox* spin_auto_confirmation_ = nullptr;

    // The unlock password of the host settings tab: the checkbox includes the pair, the two
    // fields enter a new one. The originals are the hex pair the form was filled from - kept
    // untouched when the fields stay empty, and emptied into the payload when the checkbox is
    // taken off.
    QCheckBox* check_protect_settings_ = nullptr;
    PasswordEdit* edit_unlock_password_ = nullptr;
    PasswordEdit* edit_unlock_password_repeat_ = nullptr;
    QLabel* label_password_set_hint_ = nullptr;
    QString original_password_hash_;
    QString original_password_salt_;

    friend class RouterProfileEditDialogTestPeer;

    Q_DISABLE_COPY_MOVE(RouterProfileEditDialog)
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_EDIT_DIALOG_H
