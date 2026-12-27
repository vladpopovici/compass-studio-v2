#pragma once
#include <QDialog>

namespace cs {

/// The program's version and what it runs on, as text that can be copied.
class AboutDialog : public QDialog {
    Q_OBJECT
public:
    /// `drawing` says what draws now, e.g. "CPU".
    explicit AboutDialog(const QString& drawing, QWidget* parent = nullptr);
};

}  // namespace cs
