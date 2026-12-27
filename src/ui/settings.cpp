#include "ui/settings.h"

#include <QSettings>

namespace cs {

Settings Settings::load() {
    Settings s;
    const QString drawing = QSettings().value("drawing").toString();
    if (drawing == "gpu") s.drawing = Drawing::Gpu;
    if (drawing == "cpu") s.drawing = Drawing::Cpu;
    return s;
}

void Settings::save() const {
    QSettings().setValue("drawing", drawing == Drawing::Gpu ? "gpu" : drawing == Drawing::Cpu ? "cpu" : "automatic");
}

}  // namespace cs
