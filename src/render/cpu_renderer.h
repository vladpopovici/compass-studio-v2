#pragma once
#include <cstdint>

#include "core/view.h"
#include "render/scene.h"
#include "render/tile_plan.h"

namespace cs {

struct DrawStats {
    long shapes = 0, marks = 0;
    double imageMs = 0, annotationMs = 0;
};

/// Draws the image and the annotations on the CPU, on all cores, into `pixels`
/// (view.width x view.height, 0xffRRGGBB). Needs no graphics driver. Masks lie over the image,
/// later ones over earlier ones.
DrawStats drawOnCpu(const TilePlan& plan, const Scene& scene, const View& view, uint32_t* pixels, const std::vector<MaskPlan>& masks = {});

}  // namespace cs
