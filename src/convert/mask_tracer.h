#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "annot/geometry.h"
#include "core/progress.h"
#include "image/zarr_pyramid.h"

namespace cs {

/// The outlines of a mask: one polygon per region, that is, per set of pixels with one label
/// that are connected along their edges (a common corner does not connect). Outlines
/// follow the pixel edges: pixel i spans [i, i + 1]. Drawing the polygons gives back the same
/// pixels. The same rules as compass.core.maptrace, and the same polygons.
class TracedMask {
public:
    size_t size() const { return labels_.size(); }
    uint8_t label(size_t i) const { return labels_[i]; }
    Geometry geometry(size_t i) const;
    std::array<int64_t, 256> countByLabel() const;

private:
    friend class MaskTracer;
    // packed: a mask of nuclei has millions of small polygons
    std::vector<uint8_t> labels_;
    std::vector<size_t> firstRing_{0}, ringStart_{0};  // the outline first, then the holes; not closed
    std::vector<int32_t> xy_;
};

/// Traces level 0 of a mask on several threads, block by block. `block`: of tiles, for tests.
TracedMask traceMask(const ZarrPyramid& mask, const Progress& progress = {}, int block = 8);

}  // namespace cs
