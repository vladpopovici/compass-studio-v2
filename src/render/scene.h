#pragma once
#include <cstdint>
#include <vector>

#include "annot/polygon_set.h"

namespace cs {

/// One visible annotation group. Later ones are drawn over earlier ones.
struct GroupLayer {
    PolygonSetPtr polygons;
    uint32_t color = 0xffffffff;  // 0xffRRGGBB
    float fillOpacity = 0.3f;     // 0: outlines only
};

struct SceneStyle {
    uint32_t background = 0xff1b1d21;
    /// A polygon whose bounding box covers fewer screen px^2 is one pixel.
    float minShapeArea = 16;
};

struct Scene {
    std::vector<GroupLayer> groups;
    SceneStyle style;
};

}  // namespace cs
