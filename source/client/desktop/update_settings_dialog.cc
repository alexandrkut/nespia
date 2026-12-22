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

#include "client/desktop/update_settings_dialog.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QLayout>
#include <QLineEdit>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QUrl>

#include "base/build_config.h"
#include "base/logging.h"
#include "client/desktop/ui_update_settings_dialog.h"
#include "client/storage/system_settings.h"
#include "common/desktop/msg_box.h"

namespace {

// The presets of the update server combo, in the order the items are added: the built-in server
// and the public mirror carry the URL they write into the address field; "Custom server" carries
// none and leaves the field as it is.
enum ServerPreset { kServerPresetNespia = 0, kServerPresetGitHub, kServerPresetCustom };

} // namespace

//--------------------------------------------------------------------------------------------------
UpdateSettingsDialog::UpdateSettingsDialog(QWidget* parent)
    : QDialog(parent),
      ui(std::make_unique<Ui::UpdateSettingsDialog>())
{
    LOG(INFO) << "Ctor";
    ui->setupUi(this);

    SystemSettings settings;

    ui->checkbox_check_updates->setChecked(settings.isCheckUpdatesEnabled());

    ui->edit_server->setPlaceholderText(kUpdateServer);
    ui->edit_server->setText(settings.updateServer());

    // The combo mirrors the address field: it offers the two known servers and "Custom server"
    // for anything else, and picking a known server fills the field with its URL. An empty field
    // is the built-in server, so it reads as the nespia preset.
    ui->combo_server_preset->addItem(tr("Nespia.org (default)"), QString(kUpdateServer));
    ui->combo_server_preset->addItem(tr("GitHub"), QString(kMirrorUpdateServer));
    ui->combo_server_preset->addItem(tr("Custom server"));

    const auto apply_preset = [this](int index)
    {
        if (index != kServerPresetCustom)
            ui->edit_server->setText(ui->combo_server_preset->itemData(index).toString());
    };
    const auto sync_preset = [this](const QString& url)
    {
        QString normalized = url.trimmed();
        while (normalized.endsWith(QLatin1Char('/')))
            normalized.chop(1);

        int preset = kServerPresetCustom;
        if (normalized.isEmpty() || normalized == QString(kUpdateServer))
            preset = kServerPresetNespia;
        else if (normalized == QString(kMirrorUpdateServer))
            preset = kServerPresetGitHub;

        const QSignalBlocker blocker(ui->combo_server_preset);
        ui->combo_server_preset->setCurrentIndex(preset);
    };

    connect(ui->combo_server_preset, &QComboBox::currentIndexChanged, this, apply_preset);
    connect(ui->combo_server_preset, &QComboBox::activated, this, apply_preset);
    connect(ui->edit_server, &QLineEdit::textEdited, this, sync_preset);

    sync_preset(ui->edit_server->text());

    ui->combobox_channel->addItem(tr("Stable"), kStableUpdateChannel);
    ui->combobox_channel->addItem(tr("Beta"), kBetaUpdateChannel);
    ui->combobox_channel->addItem(tr("Alpha"), kAlphaUpdateChannel);

    int channel_index = ui->combobox_channel->findData(settings.updateChannel());
    ui->combobox_channel->setCurrentIndex(channel_index >= 0 ? channel_index : 0);

    connect(ui->buttonbox, &QDialogButtonBox::clicked, this, &UpdateSettingsDialog::onButtonBoxClicked);
}

//--------------------------------------------------------------------------------------------------
UpdateSettingsDialog::~UpdateSettingsDialog()
{
    LOG(INFO) << "Dtor";
}

//--------------------------------------------------------------------------------------------------
bool UpdateSettingsDialog::hasHeightForWidth() const
{
    return false;
}

//--------------------------------------------------------------------------------------------------
void UpdateSettingsDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);

    if (event->size().width() != event->oldSize().width())
        fitHeight();
}

//--------------------------------------------------------------------------------------------------
void UpdateSettingsDialog::onButtonBoxClicked(QAbstractButton* button)
{
    if (ui->buttonbox->standardButton(button) != QDialogButtonBox::Ok)
    {
        reject();
        return;
    }

    const QString server = ui->edit_server->text().trimmed();

    if (!server.isEmpty())
    {
        QUrl url(server, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty() ||
            (url.scheme() != "https" && url.scheme() != "http"))
        {
            MsgBox::warning(this, tr("An invalid update server address was entered."));
            ui->edit_server->setFocus();
            ui->edit_server->selectAll();
            return;
        }
    }

    const bool check_updates = ui->checkbox_check_updates->isChecked();
    const QString channel = ui->combobox_channel->currentData().toString();

    LOG(INFO) << "[ACTION] Update settings changed (check:" << check_updates << "server:" << server
              << "channel:" << channel << ")";

    SystemSettings settings;
    settings.setCheckUpdatesEnabled(check_updates);
    settings.setUpdateServer(server);
    settings.setUpdateChannel(channel);

    if (!settings.sync())
    {
        MsgBox::warning(this, tr("Failed to save the update settings."));
        return;
    }

    accept();
}

//--------------------------------------------------------------------------------------------------
void UpdateSettingsDialog::fitHeight()
{
    QLayout* dialog_layout = layout();
    setFixedHeight(dialog_layout->hasHeightForWidth() ?
        dialog_layout->totalHeightForWidth(width()) : sizeHint().height());
}
