#pragma once
#include <vector>

#include "core/view.h"
#include "image/label_map.h"
#include "image/tile_cache.h"

namespace cs {

/// Part of the screen covered by one wanted tile, and the tile to draw there:
/// itself, or the nearest coarser one in memory until it arrives.
struct TileQuad {
    int x0, y0, x1, y1;  // device pixels, clipped to the view
    TileKey source;
    TilePtr tile;  // null: nothing in memory yet
    bool sharp;
};

struct TilePlan {
    std::vector<TileQuad> quads;
    int level = 0;
    int tileSize = 0;
    const TileCache* source = nullptr;
    /// Share of the wanted tiles in view that are drawn at full detail.
    double sharpness() const;
};

/// A mask over the image, under the annotations.
struct MaskPlan {
    TilePlan tiles;
    std::shared_ptr<const MaskColors> colors;
};

/// Chooses the tiles for a view and tells the cache what to read: the tiles in
/// view from the centre outward, one ring around them, and the coarsest level.
TilePlan planTiles(TileCache& cache, const View& view);

}  // namespace cs
