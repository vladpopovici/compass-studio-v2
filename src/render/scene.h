#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "annot/polygon_set.h"

namespace cs {

/// The polygons, lines or points of a visible annotation group. Later ones are drawn over earlier ones.
struct GroupLayer {
    PolygonSetPtr polygons;
    uint32_t color = 0xffffffff;  // 0xffRRGGBB
    float fillOpacity = 0.3f;     // relative to the outline
    /// Polygons left out (changed or being edited), as sorted indices; null: none.
    std::shared_ptr<const std::vector<uint32_t>> hidden;

    /// Calls f(a, b) for each run [a, b) of polygons to draw in [from, to).
    template <class F>
    void forRuns(uint32_t from, uint32_t to, F&& f) const {
        if (hidden)
            for (auto it = std::lower_bound(hidden->begin(), hidden->end(), from); it != hidden->end() && *it < to; ++it) {
                if (*it > from) f(from, *it);
                from = *it + 1;
            }
        if (from < to) f(from, to);
    }
    bool isHidden(uint32_t i) const { return hidden && std::binary_search(hidden->begin(), hidden->end(), i); }
};

struct SceneStyle {
    uint32_t background = 0xff1b1d21;
    /// A polygon whose bounding box covers fewer screen px^2 is one pixel.
    float minShapeArea = 16;
    float imageOpacity = 1;       // the image fades to white
    float annotationOpacity = 1;  // of outlines; fills are fainter by GroupLayer::fillOpacity
    float maskOpacity = 0.5f;
    bool fill = true;             // false: outlines only
};

struct Scene {
    std::vector<GroupLayer> groups;
    SceneStyle style;

    float fillAlpha(const GroupLayer& g) const { return style.fill && g.polygons->kind() == ShapeKind::Polygon ? g.fillOpacity * style.annotationOpacity : 0; }
};

}  // namespace cs
