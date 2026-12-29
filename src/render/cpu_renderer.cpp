#include "render/cpu_renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "core/parallel.h"
#include "render/marks.h"

// Built twice, the faster copy chosen at run time, so one program suits every CPU.
#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#define CS_MULTIARCH __attribute__((target_clones("avx2", "default")))
#else
#define CS_MULTIARCH
#endif

namespace cs {
namespace {

constexpr int kBand = 32;  // rows drawn by one task

double msSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

/// a + (b - a) * t / 256 per channel
inline uint32_t mix(uint32_t a, uint32_t b, uint32_t t) {
    const uint32_t rb = (((a & 0xff00ff) * (256 - t) + (b & 0xff00ff) * t) >> 8) & 0xff00ff;
    const uint32_t g = (((a & 0x00ff00) * (256 - t) + (b & 0x00ff00) * t) >> 8) & 0x00ff00;
    return 0xff000000 | rb | g;
}

/// One row of a tile, bilinear. u is the source position in 1/65536 px.
CS_MULTIARCH void sampleRow(const uint32_t* a, const uint32_t* b, uint32_t fy, int64_t u, int64_t du, int last, uint32_t* to, int n) {
    for (int i = 0; i < n; ++i) {
        const int64_t p = u + du * i;
        const int x = int(p >> 16);
        const uint32_t fx = uint32_t(p >> 8) & 255;
        const int x0 = std::clamp(x, 0, last), x1 = std::clamp(x + 1, 0, last);
        to[i] = mix(mix(a[x0], a[x1], fx), mix(b[x0], b[x1], fx), fy);
    }
}

CS_MULTIARCH void blendSpan(uint32_t* to, int n, uint32_t color, uint32_t alpha) {
    for (int i = 0; i < n; ++i) to[i] = mix(to[i], color, alpha);
}

/// `fade`: how much of 256 is white instead of the image.
void drawQuad(const TileQuad& q, const View& view, int tileSize, int y0, int y1, uint32_t fade, uint32_t* pixels) {
    y0 = std::max(y0, q.y0), y1 = std::min(y1, q.y1);
    if (y0 >= y1 || !q.tile) return;
    const Tile& t = *q.tile;
    const double perPixel = 1 / (view.scale * double(1 << q.source.level));  // tile px per screen px
    const double u0 = (view.x + (q.x0 + 0.5) / view.scale) / double(1 << q.source.level) - double(q.source.col) * tileSize - 0.5;
    for (int y = y0; y < y1; ++y) {
        const double v = (view.y + (y + 0.5) / view.scale) / double(1 << q.source.level) - double(q.source.row) * tileSize - 0.5;
        const int row = int(std::floor(v));
        const int r0 = std::clamp(row, 0, t.height - 1), r1 = std::clamp(row + 1, 0, t.height - 1);
        sampleRow(&t.pixels[size_t(r0) * t.width], &t.pixels[size_t(r1) * t.width], uint32_t((v - row) * 256),
                  std::llround(u0 * 65536), std::llround(perPixel * 65536), t.width - 1, pixels + size_t(y) * view.width + q.x0,
                  q.x1 - q.x0);
        if (fade) blendSpan(pixels + size_t(y) * view.width + q.x0, q.x1 - q.x0, 0xffffffff, fade);
    }
}

/// Labels are not blended with their neighbours: each screen pixel has the label of the mask pixel it lies in.
void drawMaskQuad(const TileQuad& q, const MaskColors& colors, const View& view, int tileSize, int y0, int y1, uint32_t alpha, uint32_t* pixels) {
    y0 = std::max(y0, q.y0), y1 = std::min(y1, q.y1);
    if (y0 >= y1 || !q.tile || q.tile->labels.empty()) return;
    const Tile& t = *q.tile;
    const double down = double(1 << q.source.level);
    const int64_t du = std::llround(65536 / (view.scale * down));
    const int64_t u0 = std::llround(((view.x + (q.x0 + 0.5) / view.scale) / down - double(q.source.col) * tileSize) * 65536);
    for (int y = y0; y < y1; ++y) {
        const double v = (view.y + (y + 0.5) / view.scale) / down - double(q.source.row) * tileSize;
        const uint8_t* from = &t.labels[size_t(std::clamp(int(std::floor(v)), 0, t.height - 1)) * t.width];
        uint32_t* to = pixels + size_t(y) * view.width + q.x0;
        for (int i = 0; i < q.x1 - q.x0; ++i)
            if (const uint32_t color = colors[from[std::clamp(int((u0 + du * i) >> 16), 0, t.width - 1)]]) to[i] = mix(to[i], color, alpha);
    }
}

/// A polygon to draw as a shape, simplified if it has many vertices.
struct Shape {
    const PolygonSet* set;
    uint32_t index;
    const PolygonSet::Simplified* detail;  // or null
    uint32_t color;
    uint32_t alpha;  // of the fill, of 256
};

/// Draws shapes into the rows [y0, y1). Every band draws the same pixels it would
/// as part of a larger one, so no seams show between bands.
class BandPainter {
public:
    /// `lineAlpha`: of the outlines, of 256.
    BandPainter(const View& view, uint32_t* pixels, int y0, int y1, uint32_t lineAlpha)
        : view_(view), pixels_(pixels), y0_(y0), y1_(y1), lineAlpha_(lineAlpha), crossings_(size_t(y1 - y0)) {
        if (lineAlpha_ < 256) stamps_.resize(size_t(y1 - y0) * view.width);
    }

    void draw(const Shape& s) {
        const Rings& rings = s.detail ? s.detail->rings : s.set->rings;
        const uint32_t r0 = s.detail ? 0 : s.set->firstRing[s.index];
        const uint32_t r1 = s.detail ? rings.rings() : s.set->firstRing[s.index + 1];
        const float* xy = rings.xy.data();
        if (s.set->kind() == ShapeKind::Point) return point(sx(xy[2 * rings.ringStart[r0]]), sy(xy[2 * rings.ringStart[r0] + 1]), s.color);
        if (s.alpha) {
            forEdges(s, rings, r0, r1, true, [&](uint32_t v) { cross(xy + 2 * v); });
            fill(s.color, s.alpha);
        }
        ++stamp_;
        // an open line has no inside to tell it apart, so it is two pixels wide
        for (int k = 0; k < (s.set->kind() == ShapeKind::Line ? 4 : 1); ++k)
            forEdges(s, rings, r0, r1, false, [&](uint32_t v) { line(xy + 2 * v, s.color, k & 1, k >> 1); });
    }

private:
    float sx(float x) const { return float((x - view_.x) * view_.scale); }
    float sy(float y) const { return float((y - view_.y) * view_.scale); }

    /// For fills the edges left of the view count too: they open the span.
    template <class F>
    void forEdges(const Shape& s, const Rings& rings, uint32_t r0, uint32_t r1, bool filling, F&& f) const {
        if (!s.detail) {
            for (uint32_t r = r0; r < r1; ++r)
                for (uint32_t v = rings.ringStart[r]; v + 1 < rings.ringStart[r + 1]; ++v) f(v);
            return;
        }
        for (const auto& run : s.detail->runs) {
            if (sy(run.box.y1) < float(y0_) - 2 || sy(run.box.y0) > float(y1_) + 1 || sx(run.box.x0) > float(view_.width) + 1) continue;
            if (!filling && sx(run.box.x1) < -2) continue;
            for (uint32_t v = run.first; v < run.last; ++v) f(v);
        }
    }

    void cross(const float* e) {
        float ax = sx(e[0]), ay = sy(e[1]), bx = sx(e[2]), by = sy(e[3]);
        if (ay > by) std::swap(ax, bx), std::swap(ay, by);
        // rows whose centre lies in [ay, by)
        if (by < float(y0_) || ay > float(y1_)) return;
        const int from = std::max(y0_, int(std::ceil(ay - 0.5f))), to = std::min(y1_ - 1, int(std::ceil(by - 0.5f)) - 1);
        if (from > to) return;
        const float slope = (bx - ax) / (by - ay);
        for (int y = from; y <= to; ++y) crossings_[size_t(y - y0_)].push_back(ax + (float(y) + 0.5f - ay) * slope);
        top_ = std::min(top_, from), bottom_ = std::max(bottom_, to);
    }

    void fill(uint32_t color, uint32_t alpha) {
        const auto pixel = [&](float x) { return int(std::ceil(std::clamp(x, -1.f, float(view_.width) + 1) - 0.5f)); };
        for (int y = top_; y <= bottom_; ++y) {
            auto& row = crossings_[size_t(y - y0_)];
            std::sort(row.begin(), row.end());
            if (row.size() % 2) row.push_back(float(view_.width) + 1);  // the closing edge is right of the view
            for (size_t k = 0; k + 1 < row.size(); k += 2) {
                const int a = std::max(0, pixel(row[k])), b = std::min(view_.width, pixel(row[k + 1]));
                if (a < b) blendSpan(pixels_ + size_t(y) * view_.width + a, b - a, color, alpha);
            }
            row.clear();
        }
        top_ = y1_, bottom_ = -1;
    }

    /// A disc with a darker rim.
    void point(float x, float y, uint32_t color) {
        const int d = pointDiameter(view_.scale), r = d / 2;
        const int cx = int(std::floor(x)), cy = int(std::floor(y));
        const float out = float(r) + 0.35f, in = out - 1;
        const uint32_t rim = mix(color, 0xff000000, 128);
        ++stamp_;
        for (int j = std::max(-r, y0_ - cy); j <= std::min(r, y1_ - 1 - cy); ++j)
            for (int i = std::max(-r, -cx); i <= std::min(r, view_.width - 1 - cx); ++i)
                if (const float q = float(i * i + j * j); q <= out * out) put(cx + i, cy + j, d >= 7 && q > in * in ? rim : color);
    }

    void line(const float* e, uint32_t color, int right, int down) {
        const float ax = sx(e[0]) + float(right), ay = sy(e[1]) + float(down), bx = sx(e[2]) + float(right), by = sy(e[3]) + float(down);
        const float w = float(view_.width);
        if (std::max(ay, by) < float(y0_) || std::min(ay, by) >= float(y1_) || std::max(ax, bx) < 0 || std::min(ax, bx) >= w) return;
        const int n = std::max(1, int(std::ceil(std::max(std::fabs(bx - ax), std::fabs(by - ay)))));
        const float dx = (bx - ax) / float(n), dy = (by - ay) / float(n);
        int i0 = 0, i1 = n;
        const auto clip = [&](float a, float d, float lo, float hi) {  // steps with a + d * i in [lo, hi), one spare each side
            if (d == 0) return;
            float t0 = (lo - a) / d, t1 = (hi - a) / d;
            if (t0 > t1) std::swap(t0, t1);
            i0 = std::max(i0, int(std::max(t0, 0.f)) - 1), i1 = std::min(i1, int(std::min(t1, float(n))) + 1);
        };
        if (n > 4) clip(ay, dy, float(y0_), float(y1_)), clip(ax, dx, 0, w);
        for (int i = i0; i <= i1; ++i) {
            const int x = int(std::floor(ax + dx * float(i))), y = int(std::floor(ay + dy * float(i)));
            if (y >= y0_ && y < y1_ && unsigned(x) < unsigned(view_.width)) put(x, y, color);
        }
    }

    /// One outline passes some pixels more than once, but a translucent one covers each once.
    void put(int x, int y, uint32_t color) {
        uint32_t& to = pixels_[size_t(y) * view_.width + x];
        if (lineAlpha_ == 256) {
            to = color;
        } else if (uint32_t& stamp = stamps_[size_t(y - y0_) * view_.width + x]; stamp != stamp_) {
            stamp = stamp_;
            to = mix(to, color, lineAlpha_);
        }
    }

    const View& view_;
    uint32_t* pixels_;
    const int y0_, y1_;
    const uint32_t lineAlpha_;
    std::vector<uint32_t> stamps_;  // the last outline drawn over each pixel
    uint32_t stamp_ = 0;
    std::vector<std::vector<float>> crossings_;
    int top_ = y1_, bottom_ = -1;
};

}  // namespace

DrawStats drawOnCpu(const TilePlan& plan, const Scene& scene, const View& view, uint32_t* pixels, const std::vector<MaskPlan>& masks) {
    DrawStats stats;
    auto start = std::chrono::steady_clock::now();
    const int bands = (view.height + kBand - 1) / kBand;
    const auto of256 = [](float opacity) { return uint32_t(std::lround(std::clamp(opacity, 0.f, 1.f) * 256)); };
    const uint32_t fade = 256 - of256(scene.style.imageOpacity), alpha = of256(scene.style.annotationOpacity);
    const uint32_t maskAlpha = of256(scene.style.maskOpacity);
    parallelFor(bands, [&](int b) {
        const int y0 = b * kBand, y1 = std::min(view.height, y0 + kBand);
        std::fill(pixels + size_t(y0) * view.width, pixels + size_t(y1) * view.width, scene.style.background);
        for (const auto& q : plan.quads) drawQuad(q, view, plan.tileSize, y0, y1, fade, pixels);
        if (maskAlpha)
            for (const auto& m : masks)
                for (const auto& q : m.tiles.quads) drawMaskQuad(q, *m.colors, view, m.tiles.tileSize, y0, y1, maskAlpha, pixels);
    });
    stats.imageMs = msSince(start);

    start = std::chrono::steady_clock::now();
    // Shapes in view, in drawing order, listed per band they touch.
    std::vector<Shape> shapes;
    std::vector<std::vector<uint32_t>> perBand(static_cast<size_t>(bands));
    const float minArea = float(scene.style.minShapeArea / (view.scale * view.scale));
    for (const auto& g : scene.groups) {
        const PolygonSet& set = *g.polygons;
        for (const auto& c : set.chunks) {
            if (c.box.x0 > view.right() || c.box.x1 < view.x || c.box.y0 > view.bottom() || c.box.y1 < view.y) continue;
            const uint32_t end = c.first + set.countAtLeast(c, minArea);
            g.forRuns(c.first, end, [&](uint32_t first, uint32_t last) {
                for (uint32_t i = first; i < last; ++i) {
                    const Box& b = set.boxes[i];
                    if (b.x0 > view.right() || b.x1 < view.x || b.y0 > view.bottom() || b.y1 < view.y) continue;
                    const int from = std::max(0, int(std::floor((b.y0 - view.y) * view.scale)) / kBand);
                    const int to = std::min(bands - 1, int(std::floor((b.y1 - view.y) * view.scale) + (set.kind() == ShapeKind::Line)) / kBand);
                    for (int k = from; k <= to; ++k) perBand[size_t(k)].push_back(uint32_t(shapes.size()));
                    shapes.push_back({&set, i, set.simplified(i, view.scale), g.color, of256(scene.fillAlpha(g))});
                }
            });
        }
    }
    parallelFor(bands, [&](int b) {
        if (perBand[size_t(b)].empty()) return;
        BandPainter painter(view, pixels, b * kBand, std::min(view.height, (b + 1) * kBand), alpha);
        for (const uint32_t s : perBand[size_t(b)]) painter.draw(shapes[s]);
    });
    stats.shapes = long(shapes.size());
    if (alpha == 256) {
        stats.marks = drawMarks(scene, view, pixels);
    } else {
        std::vector<uint32_t> marks(size_t(view.width) * view.height);
        stats.marks = drawMarks(scene, view, marks.data());
        parallelFor(stats.marks ? bands : 0, [&](int b) {
            const size_t end = size_t(std::min(view.height, (b + 1) * kBand)) * view.width;
            for (size_t i = size_t(b) * kBand * view.width; i < end; ++i)
                if (marks[i]) pixels[i] = mix(pixels[i], marks[i], alpha);
        });
    }
    stats.annotationMs = msSince(start);
    return stats;
}

}  // namespace cs
