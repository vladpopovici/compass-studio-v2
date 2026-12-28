#include "ui/settings_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "ui/help_window.h"

namespace cs {

SettingsDialog::SettingsDialog(const Settings& settings, const QString& device, QWidget* parent)
    : QDialog(parent), drawing_(new QComboBox) {
    setWindowTitle(tr("Settings"));
    drawing_->setObjectName("drawing");
    drawing_->addItem(tr("Automatic"), int(Settings::Drawing::Automatic));
    drawing_->addItem(tr("Graphics card (GPU)"), int(Settings::Drawing::Gpu));
    drawing_->addItem(tr("Processor (CPU)"), int(Settings::Drawing::Cpu));
    if (device.isEmpty()) qobject_cast<QStandardItemModel*>(drawing_->model())->item(1)->setEnabled(false);
    drawing_->setCurrentIndex(drawing_->findData(int(settings.drawing)));

    auto* hint = new QLabel(device.isEmpty() ? tr("No usable graphics card was found, so the processor draws.")
                                             : tr("Automatic uses the graphics card found here: %1.").arg(device.section(" (", 0, 0)));
    hint->setWordWrap(true);
    hint->setForegroundRole(QPalette::PlaceholderText);

    HelpWindow::setTopic(this, "reference.md#settings");
    auto* form = new QFormLayout;
    form->addRow(tr("&Draw with:"), drawing_);
    form->addRow(QString(), hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* all = new QVBoxLayout(this);
    all->addLayout(form);
    all->addStretch();
    all->addWidget(buttons);
    resize(440, sizeHint().height());
}

Settings SettingsDialog::settings() const {
    Settings s;
    s.drawing = Settings::Drawing(drawing_->currentData().toInt());
    return s;
}

}  // namespace cs
