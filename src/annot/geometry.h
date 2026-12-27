#pragma once
#include <QJsonObject>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace cs {

struct Point {
    double x = 0, y = 0;
    bool operator==(const Point&) const = default;
};

/// One annotation object in level-0 pixels, with the full precision of the store.
/// A polygon has its outline first, then its holes; every ring ends with its first point.
struct Geometry {
    enum class Type { Point = 1, Line = 2, Polygon = 3 };  // the WKB codes
    Type type = Type::Polygon;
    std::vector<std::vector<Point>> parts;
    bool operator==(const Geometry&) const = default;

    struct Bounds {
        double x0, y0, x1, y1;
        Point centre() const { return {(x0 + x1) / 2, (y0 + y1) / 2}; }
    };
    Bounds bounds() const;
    double area() const;    // of a polygon, without its holes
    double length() const;  // of a line, or of all rings of a polygon
    size_t vertices() const;
};

/// Little-endian WKB and GeoJSON, as in the stores and the edit log. Both readers
/// throw std::runtime_error for anything but a plain point, line or polygon.
Geometry fromWkb(std::span<const uint8_t> wkb);
std::vector<uint8_t> toWkb(const Geometry& g);
Geometry fromJson(const QJsonObject& json);
QJsonObject toJson(const Geometry& g);

/// Without repeated vertices, rings closed.
Geometry clean(const Geometry& g);
/// Why a cleaned geometry cannot be saved, or empty. The rules are those of the OGC,
/// as the browser version's server applies them.
std::string problem(const Geometry& g);

/// Leaves out the vertices of a closed ring that lie within `tolerance` of the result.
std::vector<Point> simplifyRing(const std::vector<Point>& ring, double tolerance);
std::vector<Point> ellipseInBox(Point a, Point b, int vertices = 64);

double distanceToSegment(Point p, Point a, Point b);
Point nearestOnSegment(Point p, Point a, Point b);
bool inside(const Geometry& polygon, Point p);

}  // namespace cs
