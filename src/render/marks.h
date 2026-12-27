#pragma once
#include <cstdint>

#include "core/view.h"
#include "render/scene.h"

namespace cs {

/// Draws the polygons too small for a shape as single pixels, at the centre of their
/// bounding box, into `pixels` (view.width x view.height). Where several share a
/// pixel it shows the group with the most of them there; the first group wins ties.
/// Other pixels are left alone. Returns the number of polygons drawn.
long drawMarks(const Scene& scene, const View& view, uint32_t* pixels);

}  // namespace cs
