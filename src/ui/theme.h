#pragma once
class QApplication;

namespace cs {

/// The dark look: Fusion with its own colours, and check boxes whose outline stands
/// out in every state, also on a selected row (Fusion's outline is darker than the
/// background, so on a dark one it cannot be seen).
void applyTheme(QApplication& app);

}  // namespace cs
