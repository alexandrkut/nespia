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

#include "client/desktop/management/router_host_bulk_config_dialog.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

#include "base/build_config.h"
#include "common/desktop/msg_box.h"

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
RouterHostBulkConfigDialog::RouterHostBulkConfigDialog(const QString& fleet_summary,
                                                       int host_count,
                                                       const QJsonArray& profile_sources,
                                                       QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Update configuration on hosts"));
    setMinimumWidth(480);

    host_count_ = host_count;

    auto* layout = new QVBoxLayout(this);

    auto* summary = new QLabel(fleet_summary, this);
    summary->setWordWrap(true);
    layout->addWidget(summary);

    if (!profile_sources.isEmpty())
    {
        combo_source_ = new QComboBox(this);
        combo_source_->addItem(tr("Set the fields below"));
        for (const QJsonValue& value : profile_sources)
        {
            const QJsonObject profile = value.toObject();
            combo_source_->addItem(tr("Profile: %1 (v%2)")
                                       .arg(profile.value("name").toString())
                                       .arg(profile.value("version").toInteger()),
                                   profile);
        }
        layout->addWidget(combo_source_);

        connect(combo_source_, &QComboBox::currentIndexChanged,
                this, &RouterHostBulkConfigDialog::updateEditors);
    }

    auto* form = new QFormLayout();
    layout->addLayout(form);

    combo_server_preset_ = new QComboBox(this);
    combo_server_preset_->setObjectName(QStringLiteral("preset_update_server"));
    combo_server_preset_->addItem(tr("Nespia.org (default)"), QString(kUpdateServer));
    combo_server_preset_->addItem(tr("GitHub"), QString(kMirrorUpdateServer));
    combo_server_preset_->addItem(tr("Custom server"));
    form->addRow(tr("Server preset:"), combo_server_preset_);

    const auto apply_preset = [this](int index)
    {
        if (index == kServerPresetCustom)
            return;
        edit_server_->setText(combo_server_preset_->itemData(index).toString());
    };
    connect(combo_server_preset_, &QComboBox::currentIndexChanged, this, apply_preset);
    connect(combo_server_preset_, &QComboBox::activated, this, apply_preset);

    check_server_ = new QCheckBox(tr("Server address:"), this);
    check_server_->setObjectName(QStringLiteral("check_server"));
    edit_server_ = new QLineEdit(this);
    edit_server_->setObjectName(QStringLiteral("editor_update_server"));
    edit_server_->setPlaceholderText(tr("https://... (empty = default)"));
    form->addRow(check_server_, edit_server_);
    connect(edit_server_, &QLineEdit::textEdited, this,
            &RouterHostBulkConfigDialog::syncServerPreset);
    syncServerPreset(edit_server_->text());

    check_channel_ = new QCheckBox(tr("Channel:"), this);
    combo_channel_ = new QComboBox(this);
    combo_channel_->addItem("stable");
    combo_channel_->addItem("beta");
    combo_channel_->addItem("alpha");
    form->addRow(check_channel_, combo_channel_);

    check_auto_ = new QCheckBox(tr("Auto-update:"), this);
    edit_auto_ = new QCheckBox(tr("Enabled"), this);
    form->addRow(check_auto_, edit_auto_);

    check_frequency_ = new QCheckBox(tr("Check frequency:"), this);
    combo_frequency_ = new QComboBox(this);
    combo_frequency_->addItem(tr("Once a day"), 1);
    combo_frequency_->addItem(tr("Once a week"), 7);
    combo_frequency_->addItem(tr("Once a month"), 30);
    combo_frequency_->setCurrentIndex(1);
    form->addRow(check_frequency_, combo_frequency_);

    hint_ = new QLabel(
        tr("Unchecked fields are left unchanged on every host. "
           "A checked field with an empty value resets it to the default."), this);
    hint_->setWordWrap(true);
    layout->addWidget(hint_);

    button_clear_ = new QPushButton(tr("Clear server"), this);
    layout->addWidget(button_clear_);

    connect(button_clear_, &QPushButton::clicked, this, [this]()
    {
        MsgBox box(QMessageBox::Question,
                   tr("Clear update server"),
                   tr("Hosts will use the built-in update server of this build.\n\n"
               "The channel, auto-update setting and check frequency are not changed.\n\n"
               "Hosts to be changed: %1.").arg(host_count_),
                   QMessageBox::Yes | QMessageBox::No, this);
        box.setDefaultButton(QMessageBox::No);
        if (box.exec() == QMessageBox::Yes)
            clearServer();
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::clicked,
            this, &RouterHostBulkConfigDialog::onButtonClicked);

    for (QCheckBox* check : { check_server_, check_channel_,
                              check_auto_, check_frequency_ })
    {
        connect(check, &QCheckBox::toggled,
                this, &RouterHostBulkConfigDialog::updateEditors);
    }

    updateEditors();
}

//--------------------------------------------------------------------------------------------------
RouterHostBulkConfigDialog::~RouterHostBulkConfigDialog()
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
bool RouterHostBulkConfigDialog::changeServer() const { return check_server_->isChecked(); }
QString RouterHostBulkConfigDialog::server() const { return edit_server_->text().trimmed(); }
bool RouterHostBulkConfigDialog::changeChannel() const { return check_channel_->isChecked(); }
QString RouterHostBulkConfigDialog::channel() const { return combo_channel_->currentText(); }
bool RouterHostBulkConfigDialog::changeAutoUpdate() const { return check_auto_->isChecked(); }
bool RouterHostBulkConfigDialog::autoUpdate() const { return edit_auto_->isChecked(); }
bool RouterHostBulkConfigDialog::changeFrequency() const { return check_frequency_->isChecked(); }
int RouterHostBulkConfigDialog::frequency() const { return combo_frequency_->currentData().toInt(); }

//--------------------------------------------------------------------------------------------------
bool RouterHostBulkConfigDialog::fromProfile() const
{
    return combo_source_ && combo_source_->currentIndex() > 0;
}

//--------------------------------------------------------------------------------------------------
QJsonObject RouterHostBulkConfigDialog::profilePayload() const
{
    if (!fromProfile())
        return QJsonObject();

    // The box holds the whole profile the way the list of the router hands it over; the payload
    // is what the run sends.
    return combo_source_->currentData().toJsonObject().value("payload").toObject();
}

//--------------------------------------------------------------------------------------------------
void RouterHostBulkConfigDialog::onButtonClicked(QAbstractButton* button)
{
    auto* button_box = qobject_cast<QDialogButtonBox*>(sender());
    if (!button_box || button_box->standardButton(button) != QDialogButtonBox::Ok)
    {
        reject();
        return;
    }

    if (!validate())
        return;

    accept();
}

//--------------------------------------------------------------------------------------------------
void RouterHostBulkConfigDialog::clearServer()
{
    check_server_->setChecked(true);
    edit_server_->clear();
    syncServerPreset(edit_server_->text());
}

//--------------------------------------------------------------------------------------------------
void RouterHostBulkConfigDialog::syncServerPreset(const QString& url)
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
void RouterHostBulkConfigDialog::updateEditors()
{
    // A profile of the router writes everything it carries: the fields below it are off while it
    // is the source, and come back the way they were when the source is the fields again.
    const bool manual = !fromProfile();

    check_server_->setEnabled(manual);
    check_channel_->setEnabled(manual);
    check_auto_->setEnabled(manual);
    check_frequency_->setEnabled(manual);
    button_clear_->setEnabled(manual);
    hint_->setEnabled(manual);

    edit_server_->setEnabled(manual && check_server_->isChecked());
    combo_server_preset_->setEnabled(manual && check_server_->isChecked());
    combo_channel_->setEnabled(manual && check_channel_->isChecked());
    edit_auto_->setEnabled(manual && check_auto_->isChecked());
    combo_frequency_->setEnabled(manual && check_frequency_->isChecked());
}

//--------------------------------------------------------------------------------------------------
bool RouterHostBulkConfigDialog::validate() const
{
    if (!fromProfile() && changeServer() && !isValidUrl(server()))
    {
        MsgBox::warning(const_cast<RouterHostBulkConfigDialog*>(this),
                        tr("Invalid server URL."));
        return false;
    }
    return true;
}
