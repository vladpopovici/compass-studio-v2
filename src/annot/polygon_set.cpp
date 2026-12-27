#include "annot/polygon_set.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mapbox/earcut.hpp>
#include <mutex>
#include <numeric>
#include <tuple>

#include "core/parallel.h"

namespace cs {
namespace {

constexpr int kLevels = 9;       // simplified copies for scales 1, 1/2, ... 1/256
constexpr uint32_t kRun = 64;    // edges per run

/// Keeps a vertex when it is more than `tolerance` away from the last one kept.
/// Rings that shrink to a point stay as one short edge, so that they leave a mark.
PolygonSet::Simplified simplify(const Rings& from, uint32_t ring0, uint32_t ring1, float tolerance) {
    PolygonSet::Simplified out;
    auto& xy = out.rings.xy;
    for (uint32_t r = ring0; r < ring1; ++r) {
        const uint32_t a = from.ringStart[r], b = from.ringStart[r + 1];
        if (b - a < 2) continue;
        const uint32_t start = out.rings.vertices();
        float lx = from.xy[2 * a], ly = from.xy[2 * a + 1];
        xy.insert(xy.end(), {lx, ly});
        for (uint32_t v = a + 1; v + 1 < b; ++v) {
            const float x = from.xy[2 * v], y = from.xy[2 * v + 1];
            if (std::max(std::fabs(x - lx), std::fabs(y - ly)) <= tolerance) continue;
            xy.insert(xy.end(), {x, y});
            lx = x, ly = y;
        }
        xy.insert(xy.end(), {from.xy[2 * (b - 1)], from.xy[2 * (b - 1) + 1]});
        const uint32_t end = out.rings.vertices();
        out.rings.ringStart.push_back(end);
        for (uint32_t v = start; v + 1 < end; v += kRun) {
            PolygonSet::Simplified::Run run{{xy[2 * v], xy[2 * v + 1], xy[2 * v], xy[2 * v + 1]}, v, std::min(v + kRun, end - 1)};
            for (uint32_t k = v; k <= run.last; ++k) {
                run.box.x0 = std::min(run.box.x0, xy[2 * k]), run.box.x1 = std::max(run.box.x1, xy[2 * k]);
                run.box.y0 = std::min(run.box.y0, xy[2 * k + 1]), run.box.y1 = std::max(run.box.y1, xy[2 * k + 1]);
            }
            out.runs.push_back(run);
        }
    }
    return out;
}

}  // namespace

struct PolygonSet::Lazy {
    std::once_flag once;
    Triangles triangles;
    std::atomic<bool> done = false;
};

void PolygonBatch::add(int64_t id, float x, float y) {
    rings.xy.insert(rings.xy.end(), {x, y});
    rings.ringStart.push_back(rings.vertices());
    ids.push_back(id), boxes.push_back({x - kPointRadius, y - kPointRadius, x + kPointRadius, y + kPointRadius});
    firstRing.push_back(rings.rings());
}

PolygonSet::PolygonSet(std::vector<PolygonBatch> batches, ShapeKind kind) : kind_(kind), lazy_(std::make_shared<Lazy>()) {
    struct Ref {
        int32_t row, col;  // large polygons: row -1, col their number, so each is a chunk of its own
        float area;
        uint32_t batch, index;
    };
    std::vector<Ref> refs;
    size_t total = 0;
    for (const auto& b : batches) total += b.ids.size();
    refs.reserve(total);
    const auto cell = [](float a, float b) { return int32_t(std::floor((a + b) / 2 / kCell)); };
    const auto areaOf = [&](const Box& b) { return kind == ShapeKind::Line ? std::max(b.width(), b.height()) * std::max(b.width(), b.height()) : b.area(); };
    int32_t large = 0;
    for (uint32_t b = 0; b < batches.size(); ++b)
        for (uint32_t i = 0; i < batches[b].ids.size(); ++i) {
            const Box& box = batches[b].boxes[i];
            if (std::max(box.width(), box.height()) > kCell / 4.f)
                refs.push_back({-1, large++, areaOf(box), b, i});
            else
                refs.push_back({cell(box.y0, box.y1), cell(box.x0, box.x1), areaOf(box), b, i});
        }
    const auto before = [](const Ref& a, const Ref& b) {
        return std::tuple(a.row, a.col, -a.area, a.batch, a.index) < std::tuple(b.row, b.col, -b.area, b.batch, b.index);
    };
    std::sort(refs.begin(), refs.end(), before);

    const uint32_t n = uint32_t(refs.size());
    ids.resize(n), boxes.resize(n), areas.resize(n), detailOf_.assign(n, -1);
    firstRing.resize(n + 1);
    std::vector<uint32_t> firstVertex(n + 1);
    std::vector<uint32_t> detailed;
    for (uint32_t i = 0; i < n; ++i) {
        const auto& b = batches[refs[i].batch];
        const uint32_t k = refs[i].index, r0 = b.firstRing[k], r1 = b.firstRing[k + 1];
        ids[i] = b.ids[k], boxes[i] = b.boxes[k], areas[i] = refs[i].area;
        const uint32_t vertices = b.rings.ringStart[r1] - b.rings.ringStart[r0];
        firstRing[i + 1] = firstRing[i] + (r1 - r0);
        firstVertex[i + 1] = firstVertex[i] + vertices;
        if (vertices > kDetailed) {
            detailOf_[i] = int32_t(detailed.size());
            detailed.push_back(i);
        }
        if (i == 0 || refs[i].row != refs[i - 1].row || refs[i].col != refs[i - 1].col)
            chunks.push_back({boxes[i], cell(boxes[i].x0, boxes[i].x1), cell(boxes[i].y0, boxes[i].y1), i, 0});
        Chunk& c = chunks.back();
        ++c.count;
        c.box = {std::min(c.box.x0, boxes[i].x0), std::min(c.box.y0, boxes[i].y0), std::max(c.box.x1, boxes[i].x1),
                 std::max(c.box.y1, boxes[i].y1)};
    }

    rings.xy.resize(size_t(firstVertex[n]) * 2);
    rings.ringStart.resize(size_t(firstRing[n]) + 1);
    constexpr uint32_t kBlock = 1 << 14;
    parallelForInBackground(int((n + kBlock - 1) / kBlock), [&](int block) {
        for (uint32_t i = uint32_t(block) * kBlock; i < std::min(n, (uint32_t(block) + 1) * kBlock); ++i) {
            const auto& b = batches[refs[i].batch];
            const uint32_t r0 = b.firstRing[refs[i].index], v0 = b.rings.ringStart[r0];
            for (uint32_t r = 0; r < firstRing[i + 1] - firstRing[i]; ++r)
                rings.ringStart[firstRing[i] + r + 1] = firstVertex[i] + b.rings.ringStart[r0 + r + 1] - v0;
            std::copy_n(&b.rings.xy[size_t(v0) * 2], size_t(firstVertex[i + 1] - firstVertex[i]) * 2,
                        &rings.xy[size_t(firstVertex[i]) * 2]);
        }
    });
    batches.clear();

    details_.resize(detailed.size());
    parallelForInBackground(int(detailed.size()), [&](int d) {
        const uint32_t i = detailed[d];
        for (int level = 0; level < kLevels; ++level)
            details_[d].push_back(simplify(rings, firstRing[i], firstRing[i + 1], level == 0 ? 0.f : 0.5f * float(1 << level)));
    });
}

uint32_t PolygonSet::countAtLeast(const Chunk& c, float area) const {
    const auto from = areas.begin() + c.first;
    return uint32_t(std::partition_point(from, from + c.count, [&](float a) { return a >= area; }) - from);
}

const PolygonSet::Simplified* PolygonSet::simplified(uint32_t i, double scale) const {
    if (detailOf_[i] < 0) return nullptr;
    const int level = std::clamp(int(std::floor(-std::log2(scale))), 0, kLevels - 1);
    return &details_[detailOf_[i]][level];
}

size_t PolygonSet::bytes() const {
    size_t n = rings.xy.size() * 4 + rings.ringStart.size() * 4 + size() * (sizeof(int64_t) + sizeof(Box) + 12);
    for (const auto& d : details_)
        for (const auto& s : d) n += s.rings.xy.size() * 4 + s.runs.size() * sizeof(Simplified::Run);
    return n;
}

bool PolygonSet::hasTriangles() const { return kind_ != ShapeKind::Polygon || lazy_->done; }

const PolygonSet::Triangles& PolygonSet::triangles() const {
    std::call_once(lazy_->once, [this] {
        const uint32_t n = kind_ == ShapeKind::Polygon ? size() : 0;
        constexpr uint32_t kBlock = 1 << 10;
        const int blocks = int((n + kBlock - 1) / kBlock);
        std::vector<std::vector<uint32_t>> made(blocks);
        auto& out = lazy_->triangles;
        out.start.assign(n + 1, 0);
        parallelForInBackground(blocks, [&](int block) {
            using Point = std::array<float, 2>;
            mapbox::detail::Earcut<uint32_t> earcut;
            std::vector<std::vector<Point>> polygon;
            for (uint32_t i = uint32_t(block) * kBlock; i < std::min(n, (uint32_t(block) + 1) * kBlock); ++i) {
                if (vertices(i) > kMaxTriangulated) continue;
                polygon.clear();
                std::vector<uint32_t> source;
                for (uint32_t r = firstRing[i]; r < firstRing[i + 1]; ++r) {
                    auto& ring = polygon.emplace_back();
                    for (uint32_t v = rings.ringStart[r]; v + 1 < rings.ringStart[r + 1]; ++v) {
                        ring.push_back({rings.xy[2 * v], rings.xy[2 * v + 1]});
                        source.push_back(v);
                    }
                }
                earcut(polygon);
                for (uint32_t k : earcut.indices) made[block].push_back(source[k]);
                out.start[i + 1] = uint32_t(earcut.indices.size());
            }
        });
        for (uint32_t i = 0; i < n; ++i)
            if (vertices(i) > kMaxTriangulated) out.skipped.push_back(i);
        std::partial_sum(out.start.begin(), out.start.end(), out.start.begin());
        out.indices.reserve(out.start.back());
        for (auto& m : made) out.indices.insert(out.indices.end(), m.begin(), m.end()), m = {};
        lazy_->done = true;
    });
    return lazy_->triangles;
}

}  // namespace cs
