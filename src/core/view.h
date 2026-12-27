#pragma once
#include <cmath>

namespace cs {

/// What the canvas shows: level-0 pixel (x, y) is at its top-left corner and one
/// level-0 pixel covers `scale` device pixels.
struct View {
    double x = 0, y = 0;
    double scale = 1;
    int width = 0, height = 0;  // device pixels

    double right() const { return x + width / scale; }
    double bottom() const { return y + height / scale; }
    double zoom() const { return std::log2(scale); }
};

}  // namespace cs
