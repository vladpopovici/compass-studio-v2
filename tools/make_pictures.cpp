// Makes the pictures of the guides again: a computer-generated slide with invented
// annotations, and the real window showing it. No picture can show patient data this way.
//   make_pictures DOCS_FOLDER        (or: cmake --build build --target pictures)
#include <blosc.h>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <random>

#include "annot/sidecar.h"
#include "convert/layer_to_mask.h"
#include "ui/main_window.h"
#include "ui/theme.h"

namespace {

using namespace cs;
constexpr int kWidth = 8192, kHeight = 6144, kTile = 512;
constexpr double kMpp = 0.25, kTurn = 2 * std::numbers::pi;

/// The same numbers on every machine; the distributions of the standard library are not.
class Random {
public:
    double in(double a, double b) { return a + (b - a) * double(engine_()) / double(std::mt19937::max()); }
    double around(double spread) { return spread * (in(-1, 1) + in(-1, 1) + in(-1, 1)) / 1.7; }

private:
    std::mt19937 engine_{7};
};

struct Shape {
    std::vector<Point> outline;  // closed
    size_t group;
    double longer, shorter;  // half axes
};

struct Slide {
    QImage picture{kWidth, kHeight, QImage::Format_RGB32};
    std::vector<Shape> nuclei, regions;
};

const std::vector<std::string> kNuclei{"epithelial", "lymphocyte", "fibroblast"}, kRegions{"gland", "immune infiltrate"};

/// Direction of the fibres.
double flow(double x, double y) { return 1.3 * std::sin(x / 900 + .6 * std::sin(y / 700)) + 1.1 * std::cos(y / 800 + x / 2300); }

std::vector<Point> blob(Random& r, double x, double y, double a, double b, double turn, double rough, int n) {
    double size[4], phase[4];
    for (int k = 0; k < 4; ++k) size[k] = r.around(rough / (k + 1)), phase[k] = r.in(0, kTurn);
    std::vector<Point> out;
    for (int i = 0; i < n; ++i) {
        const double t = kTurn * i / n;
        double f = 1;
        for (int k = 0; k < 4; ++k) f += size[k] * std::cos((k + 2) * t + phase[k]);
        const double p = a * f * std::cos(t), q = b * f * std::sin(t);
        out.push_back({x + p * std::cos(turn) - q * std::sin(turn), y + p * std::sin(turn) + q * std::cos(turn)});
    }
    out.push_back(out[0]);
    return out;
}

QPainterPath pathOf(const std::vector<Point>& outline) {
    QPainterPath p({outline[0].x, outline[0].y});
    for (size_t i = 1; i < outline.size(); ++i) p.lineTo(outline[i].x, outline[i].y);
    return p;
}

Slide drawSlide() {
    Slide s;
    Random r;
    const auto tissue = pathOf(blob(r, kWidth * .5, kHeight * .52, kWidth * .47, kHeight * .46, 0, .06, 200));
    const Point infiltrate{kWidth * .70, kHeight * .32};
    const auto infiltrateOutline = blob(r, infiltrate.x, infiltrate.y, 1080, 800, .2, .08, 60);
    const auto infiltratePath = pathOf(infiltrateOutline);

    s.picture.fill(QColor(246, 243, 246));
    QPainter p(&s.picture);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.fillPath(tissue, QColor(232, 176, 212));
    p.setClipPath(tissue);
    p.setBrush(Qt::NoBrush);
    for (int i = 0; i < 26000; ++i) {
        double x = r.in(0, kWidth), y = r.in(0, kHeight);
        QPainterPath fibre({x, y});
        for (int k = 0, n = int(r.in(4, 12)); k < n; ++k) {
            const double a = flow(x, y);
            x += 28 * std::cos(a), y += 28 * std::sin(a);
            fibre.lineTo(x, y);
        }
        const double light = r.in(0, 1);
        const QColor c = light > .82 ? QColor(248, 226, 241, 170) : QColor(int(205 + 25 * light), int(95 + 80 * light), int(165 + 40 * light), 90);
        p.setPen(QPen(c, r.in(3, 13), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(fibre);
    }
    p.setPen(Qt::NoPen);
    p.fillPath(infiltratePath, QColor(150, 110, 190, 45));

    struct Gland {
        Point at;
        double radius, shorter;
        std::vector<Point> outline;
    };
    std::vector<Gland> glands;
    for (int tries = 0; tries < 20000 && glands.size() < 70; ++tries) {
        const Point at{r.in(300, kWidth - 300), r.in(300, kHeight - 300)};
        const double radius = r.in(190, 380);
        if (std::hypot((at.x - kWidth * .5) / (kWidth * .47), (at.y - kHeight * .52) / (kHeight * .46)) > .82) continue;
        if (std::hypot((at.x - infiltrate.x) / 1200, (at.y - infiltrate.y) / 950) < 1) continue;
        if (std::any_of(glands.begin(), glands.end(), [&](const Gland& g) { return std::hypot(at.x - g.at.x, at.y - g.at.y) < (radius + g.radius) * 1.12 + 40; })) continue;
        const double shorter = radius * r.in(.75, 1);
        glands.push_back({at, radius, shorter, blob(r, at.x, at.y, radius, shorter, r.in(0, kTurn), .05, 96)});
    }
    QPainterPath inGlands;
    for (const auto& g : glands) {
        const auto outline = pathOf(g.outline);
        inGlands.addPath(outline);
        p.fillPath(outline, QColor(196, 128, 186));
        // the lumen, inside two rows of nuclei
        auto lumen = g.outline;
        const double left = 1 - std::min(130., g.radius * .55) / g.radius;
        for (auto& v : lumen) v = {g.at.x + (v.x - g.at.x) * left, g.at.y + (v.y - g.at.y) * left};
        p.fillPath(pathOf(lumen), QColor(247, 240, 246));
        s.regions.push_back({g.outline, 0, g.radius, g.shorter});
    }
    s.regions.push_back({infiltrateOutline, 1, 1080, 800});

    std::map<std::pair<int, int>, std::vector<std::array<double, 3>>> taken;  // by cells of 60 px
    const auto nucleus = [&](double x, double y, double a, double b, double turn, size_t group, QColor colour) {
        const double size = (a + b) / 2;
        const int col = int(x / 60), row = int(y / 60);
        if (x < 40 || y < 40 || x > kWidth - 40 || y > kHeight - 40) return;
        for (int i = col - 1; i <= col + 1; ++i)
            for (int j = row - 1; j <= row + 1; ++j)
                for (const auto& [u, v, w] : taken[{i, j}])
                    if (std::hypot(x - u, y - v) < size + w) return;
        taken[{col, row}].push_back({x, y, size});
        s.nuclei.push_back({blob(r, x, y, a, b, turn, .05, 20), group, a, b});
        const auto path = pathOf(s.nuclei.back().outline);
        p.fillPath(path, colour);
        p.strokePath(path, QPen(colour.darker(125), 2));
        for (int k = 0; k < 4; ++k) {  // chromatin
            const double d = b * .3;
            p.setBrush(colour.darker(150)), p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(x + r.around(b * .5), y + r.around(b * .5)), d * r.in(.4, .9), d * r.in(.4, .9));
        }
    };
    for (const auto& g : glands)
        for (const auto& [depth, step] : {std::pair{32., 27.}, {68., 35.}}) {
            const int n = int(kTurn * g.radius / step);
            for (int i = 0; i < n; ++i) {
                const auto& v = g.outline[size_t(i) * (g.outline.size() - 1) / size_t(n)];
                const double dx = g.at.x - v.x, dy = g.at.y - v.y, d = std::hypot(dx, dy), in = depth + r.around(7);
                if (depth > 50 && r.in(0, 1) < .35) continue;
                nucleus(v.x + dx / d * in, v.y + dy / d * in, r.in(16, 21), r.in(9.5, 12.5), std::atan2(dy, dx) + r.around(.2), 0, QColor(104, 72, 148));
            }
        }
    for (int i = 0; i < 26000; ++i) {
        const double x = r.in(0, kWidth), y = r.in(0, kHeight);
        const QPointF at(x, y);
        if (!tissue.contains(at) || inGlands.contains(at)) continue;
        const bool dense = infiltratePath.contains(at);
        if (r.in(0, 1) < (dense ? .5 : .015)) nucleus(x, y, r.in(10.5, 13), r.in(9.5, 12), 0, 1, QColor(74, 52, 128));
        else if (r.in(0, 1) < .11) nucleus(x, y, r.in(19, 29), r.in(5.5, 7.5), flow(x, y) + r.around(.2), 2, QColor(112, 76, 146));
    }
    // by group, as COMPASS writes them
    std::stable_sort(s.nuclei.begin(), s.nuclei.end(), [](const Shape& a, const Shape& b) { return a.group < b.group; });
    return s;
}

// -- files

void write(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) qFatal("cannot write %s", qPrintable(path));
}

uint32_t crc32c(const QByteArray& bytes) {
    uint32_t c = ~0u;
    for (const char b : bytes) {
        c ^= uint8_t(b);
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0x82f63b78u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

/// One shard per level: tiles compressed with Blosc, then the index and its checksum.
void writeImage(const QString& folder, QImage level) {
    constexpr int kLevels = 5;
    const auto json = [](const QJsonObject& o) { return QJsonDocument(o).toJson(); };
    QDir().mkpath(folder);
    write(folder + "/zarr.json", json({{"zarr_format", 3}, {"node_type", "group"}, {"attributes", QJsonObject{{"level_count", kLevels}, {"base_mpp", kMpp}}}}));
    for (int l = 0; l < kLevels; ++l) {
        if (l) level = level.scaled(level.width() / 2, level.height() / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        const int cols = (level.width() + kTile - 1) / kTile, rows = (level.height() + kTile - 1) / kTile;
        const QString at = folder + "/" + QString::number(l);
        QDir().mkpath(at + "/c/0/0");
        const auto named = [](const char* name, const QJsonObject& configuration = {}) { return QJsonObject{{"name", name}, {"configuration", configuration}}; };
        write(at + "/zarr.json", json({{"zarr_format", 3}, {"node_type", "array"}, {"shape", QJsonArray{level.height(), level.width(), 3}}, {"data_type", "uint8"}, {"fill_value", 255},
            {"chunk_grid", named("regular", {{"chunk_shape", QJsonArray{rows * kTile, cols * kTile, 3}}})},
            {"chunk_key_encoding", named("default", {{"separator", "/"}})},
            {"codecs", QJsonArray{named("sharding_indexed", {{"chunk_shape", QJsonArray{kTile, kTile, 3}}, {"codecs", QJsonArray{named("bytes"), named("blosc")}},
                {"index_codecs", QJsonArray{named("bytes"), named("crc32c")}}, {"index_location", "end"}})}}}));
        QByteArray shard, index;
        QByteArray tile(kTile * kTile * 3, 0), packed(tile.size() + BLOSC_MAX_OVERHEAD, 0);
        for (int row = 0; row < rows; ++row)
            for (int col = 0; col < cols; ++col) {
                tile.fill(char(255));
                for (int y = 0; y < std::min(kTile, level.height() - row * kTile); ++y) {
                    const auto* from = reinterpret_cast<const QRgb*>(level.constScanLine(row * kTile + y)) + col * kTile;
                    char* to = tile.data() + size_t(y) * kTile * 3;
                    for (int x = 0; x < std::min(kTile, level.width() - col * kTile); ++x, to += 3) to[0] = char(qRed(from[x])), to[1] = char(qGreen(from[x])), to[2] = char(qBlue(from[x]));
                }
                const int n = blosc_compress_ctx(5, BLOSC_SHUFFLE, 1, size_t(tile.size()), tile.constData(), packed.data(), size_t(packed.size()), "lz4", 0, 1);
                if (n <= 0) qFatal("a tile was not compressed");
                const uint64_t entry[2] = {uint64_t(shard.size()), uint64_t(n)};
                index.append(reinterpret_cast<const char*>(entry), sizeof entry);
                shard.append(packed.constData(), n);
            }
        const uint32_t check = crc32c(index);
        write(at + "/c/0/0/0", shard + index + QByteArray(reinterpret_cast<const char*>(&check), 4));
    }
}

void writeAnnotations(const Slide& s, const std::filesystem::path& path) {
    Sidecar::create(path, "cells", {kWidth, kHeight, kMpp});
    Sidecar store(path);
    const auto add = [&](const char* layer, const std::vector<std::string>& groups, const std::vector<Shape>& shapes) {
        std::vector<Sidecar::NewObject> objects;
        for (const auto& shape : shapes) {
            Geometry g{Geometry::Type::Polygon, {shape.outline}};
            if (!problem(g).empty()) continue;
            const double area = g.area() * kMpp * kMpp, ratio = shape.shorter / shape.longer;
            objects.push_back({shape.group, std::move(g), std::nullopt, {{"area", std::round(area * 10) / 10}, {"eccentricity", std::round(std::sqrt(1 - ratio * ratio) * 1000) / 1000}}});
        }
        store.createLayer(layer, groups, objects);
    };
    add("nuclei", kNuclei, s.nuclei);
    add("regions", kRegions, s.regions);
}

// -- pictures

class Studio {
public:
    Studio(const QString& folder, const QString& docs) : docs_(docs), window_({Settings::Drawing::Cpu}, "") {
        window_.resize(1200, 750);
        window_.show();
        if (!window_.openImage((folder + "/slides/demo.zarr").toStdString()) || !window_.openAnnotation((folder + "/annot/demo.cells.ann.sqlite").toStdString())) qFatal("no slide");
        panel_ = window_.panel();
        panel_->showAll(true);
        action("Objects list")->trigger();
        window_.resizeDocks({dock("properties"), dock("objectList")}, {330, 330}, Qt::Vertical);
        wait();
    }

    void wait() {
        QElapsedTimer t;
        t.start();
        do QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        while ((window_.busy() || t.elapsed() < 500) && t.elapsed() < 20000);
    }
    QAction* action(const QString& text) {
        for (auto* a : window_.findChildren<QAction*>())
            if (a->text().remove('&') == text) return a;
        qFatal("no command %s", qPrintable(text));
    }
    QDockWidget* dock(const char* name) { return window_.findChild<QDockWidget*>(name); }
    void choose(const char* box, const QString& text) {
        auto* b = window_.list()->findChild<QComboBox*>(box);
        b->setCurrentIndex(b->findText(text));
        emit b->activated(b->currentIndex());
        wait();
    }
    /// Selects the first object of a group, at a place on the slide to look at.
    void lookAt(Point near, double zoom, bool select = true) {
        window_.canvas()->setView(near.x, near.y, zoom);
        wait();
        if (select) window_.editor()->select(panel_->pick(near, 60, true));
        wait();
    }
    void save(QWidget* what, const QString& name, double ratio = 1) {
        QPixmap picture(what->size() * ratio);
        picture.setDevicePixelRatio(ratio);
        what->render(&picture);
        picture.setDevicePixelRatio(1);
        const QString path = docs_ + "/" + name;
        if (!picture.save(path)) qFatal("cannot write %s", qPrintable(path));
        std::printf("%s  %d x %d, %lld kB\n", qPrintable(name), picture.width(), picture.height(), (long long)(QFileInfo(path).size() / 1024));
    }
    MainWindow& window() { return window_; }
    QPoint at(Point p) {
        const auto v = window_.canvas()->view();
        return QPoint(int((p.x - v.x) * v.scale), int((p.y - v.y) * v.scale));
    }

private:
    QString docs_;
    MainWindow window_;
    AnnotationPanel* panel_;
};

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (argc != 2) return std::fprintf(stderr, "make_pictures DOCS_FOLDER\n"), 1;
    const QString docs = argv[1];
    QTemporaryDir made;
    QSettings::setDefaultFormat(QSettings::IniFormat);  // not the settings of the user
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, made.path());
    QApplication::setOrganizationName("pictures"), QApplication::setApplicationName("pictures");
    applyTheme(app);
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));

    const Slide slide = drawSlide();
    for (const char* f : {"/slides", "/annot"}) QDir().mkpath(made.path() + f);
    QDir().mkpath(docs + "/user/images");
    writeImage(made.filePath("slides/demo.zarr"), slide.picture);
    const std::string store = made.filePath("annot/demo.cells.ann.sqlite").toStdString();
    writeAnnotations(slide, store);
    // a gland beside the infiltrate, with one of its nuclei
    const Point edge{kWidth * .70 - 900, kHeight * .32 + 700};
    const auto nearest = [&](const std::vector<Shape>& shapes, size_t group, Point to) {
        const Shape* best = nullptr;
        double least = HUGE_VAL;
        for (const auto& s : shapes) {
            const Point c = Geometry{Geometry::Type::Polygon, {s.outline}}.bounds().centre();
            if (const double d = std::hypot(c.x - to.x, c.y - to.y); s.group == group && d < least) least = d, best = &s;
        }
        return best;
    };
    const auto centre = [](const Shape* s) { return Geometry{Geometry::Type::Polygon, {s->outline}}.bounds().centre(); };
    const Point gland = centre(nearest(slide.regions, 0, edge)), fibroblast = centre(nearest(slide.nuclei, 2, edge));

    Studio studio(made.path(), docs);
    auto& w = studio.window();
    studio.choose("listAttribute", "area");
    studio.choose("listGroup", "epithelial");
    w.list()->findChild<QTableView*>("objects")->sortByColumn(2, Qt::DescendingOrder);
    studio.lookAt(fibroblast, -1);
    studio.save(&w, "user/images/window.png");

    // the objects list
    w.list()->step(1), studio.wait();
    studio.save(studio.dock("objectList"), "user/images/objects.png");

    // the outline of a gland being changed, with the tools
    studio.action("Objects list")->trigger();
    w.panel()->showAll(false);
    for (const auto& l : w.panel()->layers())
        if (l.name == "regions") w.panel()->show(l.groups[0].key);
    studio.wait();
    studio.lookAt(gland, 0);
    w.tools()->setTool(Tools::Tool::Shape);
    studio.wait();
    studio.save(&w, "user/images/editing.png");

    // a distance
    w.editor()->select({});
    w.tools()->setTool(Tools::Tool::Measure);
    auto* measured = nearest(slide.regions, 0, edge);
    const QPoint from = studio.at(measured->outline[0]), to = studio.at(measured->outline[measured->outline.size() / 2]);
    QTest::mousePress(w.canvas(), Qt::LeftButton, {}, from);
    for (const double t : {.3, .7, 1.}) {
        const QPoint p = from + t * (to - from);
        QMouseEvent move(QEvent::MouseMove, p, w.canvas()->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, {});
        QApplication::sendEvent(w.canvas(), &move);
    }
    QTest::mouseRelease(w.canvas(), Qt::LeftButton, {}, to);
    studio.wait();
    studio.save(w.canvas(), "user/images/measuring.png");

    // one database of COMPASS and one made here
    w.tools()->setTool(Tools::Tool::Select);
    const auto compass = made.filePath("annot/demo.compass.ann.sqlite").toStdString();
    {
        Sidecar::saveAs(compass, "compass", store, std::nullopt);
        const Database db(compass, Database::Mode::ReadWrite);
        db.run("DELETE FROM meta WHERE key LIKE 'cs%'");
    }
    const std::string own = made.filePath("annot/demo.review.ann.sqlite").toStdString();
    Sidecar::create(own, "review", {kWidth, kHeight, kMpp});
    Sidecar(std::filesystem::path(own)).createLayer("tumour", {"invasive", "in situ", "unsure"});
    w.editor()->close(w.panel()->stores()[0].source);
    w.openAnnotation(compass), w.openAnnotation(own);
    w.panel()->showAll(true);
    studio.wait();
    studio.window().resize(1200, 440), studio.wait();
    studio.save(studio.dock("annotations"), "user/images/annotations.png", 1.4);

    // the regions as a mask
    LayerToMask mask;
    mask.store = store, mask.slide = made.filePath("slides/demo.zarr").toStdString();
    for (const auto& l : AnnotationStore(mask.store).layers())
        if (l.name == "regions") {
            mask.layer = l.id;
            for (const auto& g : l.groups) mask.groups.push_back({g.id, g.name, mask.groups.empty() ? 0xff1f77b4 : 0xffff7f0e});
        }
    const auto regions = made.filePath("slides/demo.regions.map.zarr").toStdString();
    mask.write(regions);
    w.panel()->showAll(false);
    if (!w.openMask(regions)) qFatal("no mask");
    w.masks()->showAll(true);
    studio.window().resize(1200, 750), studio.wait();
    studio.lookAt(edge, -2, false);
    studio.save(&w, "user/images/masks.png");
    return 0;
}
