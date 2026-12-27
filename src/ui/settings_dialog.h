#pragma once
#include <QDialog>

#include "ui/settings.h"

class QComboBox;

namespace cs {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    /// `device` is the graphics device, empty when there is none.
    SettingsDialog(const Settings& settings, const QString& device, QWidget* parent = nullptr);
    Settings settings() const;

private:
    QComboBox* drawing_;
};

}  // namespace cs
