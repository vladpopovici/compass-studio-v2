#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/progress.h"

namespace cs {

/// Draws the polygons of a layer into a new mask, one label per group. A pixel belongs to a
/// polygon if its centre, (i + 0.5, j + 0.5), lies inside. Where groups overlap, the later one
/// wins. The same rules as layer_to_map of COMPASS, and the same pixels.
struct LayerToMask {
    struct Group {
        int64_t id;
        std::string name;
        uint32_t color;   // 0xffRRGGBB
        int label = 0;    // wanted, as when the layer came from a mask; 0: the next one free
    };
    std::filesystem::path store;  // what the layer is read from
    int64_t layer = 0;
    std::string layerName, storeName;
    std::vector<Group> groups;
    std::filesystem::path slide;

    struct Result {
        int64_t overlapping = 0;  // pixels claimed by more than one group
        int64_t leftOut = 0;      // points, lines and circles
    };
    /// Throws when there are more than 255 groups or the file exists.
    Result write(const std::filesystem::path& path, const Progress& progress = {}) const;
};

}  // namespace cs
