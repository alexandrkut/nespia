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

#include "client/desktop/management/router_host_config_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

#include "base/build_config.h"
#include "base/logging.h"
#include "client/router/router_controller.h"
#include "client/router/router_session.h"
#include "common/desktop/msg_box.h"
#include "proto/router_admin.h"
#include "proto/router_client.h"

namespace {

bool isValidUrl(const QString& url)
{
    if (url.isEmpty())
        return true;
    const QUrl parsed(url, QUrl::StrictMode);
    return parsed.isValid() && !parsed.host().isEmpty() &&
           (parsed.scheme() == "https" || parsed.scheme() == "http");
}

// The presets of the update server combo, in the order the items are added: the built-in server
// and the public mirror carry the URL they write into the address field; "Custom server" carries
// none and leaves the field as it is.
enum ServerPreset { kServerPresetNespia = 0, kServerPresetGitHub, kServerPresetCustom };

} // namespace

//--------------------------------------------------------------------------------------------------
RouterHostConfigDialog::RouterHostConfigDialog(qint64 host_id, QWidget* parent)
    : QDialog(parent),
      host_id_(host_id)
{
    setWindowTitle(tr("Host update configuration"));
    setMinimumWidth(420);

    auto* layout = new QFormLayout(this);

    combo_server_preset_ = new QComboBox(this);
    combo_server_preset_->setObjectName(QStringLiteral("preset_update_server"));
    combo_server_preset_->addItem(tr("Nespia.org (default)"), QString(kUpdateServer));
    combo_server_preset_->addItem(tr("GitHub"), QString(kMirrorUpdateServer));
    combo_server_preset_->addItem(tr("Custom server"));
    layout->addRow(tr("Server preset:"), combo_server_preset_);

    const auto apply_preset = [this](int index)
    {
        if (index == kServerPresetCustom)
            return;
        edit_server_->setText(combo_server_preset_->itemData(index).toString());
    };
    connect(combo_server_preset_, &QComboBox::currentIndexChanged, this, apply_preset);
    connect(combo_server_preset_, &QComboBox::activated, this, apply_preset);

    edit_server_ = new QLineEdit(this);
    edit_server_->setPlaceholderText(tr("https://... (empty = default)"));
    layout->addRow(tr("Server address:"), edit_server_);
    connect(edit_server_, &QLineEdit::textEdited, this, &RouterHostConfigDialog::syncServerPreset);
    syncServerPreset(edit_server_->text());

    combo_channel_ = new QComboBox(this);
    combo_channel_->addItem("stable");
    combo_channel_->addItem("beta");
    combo_channel_->addItem("alpha");
    layout->addRow(tr("Channel:"), combo_channel_);

    check_auto_update_ = new QCheckBox(tr("Auto-update enabled"), this);
    layout->addRow("", check_auto_update_);

    combo_frequency_ = new QComboBox(this);
    combo_frequency_->addItem(tr("Once a day"), 1);
    combo_frequency_->addItem(tr("Once a week"), 7);
    combo_frequency_->addItem(tr("Once a month"), 30);
    combo_frequency_->setCurrentIndex(1);
    layout->addRow(tr("Check frequency:"), combo_frequency_);

    label_status_ = new QLabel(tr("Loading current settings..."), this);
    layout->addRow("", label_status_);

    auto* button_clear = new QPushButton(tr("Clear server"), this);
    layout->addRow(button_clear);

    connect(button_clear, &QPushButton::clicked, this, [this]()
    {
        MsgBox box(QMessageBox::Question,
                   tr("Clear update server"),
                   tr("The host will use the built-in update server of this build.\n\n"
               "The channel, auto-update setting and check frequency are not changed.\n\n"
               "Clear the server?"),
                   QMessageBox::Yes | QMessageBox::No, this);
        box.setDefaultButton(QMessageBox::No);
        if (box.exec() == QMessageBox::Yes)
            clearServer();
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &RouterHostConfigDialog::onApply);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addRow(buttons);

    requestTelemetry();
}

//--------------------------------------------------------------------------------------------------
RouterHostConfigDialog::~RouterHostConfigDialog()
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
void RouterHostConfigDialog::requestTelemetry()
{
    RouterSession* session = RouterController::session();
    if (!session)
    {
        label_status_->setText(tr("No session to router."));
        return;
    }

    session->requestHostTelemetry(host_id_, {this, &RouterHostConfigDialog::onTelemetryReceived});
}

//--------------------------------------------------------------------------------------------------
void RouterHostConfigDialog::onTelemetryReceived(const proto::router::HostTelemetryResult& result)
{
    if (result.error_code() != proto::router::kErrorOk)
    {
        label_status_->setText(tr("Failed to read telemetry: %1").arg(QString::fromStdString(result.error_code())));
        return;
    }

    const QByteArray json = QByteArray::fromStdString(result.json());
    QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject())
    {
        label_status_->setText(tr("Telemetry is not JSON."));
        return;
    }

    const QJsonObject update = doc.object().value("update").toObject();
    if (!update.isEmpty())
    {
        const QString address = update.value("address").toString();
        edit_server_->setText(address);
        syncServerPreset(address);
        check_auto_update_->setChecked(update.value("auto_update").toBool());
        const int frequency_index =
            combo_frequency_->findData(update.value("check_frequency").toInt(7));
        combo_frequency_->setCurrentIndex(frequency_index >= 0 ? frequency_index : 1);
        combo_channel_->setCurrentText(update.value("channel").toString("stable"));
    }

    label_status_->setText(tr("Current settings loaded."));
}

//--------------------------------------------------------------------------------------------------
bool RouterHostConfigDialog::validate() const
{
    if (!isValidUrl(edit_server_->text().trimmed()))
    {
        MsgBox::warning(const_cast<RouterHostConfigDialog*>(this), tr("Invalid server URL."));
        return false;
    }
    return true;
}

//--------------------------------------------------------------------------------------------------
void RouterHostConfigDialog::onApply()
{
    if (!validate())
        return;

    RouterSession* session = RouterController::session();
    if (!session)
    {
        MsgBox::warning(this, tr("No session to router."));
        return;
    }

    QJsonObject params;
    params["update_server"] = edit_server_->text().trimmed();
    params["update_channel"] = combo_channel_->currentText();
    params["auto_update_enabled"] = check_auto_update_->isChecked();
    params["update_check_frequency"] = combo_frequency_->currentData().toInt();

    const QString json = QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
    session->setHostConfig(host_id_, "set_update_config", json.toStdString(),
                          {this, [this](const proto::router::HostResult& result)
                          {
                              applyResult(result);
                          }});
}

//--------------------------------------------------------------------------------------------------
void RouterHostConfigDialog::applyResult(const proto::router::HostResult& result)
{
    if (result.error_code() == proto::router::kErrorOk)
    {
        MsgBox::information(this, tr("Configuration applied successfully."));
        accept();
    }
    else
    {
        MsgBox::warning(this, tr("Failed to apply: %1").arg(QString::fromStdString(result.error_code())));
    }
}

//--------------------------------------------------------------------------------------------------
void RouterHostConfigDialog::clearServer()
{
    edit_server_->clear();
    syncServerPreset(edit_server_->text());
}

//--------------------------------------------------------------------------------------------------
void RouterHostConfigDialog::syncServerPreset(const QString& url)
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
