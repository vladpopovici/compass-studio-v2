#include "convert/layer_to_mask.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <stdexcept>

#include "annot/database.h"
#include "image/label_map.h"

namespace cs {
namespace {

/// Larger objects reach many blocks, so their edges are read once and kept.
constexpr double kLarge = 4096;

/// An edge that is not horizontal, from its upper end to its lower one.
struct Edge {
    double x0, y0, x1, y1;
    int turn;  // 1: it goes down, -1: up
};

template <class T>
T take(std::span<const uint8_t>& from) {
    if (from.size() < sizeof(T)) throw std::runtime_error("a geometry is truncated");
    T v;
    std::memcpy(&v, from.data(), sizeof(T));
    from = from.subspan(sizeof(T));
    return v;
}

/// Adds the edges of a WKB polygon or multipolygon. Outlines all go one way round and holes the
/// other, so a point is inside where the turns to its left do not cancel out.
void addEdges(std::span<const uint8_t>& wkb, std::vector<Edge>& to) {
    if (take<uint8_t>(wkb) != 1) throw std::runtime_error("a geometry is not little-endian");
    const auto type = take<uint32_t>(wkb), n = take<uint32_t>(wkb);
    if (type == 6) {
        for (uint32_t i = 0; i < n; ++i) addEdges(wkb, to);
        return;
    }
    if (type != 3) throw std::runtime_error("a geometry is not a plain polygon");
    thread_local std::vector<Point> ring;
    for (uint32_t r = 0; r < n; ++r) {
        const auto vertices = take<uint32_t>(wkb);
        if (wkb.size() / 16 < vertices) throw std::runtime_error("a geometry is truncated");
        ring.resize(vertices);
        std::memcpy(ring.data(), wkb.data(), size_t(vertices) * 16);
        wkb = wkb.subspan(size_t(vertices) * 16);
        double area = 0;
        for (size_t i = 0; i + 1 < ring.size(); ++i) area += (ring[i].x - ring[0].x) * (ring[i + 1].y - ring[0].y) - (ring[i + 1].x - ring[0].x) * (ring[i].y - ring[0].y);
        const int way = (area >= 0) == (r == 0) ? 1 : -1;
        for (size_t i = 0; i + 1 < ring.size(); ++i) {
            const Point &a = ring[i], &b = ring[i + 1];
            if (a.y < b.y) to.push_back({a.x, a.y, b.x, b.y, way});
            else if (a.y > b.y) to.push_back({b.x, b.y, a.x, a.y, -way});
        }
    }
}

/// Fills the polygons of one group after the other into a block.
class Filler {
public:
    Filler(int x, int y, int w, int h, uint8_t* out) : x_(x), y_(y), w_(w), h_(h), out_(out), rows_(size_t(h)) {}

    void add(const Edge& e) {
        const auto row = [&](double y) { return int(std::clamp(std::ceil(y - 0.5) - y_, 0., double(h_))); };
        const int from = row(e.y0), to = row(e.y1);
        if (from >= to) return;
        const double slope = (e.x1 - e.x0) / (e.y1 - e.y0);
        for (int r = from; r < to; ++r) {
            const double at = e.x0 + (r + y_ + 0.5 - e.y0) * slope;
            rows_[size_t(r)].push_back({int(std::clamp(std::ceil(at - 0.5) - x_, 0., double(w_))), e.turn});
        }
        top_ = std::min(top_, from), bottom_ = std::max(bottom_, to);
    }

    void fill(uint8_t label) {
        for (int r = top_; r < bottom_; ++r) {
            auto& row = rows_[size_t(r)];
            std::sort(row.begin(), row.end(), [](const Crossing& a, const Crossing& b) { return a.column < b.column; });
            uint8_t* line = out_ + size_t(r) * w_;
            int inside = 0;  // back to 0 at the end of the row
            for (size_t i = 0; i + 1 < row.size(); ++i) {
                inside += row[i].turn;
                if (!inside) continue;
                const int a = row[i].column, b = row[i + 1].column;
                for (int x = a; x < b; ++x)
                    if (line[x] && line[x] != label) claim(size_t(r) * w_ + x);
                if (a < b) std::memset(line + a, label, size_t(b - a));
            }
            row.clear();
        }
        top_ = h_, bottom_ = 0;
    }
    int64_t overlapping() const { return overlapping_; }

private:
    struct Crossing {
        int column, turn;
    };
    void claim(size_t at) {
        if (claimed_.empty()) claimed_.resize(size_t(w_) * h_);
        if (!claimed_[at]) claimed_[at] = true, ++overlapping_;
    }
    const int x_, y_, w_, h_;
    uint8_t* out_;
    std::vector<std::vector<Crossing>> rows_;
    std::vector<bool> claimed_;
    int64_t overlapping_ = 0;
    int top_ = h_, bottom_ = 0;
};

/// One per thread: the objects that reach a block, except large ones.
struct Reader {
    Database db;
    Query query;
    explicit Reader(const std::filesystem::path& store)
        : db(store), query(db, "SELECT og.group_id, o.wkb FROM objects_rtree r CROSS JOIN object_groups og ON og.object_id = r.object_id"
                               " CROSS JOIN objects o ON o.object_id = r.object_id"
                               " WHERE r.max_x >= ? AND r.min_x <= ? AND r.max_y >= ? AND r.min_y <= ?"
                               " AND r.max_x - r.min_x <= ? AND r.max_y - r.min_y <= ? AND o.type_code = 4") {}
};

}  // namespace

LayerToMask::Result LayerToMask::write(const std::filesystem::path& path, const Progress& progress) const {
    if (groups.size() > 255) throw std::runtime_error("the layer has " + std::to_string(groups.size()) + " groups; a mask has room for 255");
    std::set<int> taken;
    std::map<int64_t, size_t> place;
    std::vector<int> labels(groups.size(), 0);
    for (size_t i = 0; i < groups.size(); ++i) {
        place[groups[i].id] = i;
        if (const int l = groups[i].label; l >= 1 && l <= 255 && taken.insert(l).second) labels[i] = l;
    }
    LabelTable table;
    int next = 1;
    for (size_t i = 0; i < groups.size(); ++i) {
        while (!labels[i] && !taken.insert(next).second) ++next;
        if (!labels[i]) labels[i] = next;
        table[labels[i]] = {groups[i].name, groups[i].color};
    }

    Result result;
    const int height = ZarrPyramid::open(slide)->height();
    std::vector<std::vector<std::vector<Edge>>> large;  // by group, then by band of kLarge rows
    const auto band = [](double y) { return size_t(std::max(0., y) / kLarge); };
    {
        const Database db(store);
        Query left(db, "SELECT count(DISTINCT o.object_id) FROM groups g CROSS JOIN object_groups og ON og.group_id = g.group_id"
                       " CROSS JOIN objects o ON o.object_id = og.object_id WHERE g.layer_id = ? AND o.type_code != 4");
        left.integer(layer).next();
        result.leftOut = left.integerAt(0);
        large.resize(groups.size());
        std::vector<Edge> edges;
        Query q(db, "SELECT og.group_id, o.wkb FROM objects_rtree r CROSS JOIN object_groups og ON og.object_id = r.object_id"
                    " CROSS JOIN objects o ON o.object_id = r.object_id"
                    " WHERE (r.max_x - r.min_x > ?1 OR r.max_y - r.min_y > ?1) AND o.type_code = 4");
        for (q.real(kLarge); q.next();) {
            progress.check();
            const auto g = place.find(q.integerAt(0));
            if (g == place.end()) continue;
            edges.clear();
            auto wkb = q.blobAt(1);
            addEdges(wkb, edges);
            auto& bands = large[g->second];
            for (const auto& e : edges) {
                if (e.y1 < 0 || e.y0 > height) continue;
                const size_t from = band(e.y0), to = band(std::min(e.y1, double(height)));
                if (bands.size() <= to) bands.resize(to + 1);
                for (size_t b = from; b <= to; ++b) bands[b].push_back(e);
            }
        }
    }

    std::mutex mutex;
    std::vector<std::unique_ptr<Reader>> readers;  // not in use
    std::atomic<int64_t> overlapping = 0;
    const auto draw = [&](int x, int y, int w, int h, uint8_t* out) {
        std::unique_ptr<Reader> reader;
        {
            std::lock_guard lock(mutex);
            if (!readers.empty()) reader = std::move(readers.back()), readers.pop_back();
        }
        if (!reader) reader = std::make_unique<Reader>(store);
        std::vector<std::vector<Edge>> small(groups.size());
        auto& q = reader->query;
        for (q.reset().real(x).real(x + w).real(y).real(y + h).real(kLarge).real(kLarge); q.next();) {
            const auto g = place.find(q.integerAt(0));
            if (g == place.end()) continue;
            auto wkb = q.blobAt(1);
            addEdges(wkb, small[g->second]);
        }
        q.reset();
        Filler filler(x, y, w, h, out);
        for (size_t g = 0; g < groups.size(); ++g) {
            for (const auto& e : small[g]) filler.add(e);
            // an edge listed in two bands counts once: in the first of them that the block has
            const auto& bands = large[g];
            const size_t first = band(y), last = band(y + h);
            for (size_t b = first; b <= last && b < bands.size(); ++b)
                for (const auto& e : bands[b])
                    if (std::max(first, band(e.y0)) == b) filler.add(e);
            filler.fill(uint8_t(labels[g]));
        }
        overlapping += filler.overlapping();
        std::lock_guard lock(mutex);
        readers.push_back(std::move(reader));
    };
    writeLabelMap(path, slide, draw, table, {{"type", "annotation layer"}, {"layer", layerName}, {"store", storeName}}, progress);
    result.overlapping = overlapping;
    return result;
}

}  // namespace cs
