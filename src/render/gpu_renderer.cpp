#include "render/gpu_renderer.h"

#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLShaderProgram>
#include <QOpenGLVersionFunctionsFactory>
#include <QVector4D>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <list>
#include <stdexcept>
#include <unordered_map>

#include "render/marks.h"

namespace cs {
namespace {

using GL = QOpenGLFunctions_3_3_Core;

constexpr size_t kUploadPiece = 16u << 20;  // bytes of polygons
constexpr double kUploadMs = 20;            // per frame, spent on such pieces
constexpr int kTilesPerFrame = 8;
constexpr int kMaskTilesPerFrame = 24;  // a quarter of the size, mostly less
constexpr size_t kMaxTextures = 512;  // 1 MB each
constexpr GLuint kRestart = 0xffffffffu;

double msSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

QSurfaceFormat wantedFormat() {
    QSurfaceFormat f;
    f.setVersion(3, 3);
    f.setProfile(QSurfaceFormat::CoreProfile);
    return f;
}

/// Polygons of one group on the GPU, filled over several frames.
struct PolygonBuffers {
    GLuint array = 0, vertices = 0, lines = 0, triangles = 0;
    size_t uploaded = 0, total = 0;
    PolygonSetPtr set;
    bool used = false;

    bool ready() const { return uploaded == total; }
    /// First line index of polygon i: one per vertex and one restart per ring before it.
    size_t lineStart(uint32_t i) const {
        const uint32_t r = set->firstRing[i];
        return size_t(set->rings.ringStart[r]) + r;
    }
};

}  // namespace

struct GpuRenderer::Impl {
    GL* gl = nullptr;
    std::unique_ptr<QOpenGLShaderProgram> tiles, masks, shapes, points, cover, overlay;
    GLuint empty = 0;  // vertex array without attributes
    GLuint marks = 0, maskColors = 0;
    int marksWidth = 0, marksHeight = 0;
    std::vector<uint32_t> markPixels;

    /// A tile of the image or of a mask.
    struct TextureKey {
        uint64_t source;  // TileCache::id
        TileKey tile;
        bool operator==(const TextureKey&) const = default;
    };
    struct TextureKeyHash {
        size_t operator()(const TextureKey& k) const { return TileKeyHash()(k.tile) ^ size_t(k.source * 0x9e3779b97f4a7c15ull); }
    };
    struct Texture {
        GLuint id;
        std::list<TextureKey>::iterator use;
    };
    std::unordered_map<TextureKey, Texture, TextureKeyHash> textures;
    std::list<TextureKey> uses;
    std::vector<uint64_t> sources;  // the textures are of these
    std::unordered_map<const PolygonSet*, PolygonBuffers> polygons;

    ~Impl() {
        if (!gl || !QOpenGLContext::currentContext()) return;
        clearTextures();
        for (auto& [k, p] : polygons) release(p);
        gl->glDeleteTextures(1, &marks);
        gl->glDeleteTextures(1, &maskColors);
        gl->glDeleteVertexArrays(1, &empty);
    }

    void clearTextures() { keepTextures({}); }

    /// Deletes the textures of all other sources.
    void keepTextures(std::vector<uint64_t> of) {
        if (of == sources) return;
        sources = std::move(of);
        std::erase_if(textures, [&](const auto& e) {
            if (std::find(sources.begin(), sources.end(), e.first.source) != sources.end()) return false;
            gl->glDeleteTextures(1, &e.second.id);
            uses.erase(e.second.use);
            return true;
        });
    }

    void release(PolygonBuffers& p) {
        const GLuint buffers[] = {p.vertices, p.lines, p.triangles};
        gl->glDeleteBuffers(3, buffers);
        gl->glDeleteVertexArrays(1, &p.array);
    }

    static std::unique_ptr<QOpenGLShaderProgram> program(const char* vertex, const char* fragment) {
        auto p = std::make_unique<QOpenGLShaderProgram>();
        const QByteArray head = "#version 330 core\n";
        if (!p->addShaderFromSourceCode(QOpenGLShader::Vertex, head + vertex) ||
            !p->addShaderFromSourceCode(QOpenGLShader::Fragment, head + fragment) || !p->link())
            throw std::runtime_error("OpenGL shader: " + p->log().toStdString());
        return p;
    }

    GLuint makeTexture(int w, int h, const uint32_t* pixels, GLint filter) {
        const GLuint id = emptyTexture(filter);
        gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
        return id;
    }
    GLuint makeLabels(int w, int h, const uint8_t* labels) {
        const GLuint id = emptyTexture(GL_NEAREST);
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, labels);
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        return id;
    }
    GLuint emptyTexture(GLint filter) {
        GLuint id = 0;
        gl->glGenTextures(1, &id);
        gl->glBindTexture(GL_TEXTURE_2D, id);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return id;
    }

    /// The tile's texture, or 0 when this frame's uploads are used up.
    GLuint texture(const TextureKey& key, const Tile& tile, int& uploads) {
        if (const auto it = textures.find(key); it != textures.end()) {
            uses.splice(uses.begin(), uses, it->second.use);
            return it->second.id;
        }
        if (uploads <= 0) return 0;
        --uploads;
        uses.push_front(key);
        const GLuint id = tile.labels.empty() ? makeTexture(tile.width, tile.height, tile.pixels.data(), GL_LINEAR) : makeLabels(tile.width, tile.height, tile.labels.data());
        textures[key] = {id, uses.begin()};
        while (uses.size() > kMaxTextures) {
            const auto old = textures.find(uses.back());
            gl->glDeleteTextures(1, &old->second.id);
            textures.erase(old);
            uses.pop_back();
        }
        return id;
    }

    PolygonBuffers& buffers(const PolygonSetPtr& set) {
        PolygonBuffers& p = polygons[set.get()];
        p.used = true;
        if (p.set) return p;
        p.set = set;
        const Rings& r = set->rings;
        const size_t sizes[] = {r.xy.size() * 4, lineBytes(*set), set->triangles().indices.size() * 4};
        p.total = sizes[0] + sizes[1] + sizes[2];
        gl->glGenVertexArrays(1, &p.array);
        gl->glBindVertexArray(p.array);
        for (auto [id, size] : {std::pair{&p.vertices, sizes[0]}, {&p.lines, sizes[1]}, {&p.triangles, sizes[2]}}) {
            gl->glGenBuffers(1, id);
            gl->glBindBuffer(GL_ARRAY_BUFFER, *id);
            gl->glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(size), nullptr, GL_STATIC_DRAW);
        }
        gl->glBindBuffer(GL_ARRAY_BUFFER, p.vertices);
        gl->glEnableVertexAttribArray(0);
        gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        gl->glBindVertexArray(0);
        return p;
    }

    static size_t lineBytes(const PolygonSet& set) {
        return set.kind() == ShapeKind::Point ? 0 : (size_t(set.rings.vertices()) + set.rings.rings()) * 4;
    }

    /// Line indices [from, from + n): the vertices of every ring in turn, a restart after each.
    static std::vector<uint32_t> lineIndices(const Rings& r, size_t from, size_t n) {
        std::vector<uint32_t> out(n);
        // ring k starts at ringStart[k] + k
        uint32_t lo = 0, hi = r.rings();
        while (hi - lo > 1) {
            const uint32_t mid = (lo + hi) / 2;
            (size_t(r.ringStart[mid]) + mid <= from ? lo : hi) = mid;
        }
        for (size_t i = 0; i < n; ++i) {
            const size_t v = from + i - lo;
            if (v == r.ringStart[lo + 1]) out[i] = kRestart, ++lo;
            else out[i] = uint32_t(v);
        }
        return out;
    }

    /// Uploads the next `budget` bytes.
    void upload(PolygonBuffers& p, size_t budget) {
        const Rings& r = p.set->rings;
        const auto& t = p.set->triangles();
        const struct {
            GLuint buffer;
            const void* data;  // null: line indices, made as needed
            size_t size;
        } parts[] = {{p.vertices, r.xy.data(), r.xy.size() * 4},
                     {p.lines, nullptr, lineBytes(*p.set)},
                     {p.triangles, t.indices.data(), t.indices.size() * 4}};
        size_t before = 0;
        for (const auto& part : parts) {
            if (p.uploaded < before + part.size && p.uploaded >= before && budget > 0) {
                const size_t at = p.uploaded - before, n = std::min(budget, part.size - at);
                gl->glBindBuffer(GL_ARRAY_BUFFER, part.buffer);
                std::vector<uint32_t> made;
                if (!part.data) made = lineIndices(r, at / 4, n / 4);
                gl->glBufferSubData(GL_ARRAY_BUFFER, GLintptr(at), GLsizeiptr(n),
                                    part.data ? static_cast<const char*>(part.data) + at : reinterpret_cast<const char*>(made.data()));
                p.uploaded += n, budget -= n;
            }
            before += part.size;
        }
    }
};

std::string GpuRenderer::findDevice() {
    QOpenGLContext context;
    context.setFormat(wantedFormat());
    if (!context.create()) return {};
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    if (!context.makeCurrent(&surface)) return {};
    std::string name;
    if (auto* gl = QOpenGLVersionFunctionsFactory::get<GL>(&context)) {
        name = reinterpret_cast<const char*>(gl->glGetString(GL_RENDERER));
        for (const char* onCpu : {"llvmpipe", "softpipe", "swrast", "Software Rasterizer", "SVGA3D", "GDI Generic", "Basic Render"})
            if (name.find(onCpu) != std::string::npos) name.clear();
    }
    context.doneCurrent();
    return name;
}

GpuRenderer::GpuRenderer() : impl_(std::make_unique<Impl>()) {}
GpuRenderer::~GpuRenderer() = default;

void GpuRenderer::initialize() {
    auto& d = *impl_;
    d.gl = QOpenGLVersionFunctionsFactory::get<GL>(QOpenGLContext::currentContext());
    if (!d.gl) throw std::runtime_error("OpenGL 3.3 is not available");
    // a rectangle in device pixels, y down, with texture coordinates `part`
    static constexpr const char* rectangle = R"(
        uniform vec4 rect; uniform vec4 part; uniform vec2 size; out vec2 uv;
        void main() {
            vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1);
            vec2 p = mix(rect.xy, rect.zw, c) / size;
            uv = mix(part.xy, part.zw, c);
            gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
        })";
    d.tiles = Impl::program(rectangle, "uniform sampler2D image; uniform float opacity; in vec2 uv; out vec4 color; void main() { color = vec4(mix(vec3(1.0), texture(image, uv).rgb, opacity), 1.0); }");
    // the label of the pixel, then its colour; not shown: transparent
    d.masks = Impl::program(rectangle, "uniform sampler2D image; uniform sampler2D colors; uniform float opacity; in vec2 uv; out vec4 color; void main() { color = texelFetch(colors, ivec2(int(texture(image, uv).r * 255.0 + 0.5), 0), 0); if (color.a == 0.0) discard; color.a = opacity; }");
    d.cover = Impl::program(rectangle, "uniform vec4 fill; in vec2 uv; out vec4 color; void main() { color = fill; }");
    d.overlay = Impl::program(rectangle, "uniform sampler2D image; uniform float opacity; in vec2 uv; out vec4 color; void main() { color = texture(image, uv); if (color.a == 0.0) discard; color.a = opacity; }");
    d.shapes = Impl::program(R"(
        layout(location = 0) in vec2 at; uniform vec2 origin; uniform vec2 scale;
        void main() { vec2 p = (at - origin) * scale; gl_Position = vec4(p.x - 1.0, 1.0 - p.y, 0.0, 1.0); })",
                             "uniform vec4 fill; out vec4 color; void main() { color = fill; }");
    // the disc of the CPU renderer, pixel by pixel
    d.points = Impl::program(R"(
        layout(location = 0) in vec2 at; uniform vec2 origin; uniform float zoom; uniform vec2 size; uniform float diameter;
        void main() {
            vec2 p = (floor((at - origin) * zoom) + 0.5) / size;
            gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
            gl_PointSize = diameter;
        })",
                             R"(
        uniform vec4 fill; uniform float diameter; out vec4 color;
        void main() {
            float q = length(gl_PointCoord * diameter - 0.5 * diameter), rim = floor(diameter / 2.0) + 0.35;
            if (q > rim) discard;
            color = vec4(diameter >= 7.0 && q > rim - 1.0 ? fill.rgb * 0.5 : fill.rgb, fill.a);
        })");
    d.gl->glGenVertexArrays(1, &d.empty);
}

bool GpuRenderer::draw(const TilePlan& plan, const Scene& scene, const View& view, DrawStats* stats, const std::vector<MaskPlan>& masks) {
    auto& d = *impl_;
    GL* gl = d.gl;
    auto start = std::chrono::steady_clock::now();
    const auto channel = [](uint32_t c, int shift) { return float(c >> shift & 255) / 255.f; };
    const uint32_t bg = scene.style.background;
    gl->glViewport(0, 0, view.width, view.height);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_BLEND);
    gl->glClearColor(channel(bg, 16), channel(bg, 8), channel(bg, 0), 1);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    std::vector<uint64_t> sources;
    if (plan.source) sources.push_back(plan.source->id());
    for (const auto& m : masks) sources.push_back(m.tiles.source->id());
    d.keepTextures(std::move(sources));
    bool more = false;
    int uploads = kTilesPerFrame;
    gl->glBindVertexArray(d.empty);
    d.tiles->bind();
    d.tiles->setUniformValue("size", float(view.width), float(view.height));
    d.tiles->setUniformValue("opacity", scene.style.imageOpacity);
    const auto drawTiles = [&](const TilePlan& p, QOpenGLShaderProgram& with) {
        for (const auto& q : p.quads) {
            if (!q.tile || q.tile->blank()) continue;
            const GLuint id = d.texture({p.source->id(), q.source}, *q.tile, uploads);
            if (!id) {
                more = true;
                continue;
            }
            const double down = double(1 << q.source.level);
            const auto u = [&](int x) { return float(((view.x + x / view.scale) / down - double(q.source.col) * p.tileSize) / q.tile->width); };
            const auto v = [&](int y) { return float(((view.y + y / view.scale) / down - double(q.source.row) * p.tileSize) / q.tile->height); };
            gl->glBindTexture(GL_TEXTURE_2D, id);
            with.setUniformValue("rect", float(q.x0), float(q.y0), float(q.x1), float(q.y1));
            with.setUniformValue("part", u(q.x0), v(q.y0), u(q.x1), v(q.y1));
            gl->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    };
    drawTiles(plan, *d.tiles);
    if (!masks.empty() && scene.style.maskOpacity > 0) {
        gl->glEnable(GL_BLEND);
        gl->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);  // the picture stays opaque
        d.masks->bind();
        d.masks->setUniformValue("size", float(view.width), float(view.height));
        d.masks->setUniformValue("opacity", scene.style.maskOpacity);
        d.masks->setUniformValue("colors", 1);
        uploads = kMaskTilesPerFrame;
        for (const auto& m : masks) {
            gl->glActiveTexture(GL_TEXTURE1);
            if (!d.maskColors) d.maskColors = d.makeTexture(256, 1, m.colors->data(), GL_NEAREST);
            gl->glBindTexture(GL_TEXTURE_2D, d.maskColors);
            gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, m.colors->data());
            gl->glActiveTexture(GL_TEXTURE0);
            drawTiles(m.tiles, *d.masks);
        }
        gl->glDisable(GL_BLEND);
    }
    if (stats) stats->imageMs = msSince(start);

    start = std::chrono::steady_clock::now();
    for (auto& [set, p] : d.polygons) p.used = false;
    bool uploaded = false;  // at least one piece per frame, however slow
    const auto mayUpload = [&] { return !uploaded || msSince(start) < kUploadMs; };
    d.shapes->bind();
    d.shapes->setUniformValue("origin", float(view.x), float(view.y));
    d.shapes->setUniformValue("scale", float(2 * view.scale / view.width), float(2 * view.scale / view.height));
    gl->glEnable(GL_PRIMITIVE_RESTART);
    gl->glPrimitiveRestartIndex(kRestart);
    gl->glEnable(GL_BLEND);
    gl->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);  // the picture stays opaque
    const float minArea = float(scene.style.minShapeArea / (view.scale * view.scale));
    std::vector<GLsizei> lineCount, triangleCount;
    std::vector<const void*> lineAt, triangleAt;
    std::vector<GLint> pointAt;
    long shapes = 0;
    for (const auto& g : scene.groups) {
        // reserving memory for every group in one frame would take long
        if (!mayUpload() && !d.polygons.contains(g.polygons.get())) {
            more = true;
            continue;
        }
        PolygonBuffers& p = d.buffers(g.polygons);
        while (!p.ready() && mayUpload()) {
            d.upload(p, kUploadPiece);
            uploaded = true;
        }
        if (!p.ready()) {
            more = true;
            continue;
        }
        const PolygonSet& set = *g.polygons;
        const auto& t = set.triangles();
        const ShapeKind kind = set.kind();
        lineCount.clear(), lineAt.clear(), triangleCount.clear(), triangleAt.clear(), pointAt.clear();
        for (const auto& c : set.chunks) {
            if (c.box.x0 > view.right() || c.box.x1 < view.x || c.box.y0 > view.bottom() || c.box.y1 < view.y) continue;
            const uint32_t end = c.first + set.countAtLeast(c, minArea);
            if (end == c.first) continue;
            g.forRuns(c.first, end, [&](uint32_t from, uint32_t to) {
                shapes += to - from;
                if (kind == ShapeKind::Point) {
                    lineCount.push_back(GLsizei(to - from)), pointAt.push_back(GLint(from));  // one vertex each
                    return;
                }
                const size_t l0 = p.lineStart(from), l1 = p.lineStart(to);
                lineCount.push_back(GLsizei(l1 - l0)), lineAt.push_back(reinterpret_cast<const void*>(l0 * 4));
                if (kind == ShapeKind::Line) return;
                const size_t t0 = t.start[from], t1 = t.start[to];
                if (t1 > t0) triangleCount.push_back(GLsizei(t1 - t0)), triangleAt.push_back(reinterpret_cast<const void*>(t0 * 4));
            });
        }
        if (lineCount.empty()) continue;
        const QVector4D color(channel(g.color, 16), channel(g.color, 8), channel(g.color, 0), scene.style.annotationOpacity);
        const float fillAlpha = scene.fillAlpha(g);
        gl->glBindVertexArray(p.array);
        if (kind == ShapeKind::Point) {
            d.points->bind();
            d.points->setUniformValue("origin", float(view.x), float(view.y));
            d.points->setUniformValue("zoom", float(view.scale));
            d.points->setUniformValue("size", float(view.width), float(view.height));
            d.points->setUniformValue("diameter", float(pointDiameter(view.scale)));
            d.points->setUniformValue("fill", color);
            gl->glEnable(GL_PROGRAM_POINT_SIZE);
            gl->glMultiDrawArrays(GL_POINTS, pointAt.data(), lineCount.data(), GLsizei(lineCount.size()));
            gl->glDisable(GL_PROGRAM_POINT_SIZE);
            d.shapes->bind();
            continue;
        }
        if (kind == ShapeKind::Line) {
            // two pixels wide: drawn four times, but every pixel once
            d.shapes->setUniformValue("fill", color);
            gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, p.lines);
            gl->glEnable(GL_STENCIL_TEST);
            gl->glStencilFunc(GL_EQUAL, 0, 1);
            gl->glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
            for (int k = 0; k < 4; ++k) {
                d.shapes->setUniformValue("origin", float(view.x - (k & 1) / view.scale), float(view.y - (k >> 1) / view.scale));
                gl->glMultiDrawElements(GL_LINE_STRIP, lineCount.data(), GL_UNSIGNED_INT, lineAt.data(), GLsizei(lineCount.size()));
            }
            gl->glDisable(GL_STENCIL_TEST);
            gl->glClear(GL_STENCIL_BUFFER_BIT);
            d.shapes->setUniformValue("origin", float(view.x), float(view.y));
            continue;
        }
        if (fillAlpha > 0 && !triangleCount.empty()) {
            d.shapes->setUniformValue("fill", QVector4D(color.toVector3D(), fillAlpha));
            gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, p.triangles);
            gl->glMultiDrawElements(GL_TRIANGLES, triangleCount.data(), GL_UNSIGNED_INT, triangleAt.data(), GLsizei(triangleCount.size()));
        }
        if (fillAlpha > 0) {
            // Even-odd fill without triangles: every ring as a fan flips the stencil of
            // the pixels it covers; then the odd ones are painted, and cleared again.
            gl->glEnable(GL_STENCIL_TEST);
            for (const uint32_t i : t.skipped) {
                const Box& b = set.boxes[i];
                if (set.areas[i] < minArea || g.isHidden(i) || b.x0 > view.right() || b.x1 < view.x || b.y0 > view.bottom() || b.y1 < view.y) continue;
                const size_t at = p.lineStart(i);
                gl->glBindVertexArray(p.array);
                gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, p.lines);
                gl->glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                gl->glStencilFunc(GL_ALWAYS, 0, 1);
                gl->glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
                gl->glDrawElements(GL_TRIANGLE_FAN, GLsizei(p.lineStart(i + 1) - at), GL_UNSIGNED_INT, reinterpret_cast<const void*>(at * 4));
                gl->glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                gl->glStencilFunc(GL_EQUAL, 1, 1);
                gl->glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
                gl->glBindVertexArray(d.empty);
                d.cover->bind();
                d.cover->setUniformValue("size", float(view.width), float(view.height));
                d.cover->setUniformValue("rect", float((b.x0 - view.x) * view.scale) - 1, float((b.y0 - view.y) * view.scale) - 1,
                                         float((b.x1 - view.x) * view.scale) + 1, float((b.y1 - view.y) * view.scale) + 1);
                d.cover->setUniformValue("fill", QVector4D(color.toVector3D(), fillAlpha));
                gl->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                d.shapes->bind();
            }
            gl->glDisable(GL_STENCIL_TEST);
            gl->glBindVertexArray(p.array);
        }
        d.shapes->setUniformValue("fill", color);
        gl->glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, p.lines);
        gl->glMultiDrawElements(GL_LINE_STRIP, lineCount.data(), GL_UNSIGNED_INT, lineAt.data(), GLsizei(lineCount.size()));
    }
    gl->glDisable(GL_PRIMITIVE_RESTART);
    std::erase_if(d.polygons, [&](auto& e) {
        if (e.second.used) return false;
        d.release(e.second);
        return true;
    });

    d.markPixels.assign(size_t(view.width) * view.height, 0);
    const long marks = drawMarks(scene, view, d.markPixels.data());
    if (marks > 0) {
        if (d.marksWidth != view.width || d.marksHeight != view.height) {
            gl->glDeleteTextures(1, &d.marks);
            d.marks = d.makeTexture(view.width, view.height, d.markPixels.data(), GL_NEAREST);
            d.marksWidth = view.width, d.marksHeight = view.height;
        } else {
            gl->glBindTexture(GL_TEXTURE_2D, d.marks);
            gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, view.width, view.height, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, d.markPixels.data());
        }
        gl->glBindVertexArray(d.empty);
        d.overlay->bind();
        d.overlay->setUniformValue("size", float(view.width), float(view.height));
        d.overlay->setUniformValue("rect", 0.f, 0.f, float(view.width), float(view.height));
        d.overlay->setUniformValue("opacity", scene.style.annotationOpacity);
        d.overlay->setUniformValue("part", 0.f, 0.f, 1.f, 1.f);
        gl->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    gl->glBindVertexArray(0);
    if (stats) stats->annotationMs = msSince(start), stats->shapes = shapes, stats->marks = marks;
    return more;
}

}  // namespace cs
