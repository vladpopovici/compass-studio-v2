#include "convert/mask_tracer.h"

#include <algorithm>
#include <cstring>
#include <atomic>
#include <numeric>
#include <span>
#include <stdexcept>
#include <unordered_map>

#include "core/parallel.h"

namespace cs {
namespace {

// Directions of travel along an outline, with the region on the right-hand side (y points down).
enum : uint8_t { E, S, W, N };

/// Where an outline turns.
struct Corner {
    int32_t x, y;
    uint32_t region;
    uint8_t arrive, leave;
};

/// Per quadrant around a grid node (NW, NE, SW, SE): its neighbours in the row and in the
/// column, the one opposite, and the turn if only this quadrant is in the region, or all but it.
struct Quadrant {
    int beside, below, opposite;
    uint8_t onlyArrive, onlyLeave, butArrive, butLeave;
};
constexpr Quadrant kQuadrants[4] = {{1, 2, 3, S, W, E, N}, {0, 3, 2, W, N, S, E}, {3, 0, 1, E, S, N, W}, {2, 1, 0, N, E, W, S}};

/// The corners at a node, given the regions around it; 0: background.
template <class F>
void cornersAt(int x, int y, const uint32_t (&q)[4], F&& add) {
    if (q[0] == q[1] && q[0] == q[2] && q[0] == q[3]) return;
    for (int p = 0; p < 4; ++p) {
        const auto& k = kQuadrants[p];
        if (q[p] && q[k.beside] != q[p] && q[k.below] != q[p]) add(Corner{x, y, q[p], k.onlyArrive, k.onlyLeave});
        if (const uint32_t g = q[k.opposite]; g && q[k.beside] == g && q[k.below] == g && q[p] != g) add(Corner{x, y, g, k.butArrive, k.butLeave});
    }
}

/// Sets that are merged now and then.
class Union {
public:
    explicit Union(size_t n) : parent_(n) { std::iota(parent_.begin(), parent_.end(), 0u); }
    uint32_t find(uint32_t i) {
        while (parent_[i] != i) i = parent_[i] = parent_[parent_[i]];
        return i;
    }
    void join(uint32_t a, uint32_t b) {
        a = find(a), b = find(b);
        if (a != b) parent_[std::max(a, b)] = std::min(a, b);
    }
    uint32_t add() { return parent_.push_back(uint32_t(parent_.size())), uint32_t(parent_.size() - 1); }
    size_t size() const { return parent_.size(); }

private:
    std::vector<uint32_t> parent_;
};

struct Run {
    int start;
    uint32_t region;  // 0: background
    uint8_t label;
};

}  // namespace

class MaskTracer {
public:
    MaskTracer(const ZarrPyramid& mask, const Progress& progress, int tiles)
        : mask_(mask), progress_(progress), width_(mask.width()), height_(mask.height()), size_(mask.tileSize() * tiles), tiles_(tiles),
          cols_((width_ + size_ - 1) / size_), rows_((height_ + size_ - 1) / size_), blocks_(size_t(cols_) * rows_) {}

    TracedMask run() {
        std::atomic<int> done = 0;
        parallelTasks(cols_ * rows_, [&](int i) {
            progress_.check();
            trace(i % cols_, i / cols_);
            progress_.show(0.9 * ++done / (cols_ * rows_));
        });
        TracedMask across = joinBlocks();
        TracedMask out;
        for (auto& b : blocks_) append(out, b.finished), b.finished = {};
        append(out, across);
        return out;
    }

private:
    /// What is left of a block once the regions inside it are finished: those that reach a border
    /// to another block, numbered from 1.
    struct Block {
        TracedMask finished;
        std::vector<uint8_t> labels;  // of the regions left; [0] is the background
        std::vector<Corner> corners;  // theirs, except on borders to other blocks
        // region per pixel along the sides, empty when there is none
        std::vector<uint32_t> top, bottom, left, right;
        uint32_t base = 0;  // its regions are numbered from base + 1 on among all
    };

    int right(int col) const { return std::min((col + 1) * size_, width_); }
    int bottom(int row) const { return std::min((row + 1) * size_, height_); }

    void trace(int col, int row) {
        const int x0 = col * size_, y0 = row * size_, w = right(col) - x0, h = bottom(row) - y0;
        std::vector<uint8_t> px;
        const int t = mask_.tileSize();
        for (int r = row * tiles_; r * t < y0 + h; ++r)
            for (int c = col * tiles_; c * t < x0 + w; ++c) {
                const Tile tile = mask_.readTile({0, c, r});
                if (tile.labels.empty()) continue;
                if (px.empty()) px.resize(size_t(w) * h);
                for (int y = 0; y < tile.height; ++y)
                    std::memcpy(&px[size_t(r * t - y0 + y) * w + size_t(c * t - x0)], &tile.labels[size_t(y) * tile.width], size_t(tile.width));
            }
        if (px.empty()) return;

        // the rows as runs of one label; runs that touch along an edge are one region
        std::vector<Run> runs;
        std::vector<size_t> rowStart{0};
        Union regions(1);
        for (int y = 0; y < h; ++y) {
            const uint8_t* p = &px[size_t(y) * w];
            for (int x = 0; x < w;) {
                const uint8_t label = p[x];
                runs.push_back({x, label ? regions.add() : 0, label});
                const uint64_t same = label * 0x0101010101010101ull;
                for (uint64_t v; x + 8 <= w && (std::memcpy(&v, p + x, 8), v == same);) x += 8;
                while (x < w && p[x] == label) ++x;
            }
            if (y) {
                size_t a = rowStart[size_t(y) - 1];
                const size_t aEnd = rowStart[size_t(y)];
                for (size_t b = aEnd; b < runs.size(); ++b) {
                    const int end = b + 1 < runs.size() ? runs[b + 1].start : w;
                    for (;; ++a) {
                        if (runs[a].label && runs[a].label == runs[b].label) regions.join(runs[a].region, runs[b].region);
                        const int aStop = a + 1 < aEnd ? runs[a + 1].start : w;
                        if (aStop >= end) {
                            if (aStop == end) ++a;
                            break;
                        }
                    }
                }
            }
            rowStart.push_back(runs.size());
        }
        px = {};

        // regions that reach another block wait for it
        const bool toLeft = x0 > 0, toTop = y0 > 0, toRight = x0 + w < width_, toBottom = y0 + h < height_;
        std::vector<uint8_t> waits(regions.size(), 0), labelOf(regions.size(), 0);
        for (auto& r : runs) r.region = regions.find(r.region), labelOf[r.region] = r.label;
        for (int y = 0; y < h; ++y) {
            const size_t a = rowStart[size_t(y)], b = rowStart[size_t(y) + 1];
            if (toLeft) waits[runs[a].region] = 1;
            if (toRight) waits[runs[b - 1].region] = 1;
            if ((toTop && y == 0) || (toBottom && y == h - 1))
                for (size_t i = a; i < b; ++i) waits[runs[i].region] = 1;
        }
        Block& out = blocks_[size_t(row) * cols_ + col];
        std::vector<uint32_t> number(regions.size(), 0);
        out.labels.push_back(0);
        for (uint32_t i = 1; i < regions.size(); ++i)
            if (waits[i] && regions.find(i) == i) number[i] = uint32_t(out.labels.size()), out.labels.push_back(labelOf[i]);
        const auto side = [&](std::vector<uint32_t>& to, bool wanted, int n, auto&& regionAt) {
            if (!wanted) return;
            to.resize(size_t(n));
            for (int i = 0; i < n; ++i) to[size_t(i)] = number[regionAt(i)];
        };
        const auto alongRow = [&](std::vector<uint32_t>& to, bool wanted, int y) {
            size_t i = rowStart[size_t(y)];
            side(to, wanted, w, [&](int x) {
                while (i + 1 < rowStart[size_t(y) + 1] && runs[i + 1].start <= x) ++i;
                return runs[i].region;
            });
        };
        if (out.labels.size() > 1) {
            alongRow(out.top, toTop, 0), alongRow(out.bottom, toBottom, h - 1);
            side(out.left, toLeft, h, [&](int y) { return runs[rowStart[size_t(y)]].region; });
            side(out.right, toRight, h, [&](int y) { return runs[rowStart[size_t(y) + 1] - 1].region; });
        }

        // corners lie where a run ends, in the row above or below the node
        std::vector<Corner> inside;
        for (int y = 0; y <= h; ++y) {
            if ((y == 0 && toTop) || (y == h && toBottom)) continue;
            size_t a = y ? rowStart[size_t(y) - 1] : 0, b = y < h ? rowStart[size_t(y)] : 0;
            const size_t aEnd = y ? rowStart[size_t(y)] : 0, bEnd = y < h ? rowStart[size_t(y) + 1] : 0;
            uint32_t q[4] = {0, 0, 0, 0};
            for (int x = 0;;) {
                q[0] = q[1], q[2] = q[3];
                if (a < aEnd && runs[a].start == x) q[1] = runs[a++].region;
                if (b < bEnd && runs[b].start == x) q[3] = runs[b++].region;
                if (x == w) q[1] = q[3] = 0;
                if ((x > 0 || !toLeft) && (x < w || !toRight))
                    cornersAt(x0 + x, y0 + y, q, [&](Corner c) {
                        if (!waits[c.region]) return inside.push_back(c);
                        c.region = number[c.region];
                        out.corners.push_back(c);
                    });
                if (x == w) break;
                x = std::min(a < aEnd ? runs[a].start : w, b < bEnd ? runs[b].start : w);
            }
        }
        out.finished = assemble(std::move(inside), [&](uint32_t r) { return labelOf[r]; });
    }

    /// Region of a pixel beside a border of its block, numbered among all.
    uint32_t regionAt(int x, int y) const {
        if (x < 0 || y < 0 || x >= width_ || y >= height_) return 0;
        const int col = x / size_, row = y / size_, dx = x - col * size_, dy = y - row * size_;
        const Block& b = blocks_[size_t(row) * cols_ + col];
        if (b.labels.size() < 2) return 0;
        uint32_t r = 0;
        if (dy == 0 && !b.top.empty()) r = b.top[size_t(dx)];
        else if (dx == 0 && !b.left.empty()) r = b.left[size_t(dy)];
        else if (dy == bottom(row) - row * size_ - 1 && !b.bottom.empty()) r = b.bottom[size_t(dx)];
        else if (dx == right(col) - col * size_ - 1 && !b.right.empty()) r = b.right[size_t(dy)];
        return r ? b.base + r : 0;
    }

    TracedMask joinBlocks() {
        size_t n = 1;
        for (auto& b : blocks_) {
            b.base = uint32_t(n - 1);
            if (!b.labels.empty()) n += b.labels.size() - 1;
            if (n > 0xfffffff0u) throw std::runtime_error("the mask has too many regions");
        }
        std::vector<uint8_t> labels(n, 0);
        for (const auto& b : blocks_)
            for (size_t i = 1; i < b.labels.size(); ++i) labels[b.base + i] = b.labels[i];
        Union regions(n);
        const auto join = [&](uint32_t a, uint32_t b) {
            if (a && b && labels[a] == labels[b]) regions.join(a, b);
        };
        for (int x = size_; x < width_; x += size_)
            for (int y = 0; y < height_; ++y) join(regionAt(x - 1, y), regionAt(x, y));
        for (int y = size_; y < height_; y += size_)
            for (int x = 0; x < width_; ++x) join(regionAt(x, y - 1), regionAt(x, y));
        progress_.check();

        std::vector<Corner> corners;
        const auto at = [&](int x, int y) {
            const uint32_t q[4] = {regions.find(regionAt(x - 1, y - 1)), regions.find(regionAt(x, y - 1)), regions.find(regionAt(x - 1, y)), regions.find(regionAt(x, y))};
            cornersAt(x, y, q, [&](const Corner& c) { corners.push_back(c); });
        };
        for (int x = size_; x < width_; x += size_)
            for (int y = 0; y <= height_; ++y) at(x, y);
        for (int y = size_; y < height_; y += size_)
            for (int x = 0; x <= width_; ++x)
                if (x == 0 || x == width_ || x % size_) at(x, y);
        for (auto& b : blocks_) {
            for (Corner c : b.corners) c.region = regions.find(b.base + c.region), corners.push_back(c);
            b.corners = {}, b.top = {}, b.bottom = {}, b.left = {}, b.right = {};
        }
        progress_.check();
        return assemble(std::move(corners), [&](uint32_t r) { return labels[r]; });
    }

    /// Joins the corners of each region to its outline and holes.
    template <class F>
    static TracedMask assemble(std::vector<Corner> corners, F&& labelOf) {
        std::sort(corners.begin(), corners.end(), [](const Corner& a, const Corner& b) {
            return a.region != b.region ? a.region < b.region : a.y != b.y ? a.y < b.y : a.x < b.x;
        });
        TracedMask out;
        for (size_t from = 0, to; from < corners.size(); from = to) {
            for (to = from; to < corners.size() && corners[to].region == corners[from].region;) ++to;
            appendRegion(out, {&corners[from], to - from});
            out.labels_.push_back(labelOf(corners[from].region));
            out.firstRing_.push_back(out.ringStart_.size() - 1);
        }
        return out;
    }

    /// `c` holds all corners of one region, by row.
    static void appendRegion(TracedMask& out, std::span<const Corner> c) {
        const size_t n = c.size();
        thread_local std::vector<uint32_t> next, byColumn;
        thread_local std::vector<uint8_t> used;
        next.assign(n, 0), used.assign(n, 0), byColumn.resize(n);
        std::iota(byColumn.begin(), byColumn.end(), 0u);
        std::sort(byColumn.begin(), byColumn.end(), [&](uint32_t a, uint32_t b) { return c[a].x != c[b].x ? c[a].x < c[b].x : c[a].y < c[b].y; });
        // on one grid line, the edges that go one way do not overlap: the first start belongs to the first end
        for (const uint8_t d : {E, S, W, N}) {
            const auto index = [&](size_t k) { return d == E || d == W ? uint32_t(k) : byColumn[k]; };
            for (size_t s = 0, e = 0;; ++s, ++e) {
                while (s < n && c[index(s)].leave != d) ++s;
                while (e < n && c[index(e)].arrive != d) ++e;
                if (s == n || e == n) break;
                next[index(s)] = index(e);
            }
        }
        bool touches = false;  // passes a node twice, where pixels meet at a corner only
        for (size_t i = 1; i < n; ++i) touches |= c[i].x == c[i - 1].x && c[i].y == c[i - 1].y;

        std::vector<std::vector<uint32_t>> rings;
        std::vector<uint32_t> walk;
        for (uint32_t i = 0; i < n; ++i) {
            if (used[i]) continue;
            walk.clear();
            for (uint32_t k = i; !used[k]; k = next[k]) used[k] = 1, walk.push_back(k);
            if (!touches) {
                rings.push_back(walk);
                continue;
            }
            // back at a node: what lies between is a ring of its own, as valid polygons need it
            std::unordered_map<uint64_t, size_t> seen;
            std::vector<uint32_t> left;
            const auto node = [&](uint32_t k) { return uint64_t(uint32_t(c[k].y)) << 32 | uint32_t(c[k].x); };
            for (const uint32_t k : walk) {
                if (const auto it = seen.find(node(k)); it != seen.end()) {
                    const size_t at = it->second;
                    rings.emplace_back(left.begin() + ptrdiff_t(at), left.end());
                    for (size_t j = at; j < left.size(); ++j) seen.erase(node(left[j]));
                    left.resize(at);
                }
                seen[node(k)] = left.size();
                left.push_back(k);
            }
            rings.push_back(std::move(left));
        }
        // the one that goes round the region comes first; holes go the other way
        const auto goesRound = [&](const std::vector<uint32_t>& ring) {
            int64_t area = 0;
            for (size_t k = 0; k < ring.size(); ++k) {
                const Corner &a = c[ring[k]], &b = c[ring[(k + 1) % ring.size()]];
                area += int64_t(a.x) * b.y - int64_t(b.x) * a.y;
            }
            return area > 0;
        };
        const auto outline = std::find_if(rings.begin(), rings.end(), goesRound);
        if (outline == rings.end()) throw std::logic_error("a region of the mask has no outline");
        std::iter_swap(rings.begin(), outline);
        for (const auto& ring : rings) {
            for (const uint32_t k : ring) out.xy_.push_back(c[k].x), out.xy_.push_back(c[k].y);
            out.ringStart_.push_back(out.xy_.size() / 2);
        }
    }

    static void append(TracedMask& to, const TracedMask& from) {
        const size_t rings = to.ringStart_.size() - 1, vertices = to.xy_.size() / 2;
        to.labels_.insert(to.labels_.end(), from.labels_.begin(), from.labels_.end());
        to.xy_.insert(to.xy_.end(), from.xy_.begin(), from.xy_.end());
        for (size_t i = 1; i < from.firstRing_.size(); ++i) to.firstRing_.push_back(rings + from.firstRing_[i]);
        for (size_t i = 1; i < from.ringStart_.size(); ++i) to.ringStart_.push_back(vertices + from.ringStart_[i]);
    }

    const ZarrPyramid& mask_;
    const Progress& progress_;
    const int width_, height_, size_, tiles_, cols_, rows_;
    std::vector<Block> blocks_;
};

TracedMask traceMask(const ZarrPyramid& mask, const Progress& progress, int block) { return MaskTracer(mask, progress, block).run(); }

Geometry TracedMask::geometry(size_t i) const {
    Geometry g{Geometry::Type::Polygon, {}};
    for (size_t r = firstRing_[i]; r < firstRing_[i + 1]; ++r) {
        auto& ring = g.parts.emplace_back();
        ring.reserve(ringStart_[r + 1] - ringStart_[r] + 1);
        for (size_t v = ringStart_[r]; v < ringStart_[r + 1]; ++v) ring.push_back({double(xy_[2 * v]), double(xy_[2 * v + 1])});
        ring.push_back(ring.front());
    }
    return g;
}

std::array<int64_t, 256> TracedMask::countByLabel() const {
    std::array<int64_t, 256> out{};
    for (const uint8_t l : labels_) ++out[l];
    return out;
}

}  // namespace cs
