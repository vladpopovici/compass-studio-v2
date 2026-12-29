#pragma once
#include <memory>
#include <string>

#include "render/cpu_renderer.h"

namespace cs {

/// Draws the same picture as drawOnCpu with OpenGL 3.3. The single-pixel marks are
/// computed on the CPU by the same code and uploaded as a texture, so both agree on
/// the most frequent group. Tiles and polygons are uploaded a part per frame.
/// All calls need the same current OpenGL context.
class GpuRenderer {
public:
    /// Name of the graphics device, or empty when there is none worth using: no
    /// OpenGL 3.3, or a driver that itself draws on the CPU. Call after creating the
    /// QGuiApplication, from the main thread.
    static std::string findDevice();

    GpuRenderer();
    ~GpuRenderer();

    void initialize();
    /// Returns true when uploads are left, so another frame should follow.
    bool draw(const TilePlan& plan, const Scene& scene, const View& view, DrawStats* stats, const std::vector<MaskPlan>& masks = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cs
