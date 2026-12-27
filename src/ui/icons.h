#pragma once
#include <QIcon>

namespace cs {

/// The program's own line icons, sharp at every size.
enum class Icon { Select, Shape, Polygon, Freehand, Rectangle, Ellipse, Line, Point, Measure, Undo, Redo, Delete, Add, Close };
QIcon icon(Icon which);
/// A small square of a group's colour.
QIcon swatch(const QColor& color);

}  // namespace cs
