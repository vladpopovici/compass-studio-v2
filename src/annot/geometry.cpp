#include "annot/geometry.h"

#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>

namespace cs {
namespace {

template <class T>
T take(std::span<const uint8_t>& from) {
    if (from.size() < sizeof(T)) throw std::runtime_error("a geometry is truncated");
    T v;
    std::memcpy(&v, from.data(), sizeof(T));
    from = from.subspan(sizeof(T));
    return v;
}

template <class T>
void put(std::vector<uint8_t>& to, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    to.insert(to.end(), p, p + sizeof(T));
}

QJsonArray toJson(const Point& p) { return {p.x, p.y}; }
QJsonArray toJson(const std::vector<Point>& points) {
    QJsonArray out;
    for (const auto& p : points) out.append(toJson(p));
    return out;
}
Point pointOf(const QJsonValue& v) {
    const auto a = v.toArray();
    if (a.size() < 2 || !a[0].isDouble() || !a[1].isDouble()) throw std::runtime_error("bad coordinates");
    return {a[0].toDouble(), a[1].toDouble()};
}
std::vector<Point> pointsOf(const QJsonValue& v) {
    std::vector<Point> out;
    for (const auto& p : v.toArray()) out.push_back(pointOf(p));
    return out;
}

std::vector<Point> dedupe(const std::vector<Point>& points, bool closed) {
    std::vector<Point> out;
    for (const auto& p : points)
        if (out.empty() || out.back() != p) out.push_back(p);
    if (closed) {
        while (out.size() > 1 && out.front() == out.back()) out.pop_back();
        if (!out.empty()) out.push_back(out.front());
    }
    return out;
}

int orient(Point a, Point b, Point c) {
    const double v = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    return v > 0 ? 1 : v < 0 ? -1 : 0;
}
bool withinBox(Point a, Point b, Point p) {
    return std::min(a.x, b.x) <= p.x && p.x <= std::max(a.x, b.x) && std::min(a.y, b.y) <= p.y && p.y <= std::max(a.y, b.y);
}

enum class Meet { No, Touch, Cross, Overlap };
Meet meet(Point a, Point b, Point c, Point d) {
    const int o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
    if (!o1 && !o2 && !o3 && !o4) {  // on one line
        const bool flat = std::fabs(b.x - a.x) >= std::fabs(b.y - a.y);
        const auto k = [&](Point p) { return flat ? p.x : p.y; };
        const double from = std::max(std::min(k(a), k(b)), std::min(k(c), k(d))), to = std::min(std::max(k(a), k(b)), std::max(k(c), k(d)));
        return from < to ? Meet::Overlap : from == to ? Meet::Touch : Meet::No;
    }
    if (o1 * o2 < 0 && o3 * o4 < 0) return Meet::Cross;
    if ((!o1 && withinBox(a, b, c)) || (!o2 && withinBox(a, b, d)) || (!o3 && withinBox(c, d, a)) || (!o4 && withinBox(c, d, b))) return Meet::Touch;
    return Meet::No;
}

double signedArea(const std::vector<Point>& r) {
    double s = 0;  // relative to the first point, for precision far from the origin
    for (size_t i = 0; i + 1 < r.size(); ++i) s += (r[i].x - r[0].x) * (r[i + 1].y - r[0].y) - (r[i + 1].x - r[0].x) * (r[i].y - r[0].y);
    return s / 2;
}

struct Edge {
    Point a, b;
    uint32_t ring, index;
    double x0, x1, y0, y1;
};

/// Edges listed by horizontal strip, to find those a ray to the left crosses.
class Strips {
public:
    Strips(const std::vector<Edge>& edges, Geometry::Bounds box) : edges_(edges), y0_(box.y0), strips_(std::clamp<size_t>(edges.size() / 4, 1, 20000)) {
        height_ = std::max((box.y1 - box.y0) / double(strips_.size()), 1e-9);
        for (uint32_t i = 0; i < edges.size(); ++i)
            for (size_t s = at(edges[i].y0); s <= at(edges[i].y1); ++s) strips_[s].push_back(i);
    }
    /// 0: outside of the ring, 1: inside, -1: on it. For every ring crossed or touched.
    void locate(Point p, std::vector<int8_t>& in) const {
        std::fill(in.begin(), in.end(), 0);
        for (const uint32_t i : strips_[at(p.y)]) {
            const Edge& e = edges_[i];
            if (in[e.ring] < 0 || p.y < e.y0 || p.y > e.y1) continue;
            if (!orient(e.a, e.b, p) && withinBox(e.a, e.b, p)) in[e.ring] = -1;
            else if ((e.a.y > p.y) != (e.b.y > p.y) && p.x < e.a.x + (p.y - e.a.y) / (e.b.y - e.a.y) * (e.b.x - e.a.x)) in[e.ring] ^= 1;
        }
    }

private:
    size_t at(double y) const { return size_t(std::clamp((y - y0_) / height_, 0., double(strips_.size() - 1))); }
    const std::vector<Edge>& edges_;
    double y0_, height_;
    std::vector<std::vector<uint32_t>> strips_;
};

}  // namespace

Geometry::Bounds Geometry::bounds() const {
    constexpr double inf = std::numeric_limits<double>::infinity();
    Bounds b{inf, inf, -inf, -inf};
    for (const auto& part : parts)
        for (const auto& p : part) b = {std::min(b.x0, p.x), std::min(b.y0, p.y), std::max(b.x1, p.x), std::max(b.y1, p.y)};
    return b;
}

double Geometry::area() const {
    double a = 0;
    if (type == Type::Polygon)
        for (size_t i = 0; i < parts.size(); ++i) a += (i ? -1 : 1) * std::fabs(signedArea(parts[i]));
    return a;
}

double Geometry::length() const {
    double n = 0;
    for (const auto& r : parts)
        for (size_t i = 0; i + 1 < r.size(); ++i) n += std::hypot(r[i + 1].x - r[i].x, r[i + 1].y - r[i].y);
    return n;
}

size_t Geometry::vertices() const {
    size_t n = 0;
    for (const auto& r : parts) n += r.size();
    return n;
}

Geometry fromWkb(std::span<const uint8_t> wkb) {
    if (take<uint8_t>(wkb) != 1) throw std::runtime_error("a geometry is not little-endian");
    const auto code = take<uint32_t>(wkb);
    if (code < 1 || code > 3) throw std::runtime_error("a geometry is not a point, line or polygon");
    Geometry g{Geometry::Type(code), {}};
    const auto points = [&](uint32_t n) {
        if (wkb.size() / 16 < n) throw std::runtime_error("a geometry is truncated");
        std::vector<Point> out(n);
        std::memcpy(out.data(), wkb.data(), size_t(n) * 16);
        wkb = wkb.subspan(size_t(n) * 16);
        return out;
    };
    const uint32_t parts = g.type == Geometry::Type::Polygon ? take<uint32_t>(wkb) : 1;
    for (uint32_t i = 0; i < parts; ++i) g.parts.push_back(points(g.type == Geometry::Type::Point ? 1 : take<uint32_t>(wkb)));
    return g;
}

std::vector<uint8_t> toWkb(const Geometry& g) {
    std::vector<uint8_t> out;
    out.reserve(9 + g.parts.size() * 4 + g.vertices() * 16);
    put<uint8_t>(out, 1), put<uint32_t>(out, uint32_t(g.type));
    if (g.type == Geometry::Type::Polygon) put<uint32_t>(out, uint32_t(g.parts.size()));
    for (const auto& part : g.parts) {
        if (g.type != Geometry::Type::Point) put<uint32_t>(out, uint32_t(part.size()));
        for (const auto& p : part) put(out, p.x), put(out, p.y);
    }
    return out;
}

Geometry fromJson(const QJsonObject& json) {
    const auto type = json["type"].toString();
    const auto at = json["coordinates"];
    if (type == "Point") return {Geometry::Type::Point, {{pointOf(at)}}};
    if (type == "LineString") return {Geometry::Type::Line, {pointsOf(at)}};
    if (type != "Polygon") throw std::runtime_error("a geometry is not a point, line or polygon");
    Geometry g{Geometry::Type::Polygon, {}};
    for (const auto& ring : at.toArray()) g.parts.push_back(pointsOf(ring));
    return g;
}

QJsonObject toJson(const Geometry& g) {
    switch (g.type) {
        case Geometry::Type::Point: return {{"type", "Point"}, {"coordinates", toJson(g.parts.at(0).at(0))}};
        case Geometry::Type::Line: return {{"type", "LineString"}, {"coordinates", toJson(g.parts.at(0))}};
        case Geometry::Type::Polygon: break;
    }
    QJsonArray rings;
    for (const auto& r : g.parts) rings.append(toJson(r));
    return {{"type", "Polygon"}, {"coordinates", rings}};
}

Geometry clean(const Geometry& g) {
    if (g.type == Geometry::Type::Point) return g;
    Geometry out{g.type, {}};
    for (const auto& p : g.parts) out.parts.push_back(dedupe(p, g.type == Geometry::Type::Polygon));
    return out;
}

std::string problem(const Geometry& g) {
    if (g.parts.empty() || g.parts[0].empty()) return "there is nothing to save";
    for (const auto& part : g.parts)
        for (const auto& p : part)
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return "a coordinate is not a number";
    if (g.type == Geometry::Type::Point) return {};
    if (g.type == Geometry::Type::Line) return g.parts[0].size() < 2 ? "a line needs at least 2 points" : "";

    std::vector<Edge> edges;
    for (uint32_t r = 0; r < g.parts.size(); ++r) {
        const auto& ring = g.parts[r];
        if (ring.size() < 4) return r ? "a hole needs at least 3 points" : "a polygon needs at least 3 points";
        if (signedArea(ring) == 0) return "the outline has no area";
        for (uint32_t i = 0; i + 1 < ring.size(); ++i) {
            const Point a = ring[i], b = ring[i + 1];
            edges.push_back({a, b, r, i, std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.y, b.y), std::max(a.y, b.y)});
        }
    }
    std::vector<uint32_t> order(edges.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return edges[a].x0 < edges[b].x0; });
    std::vector<bool> touches(g.parts.size());
    std::map<std::pair<double, double>, std::set<uint32_t>> meetings;  // the rings that touch in a point
    for (size_t i = 0; i < order.size(); ++i) {
        const Edge& e = edges[order[i]];
        for (size_t j = i + 1; j < order.size() && edges[order[j]].x0 <= e.x1; ++j) {
            const Edge& f = edges[order[j]];
            if (f.y0 > e.y1 || f.y1 < e.y0) continue;
            const Meet m = meet(e.a, e.b, f.a, f.b);
            if (m == Meet::No) continue;
            if (e.ring != f.ring) {
                if (m != Meet::Touch) return "a hole crosses the outline or another hole";
                touches[e.ring] = touches[f.ring] = true;
                // the end of one edge that lies on the other
                std::pair<double, Point> best{HUGE_VAL, {}};
                for (const auto& [p, other] : {std::pair{e.a, &f}, {e.b, &f}, {f.a, &e}, {f.b, &e}})
                    if (const double d = distanceToSegment(p, other->a, other->b); d < best.first) best = {d, p};
                meetings[{best.second.x, best.second.y}].insert({e.ring, f.ring});
                continue;
            }
            const uint32_t n = uint32_t(g.parts[e.ring].size()) - 1, d = e.index > f.index ? e.index - f.index : f.index - e.index;
            const bool neighbours = d == 1 || d == n - 1;  // these share a vertex
            if (!neighbours || m == Meet::Overlap) return "the outline crosses or touches itself";
        }
    }
    if (g.parts.size() == 1) return {};
    const Strips strips(edges, g.bounds());
    std::vector<int8_t> in(g.parts.size());
    for (uint32_t r = 1; r < g.parts.size(); ++r) {
        // no edges cross, so one vertex tells for the ring, unless it lies on another one
        for (const auto& p : g.parts[r]) {
            strips.locate(p, in);
            if (in[0] == 0) return "a hole lies outside the outline";
            for (uint32_t k = 1; k < g.parts.size(); ++k)
                if (k != r && in[k] == 1) return "a hole lies inside another hole";
            if (!touches[r]) break;
        }
    }
    // rings that touch in a closed chain cut the inside in two
    std::vector<uint32_t> chain(g.parts.size());
    std::iota(chain.begin(), chain.end(), 0);
    const auto rootOf = [&](uint32_t r) {
        while (chain[r] != r) r = chain[r] = chain[chain[r]];
        return r;
    };
    for (const auto& [point, rings] : meetings)
        for (auto r = std::next(rings.begin()); r != rings.end(); ++r) {
            const uint32_t a = rootOf(*rings.begin()), b = rootOf(*r);
            if (a == b) return "a hole cuts the polygon in two";
            chain[a] = b;
        }
    return {};
}

double distanceToSegment(Point p, Point a, Point b) {
    const Point q = nearestOnSegment(p, a, b);
    return std::hypot(p.x - q.x, p.y - q.y);
}

Point nearestOnSegment(Point p, Point a, Point b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    const double t = l > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l, 0., 1.) : 0;
    return {a.x + t * dx, a.y + t * dy};
}

bool inside(const Geometry& polygon, Point p) {
    bool in = false;
    if (polygon.type != Geometry::Type::Polygon) return false;
    for (const auto& r : polygon.parts)
        for (size_t i = 0; i + 1 < r.size(); ++i)
            if ((r[i].y > p.y) != (r[i + 1].y > p.y) && p.x < r[i].x + (p.y - r[i].y) / (r[i + 1].y - r[i].y) * (r[i + 1].x - r[i].x)) in = !in;
    return in;
}

std::vector<Point> simplifyRing(const std::vector<Point>& ring, double tolerance) {
    const auto r = dedupe(ring, true);
    if (r.size() <= 4) return r;
    // Douglas-Peucker on two halves, split at the point farthest from the start
    size_t far = 1;
    const auto fromStart = [&](size_t i) { return std::hypot(r[i].x - r[0].x, r[i].y - r[0].y); };
    for (size_t i = 1; i + 1 < r.size(); ++i)
        if (fromStart(i) > fromStart(far)) far = i;
    std::vector<bool> keep(r.size());
    keep[0] = keep[far] = keep[r.size() - 1] = true;
    std::vector<std::pair<size_t, size_t>> todo = {{0, far}, {far, r.size() - 1}};
    while (!todo.empty()) {
        const auto [a, b] = todo.back();
        todo.pop_back();
        size_t best = 0;
        double most = tolerance;
        for (size_t i = a + 1; i < b; ++i)
            if (const double d = distanceToSegment(r[i], r[a], r[b]); d > most) most = d, best = i;
        if (best) keep[best] = true, todo.push_back({a, best}), todo.push_back({best, b});
    }
    std::vector<Point> out;
    for (size_t i = 0; i < r.size(); ++i)
        if (keep[i]) out.push_back(r[i]);
    return out;
}

std::vector<Point> ellipseInBox(Point a, Point b, int vertices) {
    std::vector<Point> out;
    for (int i = 0; i < vertices; ++i) {
        const double t = 2 * M_PI * i / vertices;
        out.push_back({(a.x + b.x) / 2 + std::fabs(a.x - b.x) / 2 * std::cos(t), (a.y + b.y) / 2 + std::fabs(a.y - b.y) / 2 * std::sin(t)});
    }
    out.push_back(out.front());
    return out;
}

}  // namespace cs
