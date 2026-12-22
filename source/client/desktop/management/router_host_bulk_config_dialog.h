//
// Aspia Project
// Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_HOST_BULK_CONFIG_DIALOG_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_HOST_BULK_CONFIG_DIALOG_H

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>

class QAbstractButton;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Bulk update-server settings: uniform values for the fleet, but every field has its own
// "change" checkbox. Unchecked fields are omitted from the params, so hosts keep them.
//
// With profiles to offer the dialog also takes its values from a host_config profile of the
// router: the source box at the top switches between the fields below and one profile, and a
// profile writes its whole payload - the checkboxes below it are off. Without profiles the
// source box is not built and the dialog is the one it always was.
class RouterHostBulkConfigDialog final : public QDialog
{
    Q_OBJECT

public:
    // |profile_sources| - the profiles to offer, in the shape RouterProfileParams::profilesOfKind
    // gives ({id, name, version, payload}); an empty array leaves the source out.
    explicit RouterHostBulkConfigDialog(const QString& fleet_summary, int host_count = 0,
                                        const QJsonArray& profile_sources = QJsonArray(),
                                        QWidget* parent = nullptr);
    ~RouterHostBulkConfigDialog() final;

    bool changeServer() const;
    QString server() const;
    bool changeChannel() const;
    QString channel() const;
    bool changeAutoUpdate() const;
    bool autoUpdate() const;
    bool changeFrequency() const;
    int frequency() const;

    // Whether the values come from a profile of the router instead of the fields below, and the
    // payload of that profile. Without profiles to offer fromProfile() is always false.
    bool fromProfile() const;
    QJsonObject profilePayload() const;

private slots:
    void onButtonClicked(QAbstractButton* button);
    void updateEditors();

private:
    bool validate() const;
    void clearServer();
    void syncServerPreset(const QString& url);

    QComboBox* combo_source_ = nullptr;
    QCheckBox* check_server_ = nullptr;
    QLineEdit* edit_server_ = nullptr;
    QComboBox* combo_server_preset_ = nullptr;
    QCheckBox* check_channel_ = nullptr;
    QComboBox* combo_channel_ = nullptr;
    QCheckBox* check_auto_ = nullptr;
    QCheckBox* edit_auto_ = nullptr;
    QCheckBox* check_frequency_ = nullptr;
    QComboBox* combo_frequency_ = nullptr;
    QLabel* hint_ = nullptr;
    QPushButton* button_clear_ = nullptr;

    int host_count_ = 0;

    Q_DISABLE_COPY_MOVE(RouterHostBulkConfigDialog)
};

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_HOST_BULK_CONFIG_DIALOG_H
