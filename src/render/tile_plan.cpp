#include "render/tile_plan.h"

#include <algorithm>
#include <cmath>

namespace cs {

double TilePlan::sharpness() const {
    if (quads.empty()) return 1;
    return double(std::count_if(quads.begin(), quads.end(), [](const auto& q) { return q.sharp; })) / double(quads.size());
}

TilePlan planTiles(TileCache& cache, const View& view) {
    const ZarrPyramid& image = cache.image();
    TilePlan plan;
    plan.source = &cache;
    // the level whose pixels are closest in size to screen pixels, 0.7 to 1.4
    plan.level = std::clamp(int(std::lround(-view.zoom())), 0, image.levels() - 1);
    const int level = plan.level;
    plan.tileSize = image.tileSize();
    const double span = double(image.tileSize()) * double(1 << level);  // level-0 px per tile
    const int cols = image.columns(level), rows = image.rows(level);
    const int c0 = std::max(0, int(std::floor(view.x / span))), c1 = std::min(cols - 1, int(std::floor(view.right() / span)));
    const int r0 = std::max(0, int(std::floor(view.y / span))), r1 = std::min(rows - 1, int(std::floor(view.bottom() / span)));

    std::vector<TileKey> inView, ring;
    for (int r = std::max(0, r0 - 1); r <= std::min(rows - 1, r1 + 1); ++r)
        for (int c = std::max(0, c0 - 1); c <= std::min(cols - 1, c1 + 1); ++c)
            (r >= r0 && r <= r1 && c >= c0 && c <= c1 ? inView : ring).push_back({level, c, r});

    const auto edgeX = [&](double x) { return std::clamp(int(std::lround((x - view.x) * view.scale)), 0, view.width); };
    const auto edgeY = [&](double y) { return std::clamp(int(std::lround((y - view.y) * view.scale)), 0, view.height); };
    for (const TileKey& k : inView) {
        TileQuad q{edgeX(k.col * span), edgeY(k.row * span), edgeX(std::min((k.col + 1) * span, double(image.width()))),
                   edgeY(std::min((k.row + 1) * span, double(image.height()))), k, nullptr, false};
        if (q.x0 >= q.x1 || q.y0 >= q.y1) continue;
        for (TileKey s = k; s.level < image.levels(); ++s.level, s.col /= 2, s.row /= 2) {
            if (s.col >= image.columns(s.level) || s.row >= image.rows(s.level)) continue;
            if ((q.tile = cache.find(s))) {
                q.source = s;
                q.sharp = s.level == level;
                break;
            }
        }
        plan.quads.push_back(std::move(q));
    }

    const double cx = (view.x + view.right()) / 2 / span - 0.5, cy = (view.y + view.bottom()) / 2 / span - 0.5;
    std::sort(inView.begin(), inView.end(), [&](const TileKey& a, const TileKey& b) {
        return std::hypot(a.col - cx, a.row - cy) < std::hypot(b.col - cx, b.row - cy);
    });
    std::vector<TileKey> wanted;
    const int top = image.levels() - 1;
    for (int r = 0; r < image.rows(top); ++r)
        for (int c = 0; c < image.columns(top); ++c) wanted.push_back({top, c, r});
    if (level != top) wanted.insert(wanted.end(), inView.begin(), inView.end());
    wanted.insert(wanted.end(), ring.begin(), ring.end());
    cache.want(std::move(wanted));
    return plan;
}

}  // namespace cs
