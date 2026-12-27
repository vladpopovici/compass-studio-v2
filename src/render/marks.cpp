#include "render/marks.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <vector>

#include "core/parallel.h"

namespace cs {

long drawMarks(const Scene& scene, const View& view, uint32_t* pixels) {
    struct Part {
        const GroupLayer* group;
        const PolygonSet* set;
        const PolygonSet::Chunk* chunk;
        uint32_t first;  // polygons from here to the end of the chunk are marks
        uint32_t color;
    };
    // Centres of one cell cover their own patch of the screen, so cells are
    // independent tasks and the count per pixel is exact (but for the pixels on
    // the border of two cells).
    std::map<std::pair<int, int>, std::vector<Part>> cells;
    const float minArea = float(scene.style.minShapeArea / (view.scale * view.scale));
    constexpr double cell = PolygonSet::kCell;
    for (const auto& g : scene.groups)
        for (const auto& c : g.polygons->chunks) {
            if (c.col * cell > view.right() || (c.col + 1) * cell < view.x || c.row * cell > view.bottom() ||
                (c.row + 1) * cell < view.y)
                continue;
            const uint32_t shapes = g.polygons->countAtLeast(c, minArea);
            if (shapes < c.count) cells[{c.row, c.col}].push_back({&g, g.polygons.get(), &c, c.first + shapes, g.color});
        }
    std::vector<std::pair<std::pair<int, int>, const std::vector<Part>*>> tasks;
    for (const auto& [at, parts] : cells) tasks.emplace_back(at, &parts);

    std::atomic<long> drawn = 0;
    parallelFor(int(tasks.size()), [&](int t) {
        thread_local std::vector<uint16_t> count, best;
        thread_local std::vector<uint32_t> color;
        const auto [row, col] = tasks[t].first;
        const auto screen = [](double v, double origin, double scale) { return int(std::floor((v - origin) * scale)); };
        const int x0 = std::max(0, screen(col * cell, view.x, view.scale)), y0 = std::max(0, screen(row * cell, view.y, view.scale));
        const int x1 = std::min(view.width, screen((col + 1) * cell, view.x, view.scale) + 1);
        const int y1 = std::min(view.height, screen((row + 1) * cell, view.y, view.scale) + 1);
        if (x0 >= x1 || y0 >= y1) return;
        const int w = x1 - x0, h = y1 - y0;
        count.assign(size_t(w) * h, 0), best.assign(size_t(w) * h, 0), color.resize(size_t(w) * h);

        long n = 0;
        const auto forEach = [&](const Part& p, auto&& f) {
            p.group->forRuns(p.first, p.chunk->first + p.chunk->count, [&](uint32_t from, uint32_t to) {
                for (uint32_t i = from; i < to; ++i) {
                    const Box& b = p.set->boxes[i];
                    const int x = screen((double(b.x0) + b.x1) / 2, view.x, view.scale) - x0;
                    const int y = screen((double(b.y0) + b.y1) / 2, view.y, view.scale) - y0;
                    if (unsigned(x) < unsigned(w) && unsigned(y) < unsigned(h)) f(size_t(y) * w + x);
                }
            });
        };
        const auto& parts = *tasks[t].second;
        for (size_t p = 0; p < parts.size();) {
            // chunks of the same group (its cell and its large polygons) count together
            size_t end = p;
            while (end < parts.size() && parts[end].set == parts[p].set) ++end;
            for (size_t k = p; k < end; ++k) forEach(parts[k], [&](size_t at) { count[at] += count[at] != 0xffff, ++n; });
            for (size_t k = p; k < end; ++k)
                forEach(parts[k], [&](size_t at) {
                    if (count[at] > best[at]) best[at] = count[at], color[at] = parts[k].color;
                    count[at] = 0;
                });
            p = end;
        }
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (const size_t at = size_t(y) * w + x; best[at])
                    std::atomic_ref(pixels[size_t(y + y0) * view.width + x + x0]).store(color[at], std::memory_order_relaxed);
        drawn += n;
    });
    return drawn;
}

}  // namespace cs
