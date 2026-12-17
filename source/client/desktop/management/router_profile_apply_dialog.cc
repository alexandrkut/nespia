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

#include "client/desktop/management/router_profile_apply_dialog.h"

#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include "common/desktop/dialog_button_box.h"

namespace {

//--------------------------------------------------------------------------------------------------
// One group of the confirmation: a heading and the list under it. An empty group is not shown.
void addSection(QVBoxLayout* layout, const QString& title, const QStringList& lines)
{
    if (lines.isEmpty())
        return;

    auto* label = new QLabel(title);
    const QFont heading_font = label->font();
    label->setFont(QFont(heading_font.family(), heading_font.pointSize(), QFont::Bold));
    layout->addWidget(label);

    auto* list = new QListWidget();
    list->addItems(lines);
    list->setMaximumHeight(120);
    layout->addWidget(list);
}

} // namespace

//--------------------------------------------------------------------------------------------------
RouterProfileApplyDialog::RouterProfileApplyDialog(
    const QList<RouterProfileDraft::Entry>& ordered_entries,
    const RouterProfileDraft::DescribeContext& context,
    QWidget* parent)
    : QDialog(parent)
{
    // Window-modal on purpose: the section is blocked while the confirmation is up, detached
    // session windows keep working - an application-modal dialog would freeze them too.
    setWindowModality(Qt::WindowModal);
    setWindowTitle(tr("Apply changes"));
    setMinimumSize(640, 480);

    auto* layout = new QVBoxLayout(this);

    const RouterProfileDraft::Summary summary =
        RouterProfileDraft::summarize(ordered_entries, context);

    // The sections go by the kind of profile the change is about - what the reader thinks in,
    // not in the kind of operation - and an empty one is not shown: a draft of flags alone
    // shows one section, a draft of profile edits one or two. The flags have no profile and
    // get their own section at the end.
    addSection(layout, tr("Credentials assignment"), summary.credentials);
    addSection(layout, tr("Settings assignment"), summary.settings);
    addSection(layout, tr("Inheritance"), summary.inheritance);

    auto* button_box =
        new DialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    if (QPushButton* apply_button = button_box->button(QDialogButtonBox::Ok))
        apply_button->setText(tr("Apply"));
    layout->addWidget(button_box);

    connect(button_box, &QDialogButtonBox::clicked,
            this, &RouterProfileApplyDialog::onButtonBoxClicked);
}

//--------------------------------------------------------------------------------------------------
RouterProfileApplyDialog::~RouterProfileApplyDialog()
{
    // Nothing
}

//--------------------------------------------------------------------------------------------------
void RouterProfileApplyDialog::onButtonBoxClicked(QAbstractButton* button)
{
    auto* button_box = qobject_cast<DialogButtonBox*>(sender());
    if (!button_box || button_box->standardButton(button) != QDialogButtonBox::Ok)
    {
        reject();
        return;
    }

    accept();
}
