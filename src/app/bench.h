#pragma once
#include <QString>

#include "ui/main_window.h"

namespace cs {

/// Plays fixed views and pans over the open slide with one annotation store shown,
/// and prints times as JSON (no slide names or paths). `shots`: folder for one
/// picture per view, or empty.
int runBench(MainWindow& window, const QString& shots);

}  // namespace cs
