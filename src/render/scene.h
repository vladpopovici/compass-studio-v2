#pragma once
#include <cstdint>
#include <vector>

#include "annot/polygon_set.h"

namespace cs {

/// One visible annotation group. Later ones are drawn over earlier ones.
struct GroupLayer {
    PolygonSetPtr polygons;
    uint32_t color = 0xffffffff;  // 0xffRRGGBB
    float fillOpacity = 0.3f;     // relative to the outline
};

struct SceneStyle {
    uint32_t background = 0xff1b1d21;
    /// A polygon whose bounding box covers fewer screen px^2 is one pixel.
    float minShapeArea = 16;
    float imageOpacity = 1;       // the image fades to white
    float annotationOpacity = 1;  // of outlines; fills are fainter by GroupLayer::fillOpacity
    bool fill = true;             // false: outlines only
};

struct Scene {
    std::vector<GroupLayer> groups;
    SceneStyle style;

    float fillAlpha(const GroupLayer& g) const { return style.fill ? g.fillOpacity * style.annotationOpacity : 0; }
};

}  // namespace cs
