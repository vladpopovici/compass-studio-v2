#include "ui/about_dialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSysInfo>
#include <QVBoxLayout>

namespace cs {

AboutDialog::AboutDialog(const QString& drawing, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("About Compass Studio"));
    auto* title = new QLabel(tr("Compass Studio"));
    QFont large = title->font();
    large.setPointSizeF(large.pointSizeF() * 1.6);
    large.setBold(true);
    title->setFont(large);
    auto* what = new QLabel(tr("Viewer and annotation editor for COMPASS pathology slides."));
    what->setWordWrap(true);

    const std::pair<QString, QString> rows[] = {
        {tr("Version"), QApplication::applicationVersion()},
        {tr("Drawing"), drawing},
        {tr("Qt"), QString::fromLatin1(qVersion())},
        {tr("System"), QSysInfo::prettyProductName() + ", " + QSysInfo::currentCpuArchitecture()},
    };
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(16);
    QString all = tr("Compass Studio");
    for (const auto& [name, value] : rows) {
        auto* label = new QLabel(name);
        label->setForegroundRole(QPalette::PlaceholderText);
        auto* text = new QLabel(value);
        text->setTextFormat(Qt::PlainText);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        text->setWordWrap(true);
        form->addRow(label, text);
        all += "\n" + name + ": " + value;
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* copy = buttons->addButton(tr("&Copy"), QDialogButtonBox::ActionRole);
    copy->setToolTip(tr("Copy these details, for a problem report"));
    connect(copy, &QPushButton::clicked, this, [all] { QApplication::clipboard()->setText(all); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(20, 18, 20, 14);
    box->setSpacing(12);
    box->addWidget(title);
    box->addWidget(what);
    box->addLayout(form);
    box->addStretch();
    box->addWidget(buttons);
    resize(420, sizeHint().height());
}

}  // namespace cs
