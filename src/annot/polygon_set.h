#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace cs {

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float width() const { return x1 - x0; }
    float height() const { return y1 - y0; }
    float area() const { return width() * height(); }
};

/// Rings of one or more polygons: ring r has the vertices [ringStart[r], ringStart[r + 1]),
/// the first repeated as the last.
struct Rings {
    std::vector<float> xy;
    std::vector<uint32_t> ringStart{0};

    uint32_t rings() const { return uint32_t(ringStart.size()) - 1; }
    uint32_t vertices() const { return uint32_t(xy.size() / 2); }
};

/// What a set holds. Lines are kept as rings that do not close, points as rings of one vertex.
enum class ShapeKind { Polygon, Line, Point };

/// Half the side of the box a point counts as, level-0 px. Points are drawn true to
/// this size, but never larger than kLargestPoint on the screen.
constexpr float kPointRadius = 8;
constexpr double kLargestPoint = 9;
/// Diameter of a point on the screen, in whole device pixels.
inline int pointDiameter(double scale) { return int(std::clamp(2 * kPointRadius * scale, 1., kLargestPoint)) | 1; }

/// Polygons, lines or points as read from a store, in any order.
struct PolygonBatch {
    std::vector<int64_t> ids;
    std::vector<Box> boxes;
    std::vector<uint32_t> firstRing{0};  // per polygon, plus one
    Rings rings;

    void add(int64_t id, float x, float y);  // a point
};

/// The polygons, lines or points of one annotation group, ready to draw. Immutable once made.
///
/// Polygons are sorted into chunks: one per cell of a kCell x kCell grid (by box
/// centre), and one per polygon too large for that. Within a chunk they are sorted
/// by box area, largest first, so "large enough to draw as a shape at this zoom" is
/// a prefix of the chunk and the rest are drawn as single pixels. The area of a line is
/// that of a square as wide as its longer side.
class PolygonSet {
public:
    static constexpr int kCell = 4096;         // level-0 pixels
    static constexpr uint32_t kDetailed = 64;  // more vertices than this: simplified copies are kept

    struct Chunk {
        Box box;  // around all its polygons
        int col = 0, row = 0;
        uint32_t first = 0, count = 0;
    };

    /// A copy of a large polygon with the detail below half a pixel of its level removed.
    struct Simplified {
        Rings rings;
        /// Boxes of runs of edges, to skip those out of view.
        struct Run {
            Box box;
            uint32_t first, last;  // edges (v, v + 1) for v in [first, last)
        };
        std::vector<Run> runs;
    };

    explicit PolygonSet(std::vector<PolygonBatch> batches, ShapeKind kind = ShapeKind::Polygon);

    ShapeKind kind() const { return kind_; }

    uint32_t size() const { return uint32_t(ids.size()); }
    /// Polygons of the chunk whose box covers at least `area` level-0 px^2.
    uint32_t countAtLeast(const Chunk& chunk, float area) const;
    /// Copy of polygon i for drawing at `scale` screen px per level-0 px, or null
    /// when the polygon is simple enough to be drawn as it is.
    const Simplified* simplified(uint32_t i, double scale) const;
    size_t bytes() const;

    /// Polygons with more vertices are not triangulated: it takes seconds for a
    /// region with thousands of holes. The GPU fills them through its stencil buffer.
    static constexpr uint32_t kMaxTriangulated = 1000;
    uint32_t vertices(uint32_t i) const { return rings.ringStart[firstRing[i + 1]] - rings.ringStart[firstRing[i]]; }

    /// Triangles (vertex indices) for the GPU, made on first use. Thread-safe; call it
    /// from a background thread first, as it takes a while for a large group.
    struct Triangles {
        std::vector<uint32_t> indices;
        std::vector<uint32_t> start;    // per polygon, plus one
        std::vector<uint32_t> skipped;  // polygons over kMaxTriangulated
    };
    const Triangles& triangles() const;
    bool hasTriangles() const;

    std::vector<Chunk> chunks;
    std::vector<int64_t> ids;
    std::vector<Box> boxes;
    std::vector<float> areas;
    std::vector<uint32_t> firstRing;  // per polygon, plus one
    Rings rings;

private:
    ShapeKind kind_;
    struct Lazy;
    std::vector<int32_t> detailOf_;                 // per polygon, -1 if simple
    std::vector<std::vector<Simplified>> details_;  // [detail][level]
    std::shared_ptr<Lazy> lazy_;
};

using PolygonSetPtr = std::shared_ptr<const PolygonSet>;

/// A whole group; none of the three is null.
struct GroupObjects {
    PolygonSetPtr polygons, lines, points;
};

}  // namespace cs
