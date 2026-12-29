// Tests of the parts without a window, on small stores made here.
#include <sqlite3.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <fstream>
#include <functional>

#include <QJsonDocument>

#include "annot/annotation_store.h"
#include "annot/geojson.h"
#include "annot/object_scan.h"
#include "annot/sidecar.h"
#include "convert/layer_to_mask.h"
#include "convert/mask_tracer.h"
#include "core/parallel.h"
#include "image/label_map.h"
#include "render/cpu_renderer.h"

namespace {

int failures = 0;
#define CHECK(x) ((x) ? void() : (void(++failures), void(std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

/// Adds a polygon given as closed rings.
void add(cs::PolygonBatch& b, int64_t id, const std::vector<std::vector<float>>& rings) {
    cs::Box box{1e9f, 1e9f, -1e9f, -1e9f};
    for (const auto& r : rings) {
        for (size_t k = 0; k < r.size(); k += 2) {
            box = {std::min(box.x0, r[k]), std::min(box.y0, r[k + 1]), std::max(box.x1, r[k]), std::max(box.y1, r[k + 1])};
            b.rings.xy.insert(b.rings.xy.end(), {r[k], r[k + 1]});
        }
        b.rings.ringStart.push_back(b.rings.vertices());
    }
    b.ids.push_back(id), b.boxes.push_back(box), b.firstRing.push_back(b.rings.rings());
}

std::vector<float> square(float x, float y, float size) { return {x, y, x + size, y, x + size, y + size, x, y + size, x, y}; }

cs::PolygonSetPtr make(cs::PolygonBatch b) {
    std::vector<cs::PolygonBatch> all;
    all.push_back(std::move(b));
    return std::make_shared<const cs::PolygonSet>(std::move(all));
}

std::vector<uint32_t> render(const cs::Scene& scene, const cs::View& view) {
    std::vector<uint32_t> px(size_t(view.width) * view.height);
    cs::drawOnCpu({}, scene, view, px.data());
    return px;
}

void polygonsAreSortedIntoChunks() {
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> at(0, 20000), size(1, 60);
    cs::PolygonBatch b;
    for (int i = 0; i < 5000; ++i) add(b, i, {square(at(rng), at(rng), size(rng))});
    add(b, 5000, {square(100, 100, 9000), square(200, 200, 50)});
    const auto set = make(b);
    CHECK(set->size() == 5001);
    uint32_t seen = 0;
    for (const auto& c : set->chunks) {
        CHECK(c.first == seen);
        seen += c.count;
        for (uint32_t i = c.first; i < c.first + c.count; ++i) {
            CHECK(i == c.first || set->areas[i] <= set->areas[i - 1]);
            const auto& box = set->boxes[i];
            CHECK(box.x0 >= c.box.x0 && box.y0 >= c.box.y0 && box.x1 <= c.box.x1 && box.y1 <= c.box.y1);
            CHECK(int((box.x0 + box.x1) / 2 / cs::PolygonSet::kCell) == c.col);
            // geometry followed its polygon
            const uint32_t v = set->rings.ringStart[set->firstRing[i]];
            CHECK(set->rings.xy[2 * v] == box.x0 && set->rings.xy[2 * v + 1] == box.y0);
        }
        const uint32_t n = set->countAtLeast(c, 100);
        for (uint32_t i = 0; i < c.count; ++i) CHECK((set->areas[c.first + i] >= 100) == (i < n));
    }
    CHECK(seen == 5001);
    // two triangles per square, and a square with a square hole needs eight
    CHECK(set->triangles().indices.size() == 5000 * 6 + 8 * 3);
}

void fillsHolesAndEdges() {
    cs::PolygonBatch b;
    add(b, 1, {square(10, 10, 40), square(20, 20, 10)});
    cs::Scene scene;
    scene.style.background = 0xff000000;
    scene.groups = {{make(b), 0xffff0000, 1.f}};
    const cs::View view{0, 0, 1, 64, 64};
    const auto px = render(scene, view);
    const auto at = [&](int x, int y) { return px[size_t(y) * 64 + x]; };
    CHECK(at(15, 15) != 0xff000000);  // inside
    CHECK(at(25, 25) == 0xff000000);  // hole
    CHECK(at(5, 5) == 0xff000000 && at(55, 30) == 0xff000000);
    CHECK(at(10, 30) == 0xffff0000 && at(50, 30) == 0xffff0000);  // outline
    // the closing edge of a fill can lie outside the view, on any side
    for (const auto& [x, y] : {std::pair{12., 0.}, {-40., 0.}, {0., 12.}, {0., -40.}}) {
        const auto part = render(scene, {x, y, 1, 64, 64});
        for (int j = 0; j < 64; ++j)
            for (int i = 0; i < 64; ++i) {
                const int fx = i + int(x), fy = j + int(y);
                if (fx >= 0 && fy >= 0 && fx < 64 && fy < 64) CHECK(part[size_t(j) * 64 + i] == at(fx, fy));
            }
    }
}

void opacityFadesImageAndAnnotations() {
    cs::PolygonBatch b;
    add(b, 1, {square(10, 10, 40)});
    // a circle whose edges are shorter than a pixel, so that many end in the same one
    std::vector<float> ring;
    for (int i = 0; i <= 200; ++i)
        ring.insert(ring.end(), {float(100 + 20 * std::cos(i % 200 * M_PI / 100)), float(30 + 20 * std::sin(i % 200 * M_PI / 100))});
    add(b, 2, {ring});
    for (int i = 0; i < 3; ++i) add(b, 3 + i, {square(140, 30, 2)});  // a mark
    cs::Tile tile;
    tile.width = tile.height = 1, tile.pixels = {0xff204060};
    cs::TilePlan plan;
    plan.tileSize = 512;
    cs::TileQuad quad{};
    quad.x1 = 160, quad.y1 = 64, quad.tile = std::make_shared<const cs::Tile>(tile);
    plan.quads.push_back(quad);
    cs::Scene scene;
    scene.style.annotationOpacity = 0.5f, scene.style.fill = false;
    scene.groups = {{make(b), 0xffff0000}};
    const cs::View view{0, 0, 1, 160, 64};
    std::vector<uint32_t> px(160 * 64);
    const auto count = [&](uint32_t c) { return std::count(px.begin(), px.end(), c); };
    cs::drawOnCpu(plan, scene, view, px.data());
    // outlines and the mark have one colour, half way; nothing is filled
    CHECK(px[30 * 160 + 10] == 0xff8f2030 && px[31 * 160 + 141] == 0xff8f2030);
    CHECK(px[30 * 160 + 30] == 0xff204060);
    CHECK(count(0xff8f2030) + count(0xff204060) == 160 * 64);
    scene.style.fill = true;
    cs::drawOnCpu(plan, scene, view, px.data());
    CHECK(px[30 * 160 + 30] != 0xff204060);
    scene.style.annotationOpacity = 0, scene.style.imageOpacity = 0;
    cs::drawOnCpu(plan, scene, view, px.data());
    CHECK(count(0xffffffff) == 160 * 64);
    scene.style.imageOpacity = 0.5f;
    cs::drawOnCpu(plan, scene, view, px.data());
    CHECK(count(0xff8f9faf) == 160 * 64);
}

void mostFrequentGroupWins() {
    // at 1/64 all of these fall into one pixel
    cs::PolygonBatch one, two, three;
    for (int i = 0; i < 2; ++i) add(one, i, {square(130.f + float(i), 130, 4)});
    for (int i = 0; i < 5; ++i) add(two, i, {square(140.f + float(i), 140, 4)});
    for (int i = 0; i < 5; ++i) add(three, i, {square(150.f + float(i), 150, 4)});
    cs::Scene scene;
    scene.groups = {{make(one), 0xff000001}, {make(two), 0xff000002}, {make(three), 0xff000003}};
    const cs::View view{0, 0, 1. / 64, 8, 8};
    CHECK(render(scene, view)[2 * 8 + 2] == 0xff000002);  // most, and the first of two equal ones
    scene.groups.erase(scene.groups.begin() + 1);
    CHECK(render(scene, view)[2 * 8 + 2] == 0xff000003);
    CHECK(render(scene, view)[3 * 8 + 3] == scene.style.background);
}

void simplifiedOutlinesStayClose() {
    cs::PolygonBatch b;
    std::vector<float> ring;
    for (int i = 0; i <= 20000; ++i) {
        const double a = i % 20000 * 2 * M_PI / 20000;
        ring.insert(ring.end(), {float(5000 + 4000 * std::cos(a)), float(5000 + 4000 * std::sin(a))});
    }
    add(b, 1, {ring});
    const auto set = make(b);
    const auto* half = set->simplified(0, 1 / 32.);
    CHECK(half && half->rings.vertices() < 2000 && half->rings.vertices() > 500);
    const auto& xy = half->rings.xy;
    CHECK(xy[0] == xy[xy.size() - 2] && xy[1] == xy[xy.size() - 1]);  // still closed
    for (size_t k = 0; k < xy.size(); k += 2) CHECK(std::fabs(std::hypot(xy[k] - 5000, xy[k + 1] - 5000) - 4000) < 1);
}

void storeIsReadWithoutChangingIt() {
    const auto folder = std::filesystem::temp_directory_path() / ("cs-test-" + std::to_string(::getpid()));
    std::filesystem::create_directories(folder);
    const auto path = folder / "slide #1.cells.ann.sqlite";
    sqlite3* db = nullptr;
    sqlite3_open(path.c_str(), &db);
    const char* ddl =
        "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "CREATE TABLE layers(layer_id INTEGER PRIMARY KEY, name TEXT);"
        "CREATE TABLE groups(group_id INTEGER PRIMARY KEY, layer_id INTEGER, name TEXT);"
        "CREATE TABLE objects(object_id INTEGER PRIMARY KEY, type_code INTEGER, name TEXT, wkb BLOB, circle_r REAL,"
        " min_x REAL, min_y REAL, max_x REAL, max_y REAL);"
        "CREATE TABLE object_groups(object_id INTEGER, group_id INTEGER, PRIMARY KEY(object_id, group_id)) WITHOUT ROWID;"
        "CREATE INDEX idx_object_groups_group ON object_groups(group_id);"
        "INSERT INTO meta VALUES('schema_version','1'),('image_width','1000'),('image_height','500');"
        "INSERT INTO layers VALUES(1,'cells'),(2,'empty');"
        "INSERT INTO groups VALUES(1,1,'a'),(2,1,'b'); BEGIN;";
    CHECK(sqlite3_exec(db, ddl, nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_stmt* put = nullptr;
    sqlite3_prepare_v2(db, "INSERT INTO objects VALUES(?1,4,NULL,?2,NULL,?3,0,?3+1,1)", -1, &put, nullptr);
    constexpr int n = 70000;  // enough for several reading threads
    for (int i = 0; i < n; ++i) {
        std::vector<uint8_t> wkb = {1, 3, 0, 0, 0, 1, 0, 0, 0, 4, 0, 0, 0};
        for (const double v : {double(i), 0., i + 1., 0., i + 1., 1., double(i), 0.}) {
            uint8_t raw[8];
            std::memcpy(raw, &v, 8);
            wkb.insert(wkb.end(), raw, raw + 8);
        }
        sqlite3_bind_int(put, 1, i + 1);
        sqlite3_bind_blob(put, 2, wkb.data(), int(wkb.size()), SQLITE_TRANSIENT);
        sqlite3_bind_double(put, 3, i);
        sqlite3_step(put);
        sqlite3_reset(put);
    }
    sqlite3_finalize(put);
    sqlite3_exec(db, "INSERT INTO object_groups SELECT object_id, 1 + (object_id % 10 = 0) FROM objects; COMMIT;", nullptr, nullptr, nullptr);
    sqlite3_close(db);
    const auto before = std::filesystem::last_write_time(path);

    const cs::AnnotationStore store(path);
    CHECK(store.layers().size() == 2 && store.layers()[0].groups.size() == 2 && store.layers()[1].groups.empty());
    CHECK(store.imageWidth() == 1000 && store.imageHeight() == 500);
    const auto counts = store.countObjects();
    CHECK(counts.size() == 2 && counts[0].second == n * 9 / 10 && counts[1].second == n / 10);
    const auto a = store.load(1).polygons, b = store.load(2).polygons;
    CHECK(a->size() == n * 9 / 10 && b->size() == n / 10);
    CHECK(store.load(99).polygons->size() == 0);
    int64_t sum = 0;
    for (const auto* s : {a.get(), b.get()})
        for (uint32_t i = 0; i < s->size(); ++i) sum += s->ids[i], CHECK(s->boxes[i].x0 == float(s->ids[i] - 1));
    CHECK(sum == int64_t(n) * (n + 1) / 2);
    CHECK(std::filesystem::last_write_time(path) == before);

    for (const char* name : {"slide #1.ann.sqlite", "slide #10.ann.sqlite", "slide #1.x.sqlite"}) std::fclose(std::fopen((folder / name).c_str(), "w"));
    CHECK(cs::storesOf(folder / "slide #1.zarr", {folder}).size() == 2);
    try {
        cs::AnnotationStore bad(folder / "slide #1.ann.sqlite");
        CHECK(!"an empty file was accepted");
    } catch (const std::runtime_error&) {
    }
    std::filesystem::remove_all(folder);
}

cs::Geometry polygon(std::vector<std::vector<cs::Point>> rings) { return {cs::Geometry::Type::Polygon, std::move(rings)}; }
std::vector<cs::Point> box(double x0, double y0, double x1, double y1) { return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}, {x0, y0}}; }

void geometriesAreChecked() {
    using cs::problem;
    const auto shell = box(0, 0, 100, 100);
    CHECK(problem(polygon({shell})).empty());
    CHECK(problem(polygon({shell, box(10, 10, 20, 20), box(30, 10, 40, 20)})).empty());
    CHECK(!problem(polygon({{{0, 0}, {10, 10}, {10, 0}, {0, 10}, {0, 0}}})).empty());           // bow tie
    CHECK(!problem(polygon({{{0, 0}, {10, 0}, {0, 0}}})).empty());                              // two points
    CHECK(!problem(polygon({{{0, 0}, {5, 0}, {10, 0}, {0, 0}}})).empty());                      // no area
    CHECK(!problem(polygon({{{0, 0}, {10, 0}, {10, 10}, {10, 5}, {0, 10}, {0, 0}}})).empty());  // runs back over itself
    CHECK(!problem(polygon({shell, box(90, 10, 110, 20)})).empty());                            // hole over the edge
    CHECK(!problem(polygon({shell, box(200, 10, 210, 20)})).empty());                           // hole outside
    CHECK(!problem(polygon({shell, box(10, 10, 50, 50), box(20, 20, 30, 30)})).empty());        // hole in a hole
    CHECK(!problem(polygon({shell, box(0, 10, 10, 20)})).empty());                              // shares a side
    CHECK(problem(polygon({shell, {{0, 50}, {10, 40}, {10, 60}, {0, 50}}})).empty());           // touches in one point
    CHECK(!problem(polygon({shell, {{0, 50}, {50, 0}, {60, 60}, {0, 50}}})).empty());           // in two: cuts off a corner

    const auto g = polygon({shell, box(10, 10, 20, 20)});
    CHECK(g.area() == 9900 && g.length() == 440 && g.bounds().centre() == (cs::Point{50, 50}));
    CHECK(cs::inside(g, {5, 5}) && !cs::inside(g, {15, 15}) && !cs::inside(g, {-1, 5}));
    CHECK(cs::fromWkb(cs::toWkb(g)) == g && cs::fromJson(cs::toJson(g)) == g);
    CHECK(cs::clean(polygon({{{0, 0}, {0, 0}, {9, 0}, {9, 9}, {9, 9}}})) == polygon({{{0, 0}, {9, 0}, {9, 9}, {0, 0}}}));
    std::vector<cs::Point> dense;
    for (int i = 0; i <= 400; ++i) dense.push_back(i < 100 ? cs::Point{double(i), 0} : i < 200 ? cs::Point{100, i - 100.} : i < 300 ? cs::Point{300. - i, 100} : cs::Point{0, 400. - i});
    CHECK(cs::simplifyRing(dense, 0.5).size() == 5);
}

void editsGoToTheSidecar() {
    const auto folder = std::filesystem::temp_directory_path() / ("compass-studio-edit-" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    const auto path = folder / "s.ann.sqlite";
    {
        { cs::Sidecar made(folder / "made.curation.sqlite", folder / "none"); }  // has the schema of a store
        sqlite3* db = nullptr;
        sqlite3_open((folder / "made.curation.sqlite").c_str(), &db);
        const auto wkb = cs::toWkb(polygon({box(0, 0, 10, 10)}));
        std::string hex;
        for (const uint8_t b : wkb) hex += "0123456789abcdef"[b >> 4], hex += "0123456789abcdef"[b & 15];
        sqlite3_exec(db, ("PRAGMA journal_mode = DELETE;"
                          "INSERT INTO layers VALUES(1,'cells'),(2,'other'); INSERT INTO groups VALUES(1,1,'a'),(2,1,'b'),(3,2,'c');"
                          "INSERT INTO objects SELECT value, 4, NULL, x'" + hex + "', NULL, 0, 0, 10, 10 FROM json_each('[5,6,7,8]');"
                          "INSERT INTO object_groups VALUES(5,1),(6,1),(7,2),(8,3);"
                          "INSERT INTO scalar_attributes VALUES(1,'size'),(2,'odd');"
                          "INSERT INTO object_scalar_sparse VALUES(5, x'0100000002000000', x'000020400000c07f');"  // 2.5, NaN
                          "DELETE FROM meta WHERE key LIKE 'cs%'").c_str(), nullptr, nullptr, nullptr);
        sqlite3_close(db);
    }
    std::filesystem::rename(folder / "made.curation.sqlite", path);
    const auto before = std::filesystem::last_write_time(path);
    CHECK(cs::Sidecar::find(path).empty());
    CHECK(cs::Sidecar::defaultPath("/x/my slide.a.ann.sqlite") == "/x/my-slide.a.curation.sqlite");

    cs::Sidecar s(cs::Sidecar::defaultPath(path), path);
    CHECK(cs::Sidecar::find(path) == s.path() && s.revision() == 0);
    const int64_t layer = s.fork(1);
    CHECK(s.revision() == 1 && s.forks().at(1) == layer && s.unsaved(layer).empty());
    const cs::AnnotationStore view(s.path());
    CHECK(view.layers().size() == 1 && view.layers()[0].name == "cells" && view.layers()[0].groups.size() == 2);
    const int64_t a = view.layers()[0].groups[0].id, b = view.layers()[0].groups[1].id;
    CHECK(view.load(a).polygons->size() == 2 && view.load(b).polygons->size() == 1 && !s.object(8));
    CHECK(s.object(5)->values.at("size") == 2.5 && std::isnan(s.object(5)->values.at("odd")));

    const auto json = [](const char* text) { return QJsonDocument::fromJson(text).object(); };
    const QJsonObject shape = cs::toJson(polygon({box(100, 100, 120, 130)}));
    const auto done = s.apply({QJsonObject{{"op", "create"}, {"group_id", qint64(b)}, {"geometry", shape}, {"values", json(R"({"new": 1})")}},
                               QJsonObject{{"op", "update_geometry"}, {"object_id", 5}, {"geometry", shape}},
                               QJsonObject{{"op", "move"}, {"object_id", 5}, {"group_id", qint64(b)}},
                               QJsonObject{{"op", "update_attributes"}, {"object_id", 5}, {"values", json(R"({"size": null, "x": 3})")}},
                               QJsonObject{{"op", "delete"}, {"object_id", 5}}, QJsonObject{{"op", "delete"}, {"object_id", 6}}}, "me");
    CHECK(done.created == std::vector<int64_t>{cs::Sidecar::kNewIds});
    CHECK(!s.object(5) && !s.object(6) && s.object(done.created[0])->values.at("new") == 1 && s.object(done.created[0])->group == b);
    CHECK(view.load(b).polygons->size() == 2 && s.unsaved(layer) == std::set<int64_t>{2});
    // the inverse, once stored, restores everything
    s.apply(s.entry(2)->inverse, "me:undo:2");
    CHECK(!s.object(done.created[0]) && s.object(5)->group == a && s.object(5)->geometry == polygon({box(0, 0, 10, 10)}));
    CHECK(s.object(5)->values.size() == 2 && s.object(5)->values.at("size") == 2.5 && std::isnan(s.object(5)->values.at("odd")));

    // all or nothing
    try {
        s.apply({QJsonObject{{"op", "delete"}, {"object_id", 5}},
                 QJsonObject{{"op", "create"}, {"group_id", qint64(a)}, {"geometry", cs::toJson(polygon({{{0, 0}, {9, 9}, {9, 0}, {0, 9}, {0, 0}}}))}}}, "me");
        CHECK(!"a crossing outline was saved");
    } catch (const std::runtime_error&) {
    }
    CHECK(s.object(5) && s.revision() == 3);

    // changed, then deleted, then discarded: as at the save point
    s.save(layer);
    s.apply({QJsonObject{{"op", "update_geometry"}, {"object_id", 5}, {"geometry", shape}}}, "me");
    s.apply({QJsonObject{{"op", "delete"}, {"object_id", 5}}}, "me");
    CHECK(s.unsaved(layer).size() == 2);
    std::vector<int64_t> reverted;
    s.discard(layer, [](const auto&) { return QString("me"); }, &reverted);
    CHECK(reverted.size() == 2 && reverted[0] > reverted[1] && s.unsaved(layer).empty());
    CHECK(s.object(5)->geometry == polygon({box(0, 0, 10, 10)}));

    const int64_t mine = s.createLayer("mine", {"x", "y"});
    CHECK(mine > layer && s.fork(2) > mine && s.object(8));
    for (const auto& attempt : {std::function<void()>([&] { s.fork(1); }), std::function<void()>([&] { s.createLayer("mine", {"x"}); }),
                                std::function<void()>([&] { cs::Sidecar(s.path(), folder / "another.ann.sqlite"); })}) {
        try {
            attempt();
            CHECK(!"should have been refused");
        } catch (const std::runtime_error&) {
        }
    }
    // a second program changes the file
    const int64_t version = s.dataVersion();
    cs::Sidecar(s.path(), path).apply({QJsonObject{{"op", "delete"}, {"object_id", 7}}}, "other");
    CHECK(s.dataVersion() != version && !s.object(7));
    CHECK(std::filesystem::last_write_time(path) == before);
    std::filesystem::remove_all(folder);
}

void linesAndPointsAreDrawn() {
    cs::PolygonBatch lines, points;
    lines.rings.xy = {10, 10, 50, 10, 50, 40}, lines.rings.ringStart = {0, 3}, lines.firstRing = {0, 1};
    lines.ids = {1}, lines.boxes = {{10, 10, 50, 40}};
    points.add(2, 100, 30), points.add(3, 100, 30), points.add(4, 140, 30);
    const auto set = [](cs::PolygonBatch b, cs::ShapeKind kind) {
        std::vector<cs::PolygonBatch> all;
        all.push_back(std::move(b));
        return std::make_shared<const cs::PolygonSet>(std::move(all), kind);
    };
    cs::Scene scene;
    scene.style.background = 0xff000000;
    scene.groups = {{set(lines, cs::ShapeKind::Line), 0xffff0000}, {set(points, cs::ShapeKind::Point), 0xff00ff00}};
    const auto px = render(scene, {0, 0, 1, 160, 64});
    const auto at = [&](int x, int y) { return px[size_t(y) * 160 + x]; };
    CHECK(at(30, 10) == 0xffff0000 && at(30, 11) == 0xffff0000 && at(30, 12) == 0xff000000);  // two wide
    CHECK(at(30, 25) == 0xff000000 && at(35, 30) == 0xff000000);  // neither closed nor filled
    CHECK(at(100, 30) == 0xff00ff00 && at(103, 30) == 0xff00ff00 && at(106, 30) == 0xff000000 && at(140, 30) == 0xff00ff00);
    // across the bands of the renderer the same picture as shifted by any amount
    const auto moved = render(scene, {0, -5, 1, 160, 64});
    for (int y = 0; y < 59; ++y)
        for (int x = 0; x < 160; ++x) CHECK(moved[size_t(y + 5) * 160 + x] == at(x, y));
    // half transparent, each pixel is covered once
    scene.style.annotationOpacity = 0.5f;
    for (const uint32_t c : render(scene, {0, 0, 1, 90, 64})) CHECK(c == 0xff000000 || c == 0xff7f0000);
    // far out they are marks: two points in a pixel are still points
    const auto far = render(scene, {0, 0, 1. / 32, 8, 8});
    CHECK(far[0 * 8 + 3] == 0xff7f8000 || far[0 * 8 + 3] == 0xff007f00);
}

std::string refusal(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return {};
}

void databasesAreMadeAndEditedDirectly() {
    const auto folder = std::filesystem::temp_directory_path() / ("compass-studio-own-" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    const auto path = folder / "s.mine.ann.sqlite";
    cs::Sidecar::create(path, "mine", {1000, 500, 0.25});
    CHECK(cs::Sidecar::isOwn(path) && !refusal([&] { cs::Sidecar::create(path, "mine", {}); }).empty());
    cs::Sidecar s(path);
    const cs::Geometry point{cs::Geometry::Type::Point, {{{5, 6}}}}, line{cs::Geometry::Type::Line, {{{0, 0}, {10, 0}, {10, 20}}}};
    const auto square = polygon({box(0, 0, 10, 10)});
    const int64_t layer = s.createLayer("l", {"a", "b"}, {{0, point, "p", {{"size", 2}}}, {1, line, {}, {}}, {1, square, {}, {{"odd", NAN}}}});
    const cs::AnnotationStore view(path);
    CHECK(view.imageWidth() == 1000 && view.layers().size() == 1);
    const int64_t a = view.layers()[0].groups[0].id, b = view.layers()[0].groups[1].id;
    const auto inA = view.load(a), inB = view.load(b);
    CHECK(inA.points->size() == 1 && inA.polygons->size() == 0 && inB.lines->size() == 1 && inB.polygons->size() == 1 && inB.points->size() == 0);
    CHECK(inA.points->ids[0] == 0 && s.object(0)->values.at("size") == 2 && s.object(0)->name == "p");  // numbered as COMPASS does
    CHECK(s.unsaved(layer).empty());

    const int64_t c = s.createGroup(layer, "c");
    s.renameGroup(c, "d"), s.renameLayer(layer, "cells");
    CHECK(!refusal([&] { s.renameGroup(c, "a"); }).empty() && !refusal([&] { s.createGroup(layer, "a"); }).empty());
    const auto made = s.apply({QJsonObject{{"op", "create"}, {"group_id", qint64(c)}, {"geometry", cs::toJson(line)}}}, "me").created.at(0);
    CHECK(made == 3 && s.unsaved(layer).size() == 1);

    // a copy of everything; its source is not touched
    const auto copy = folder / "s.copy.ann.sqlite";
    cs::Sidecar::saveAs(copy, "copy", path, {});
    CHECK(!std::filesystem::exists(copy.string() + ".partial") && !refusal([&] { cs::Sidecar::saveAs(copy, "copy", path, {}); }).empty());
    {
        cs::Sidecar t(copy);
        const cs::AnnotationStore now(copy);
        CHECK(now.layers().size() == 1 && now.layers()[0].name == "cells" && now.layers()[0].groups.size() == 3 && now.imageHeight() == 500);
        CHECK(t.object(0)->values.at("size") == 2 && std::isnan(t.object(2)->values.at("odd")) && t.object(made)->geometry == line);
        CHECK(t.unsaved(now.layers()[0].id).empty());
        t.removeGroup(now.layers()[0].groups[1].id);
        CHECK(!t.object(1) && !t.object(2) && t.object(0) && cs::AnnotationStore(copy).layers()[0].groups.size() == 2);
        t.removeLayer(now.layers()[0].id);
        CHECK(!t.object(0) && cs::AnnotationStore(copy).layers().empty());
    }
    CHECK(s.object(1) && s.object(2));
    std::atomic<bool> cancel = true;
    CHECK(refusal([&] { cs::Sidecar::saveAs(folder / "s.no.ann.sqlite", "no", path, {}, &cancel); }) == "cancelled");
    CHECK(!std::filesystem::exists(folder / "s.no.ann.sqlite") && !std::filesystem::exists(folder / "s.no.ann.sqlite.partial"));

    // a store with a curation file: the copied layer as edited, the new layer, one number each
    const auto store = folder / "s.store.ann.sqlite";
    {
        cs::Sidecar::create(store, "store", {});
        cs::Sidecar t(store);
        t.createLayer("one", {"x"}, {{0, square, {}, {{"size", 1}}}, {0, square, {}, {}}});
        t.createLayer("two", {"y"}, {{0, point, {}, {{"size", 7}}}});
    }
    sqlite3* db = nullptr;
    sqlite3_open(store.c_str(), &db);
    sqlite3_exec(db, "DELETE FROM meta WHERE key LIKE 'cs%'; PRAGMA wal_checkpoint(TRUNCATE)", nullptr, nullptr, nullptr);
    sqlite3_close(db);
    CHECK(!cs::Sidecar::isOwn(store) && !refusal([&] { cs::Sidecar no(store); }).empty());
    {
        cs::Sidecar edits(cs::Sidecar::defaultPath(store), store);
        const int64_t own = edits.createLayer("new", {"n"}, {{0, line, {}, {{"extra", 3}}}});  // its attribute takes number 1
        const int64_t fork = edits.fork(1);
        edits.apply({QJsonObject{{"op", "delete"}, {"object_id", 0}}}, "me");
        CHECK(own < fork && edits.object(1) && !edits.object(0));
        cs::Sidecar::saveAs(folder / "s.all.ann.sqlite", "all", store, edits.path());
    }
    const cs::AnnotationStore all(folder / "s.all.ann.sqlite");
    CHECK(all.layers().size() == 3 && all.layers()[0].name == "one" && all.layers()[1].name == "two" && all.layers()[2].name == "new");
    CHECK(!all.object(0) && all.object(1)->geometry == square && all.object(2)->values.at("size") == 7);
    CHECK(all.object(3) && all.object(3)->geometry == line && all.object(3)->values.at("extra") == 3);
    std::filesystem::remove_all(folder);
}

void geoJsonGoesOutAndIn() {
    const auto folder = std::filesystem::temp_directory_path() / ("compass-studio-geojson-" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    const auto path = folder / "s.x.ann.sqlite", file = folder / "x.geojson";
    cs::Sidecar::create(path, "x", {});
    cs::Sidecar s(path);
    const cs::Geometry point{cs::Geometry::Type::Point, {{{5.5, 6}}}}, line{cs::Geometry::Type::Line, {{{0, 0}, {10, 0}, {10, 20}}}};
    const auto holed = polygon({box(0, 0, 10, 10), box(2, 2, 4, 4)});
    s.createLayer("l", {"a", "b, \"c\""}, {{0, point, "p", {{"size", 2.5}, {"odd", NAN}}}, {1, line, {}, {}}, {1, holed, {}, {}}});
    const cs::AnnotationStore view(path);
    const auto& g = view.layers()[0].groups;
    CHECK(cs::writeGeoJson(file, {{path, {g[0].id, g[1].id}, {{g[0].id, 0xff102030}}}}) == 3);
    const auto back = cs::readGeoJson(file);
    CHECK(back.groups == (std::vector<std::string>{"a", "b, \"c\""}) && back.objects.size() == 3 && back.refused == 0);
    CHECK(back.objects[0].name == "p" && back.objects[0].geometry == point && back.objects[0].values == (std::map<std::string, double>{{"size", 2.5}}));
    CHECK(back.objects[1].geometry == line && back.objects[1].group == 1 && !back.objects[1].name);
    CHECK(std::abs(back.objects[2].geometry.area() - 96) < 1e-9);
    std::atomic<bool> cancel = true;
    CHECK(!refusal([&] { cs::readGeoJson(file, &cancel); }).empty());

    const auto read = [&](const char* text) {
        std::ofstream(file) << text;
        return cs::readGeoJson(file);
    };
    // as QuPath has written it over the years: colorRGB, a list of measurements, multi-geometries, no class
    const auto old = read(R"([{"type":"Feature","id":"x","geometry":{"type":"MultiPolygon","coordinates":[[[[0,0],[4,0],[4,4],[0,4],[0,0]]],[[[9,9],[12,9],[12,12],[9,9]]]]},
        "properties":{"objectType":"annotation","classification":{"names":["Tumor","Positive"],"color":[1,2,3]},"measurements":[{"name":"Area","value":3},{"name":"bad","value":"NaN"}]}},
        {"type":"Feature","geometry":{"type":"MultiPoint","coordinates":[[1,2],[3,4]]},"properties":{}},
        {"type":"Feature","geometry":{"type":"Polygon","coordinates":[[[0,0],[1,1]]]},"properties":{}},
        {"type":"Feature","geometry":null}])");
    CHECK(old.groups == (std::vector<std::string>{"Tumor: Positive", "Unclassified"}) && old.objects.size() == 4 && old.refused == 2 && !old.why.empty());
    CHECK(old.objects[1].values == (std::map<std::string, double>{{"Area", 3}}) && old.objects[3].group == 1);
    CHECK(!refusal([&] { read("{\"type\":"); }).empty() && !refusal([&] { read("{\"type\":\"Topology\"}"); }).empty());
    std::filesystem::remove_all(folder);
}

void objectsAreScanned() {
    const auto path = std::filesystem::temp_directory_path() / ("compass-studio-scan-" + std::to_string(getpid()) + ".ann.sqlite");
    cs::Sidecar::create(path, "x", {});
    std::vector<cs::Sidecar::NewObject> objects;
    const int n = 50000;  // enough for several threads
    for (int i = 0; i < n; ++i) {
        cs::Sidecar::NewObject o{size_t(i % 3), {cs::Geometry::Type::Point, {{{double(i), 1}}}}, {}, {{"other", i}}};
        if (i % 2) o.values["v"] = i / 10.;
        objects.push_back(std::move(o));
    }
    cs::Sidecar(path).createLayer("l", {"a", "b", "c"}, objects);
    const auto layer = cs::AnnotationStore(path).layers()[0];
    const int64_t a = layer.groups[0].id, c = layer.groups[2].id;
    using Test = cs::ObjectFilter::Test;
    const auto every = cs::scanObjects(path, {{a, c}, "", Test::None, 0});
    CHECK(int(every.size()) == (n + 2) / 3 + n / 3 && every[0].id == 0 && every[1].id == 2 && every[1].group == 1 && std::isnan(every[0].value));
    auto rows = cs::scanObjects(path, {{a, c}, "v", Test::None, 0});
    CHECK(rows.size() == every.size());
    for (const auto& r : rows) CHECK(r.id % 3 == (r.group ? 2 : 0) && (r.id % 2 ? r.value == float(r.id / 10.) : std::isnan(r.value)));
    cs::sortObjects(rows, cs::ObjectOrder::Value, true);
    CHECK(rows[0].value > rows[1].value && std::isnan(rows.back().value) && !std::isnan(rows[rows.size() / 3].value));
    CHECK(cs::scanObjects(path, {{a}, "v", Test::Equal, 0.9}).size() == 1);  // stored with fewer digits
    for (const auto& r : cs::scanObjects(path, {{c}, "v", Test::AtMost, 100})) CHECK(r.value <= 100);
    CHECK(cs::scanObjects(path, {{a}, "none such", Test::AtLeast, 1}).empty() && cs::scanObjects(path, {{}, "v", Test::None, 0}).empty());
    std::atomic<bool> cancel = true;
    CHECK(refusal([&] { cs::scanObjects(path, {{a}, "v", Test::None, 0}, &cancel); }) == "cancelled");
    std::filesystem::remove(path);
}

/// An image folder with two levels and no tile: all background.
void makeSlide(const std::filesystem::path& image, int width, int height) {
    std::filesystem::create_directories(image);
    std::ofstream(image / "zarr.json") << R"({"zarr_format":3,"node_type":"group","attributes":{"level_count":2,"base_mpp":0.5}})";
    for (int level = 0; level < 2; ++level) {
        std::filesystem::create_directories(image / std::to_string(level));
        const int down = 1 << level;
        std::ofstream(image / std::to_string(level) / "zarr.json")
            << R"({"zarr_format":3,"node_type":"array","shape":[)" << (height + down - 1) / down << "," << (width + down - 1) / down
            << R"(,3],"data_type":"uint8","fill_value":255,"chunk_grid":{"name":"regular","configuration":{"chunk_shape":[4096,4096,3]}},
                "chunk_key_encoding":{"name":"default","configuration":{"separator":"/"}},
                "codecs":[{"name":"sharding_indexed","configuration":{"chunk_shape":[512,512,3],"codecs":[{"name":"bytes"},{"name":"blosc"}],
                "index_codecs":[{"name":"bytes"},{"name":"crc32c"}],"index_location":"end"}}]})";
    }
}

/// All labels of a level.
std::vector<uint8_t> labelsOf(const cs::ZarrPyramid& mask, int level) {
    const int down = 1 << level, w = int((mask.width() + down - 1) / down), h = int((mask.height() + down - 1) / down), size = mask.tileSize();
    std::vector<uint8_t> out(size_t(w) * h);
    for (int row = 0; row * size < h; ++row)
        for (int col = 0; col * size < w; ++col) {
            const auto tile = mask.readTile({level, col, row});
            if (tile.labels.empty()) continue;
            for (int y = 0; y < std::min(tile.height, h - row * size); ++y)
                for (int x = 0; x < std::min(tile.width, w - col * size); ++x)
                    out[size_t(row * size + y) * w + col * size + x] = tile.labels[size_t(y) * tile.width + x];
        }
    return out;
}

/// Rectangles of labels, [x0, x1) x [y0, y1); later ones on top.
struct Patch {
    int x0, y0, x1, y1;
    uint8_t label;
};
std::vector<uint8_t> paint(int w, int h, const std::vector<Patch>& patches) {
    std::vector<uint8_t> out(size_t(w) * h);
    for (const auto& p : patches)
        for (int y = p.y0; y < p.y1; ++y) std::fill(&out[size_t(y) * w + p.x0], &out[size_t(y) * w + p.x0] + (p.x1 - p.x0), p.label);
    return out;
}

void masksAreWrittenReadAndTraced() {
    const auto folder = std::filesystem::temp_directory_path() / ("compass-studio-masks-" + std::to_string(getpid()));
    constexpr int W = 5000, H = 1301;  // more than a shard wide
    const auto slide = folder / "s.zarr";
    makeSlide(slide, W, H);
    // a ring over the edge of tiles and of shards with a region in its hole; two squares that share
    // a corner; an edge of the slide; a single pixel
    const auto want = paint(W, H, {{4000, 400, 4200, 700, 1}, {4050, 450, 4150, 650, 0}, {4090, 500, 4100, 510, 7},
                                   {10, 10, 20, 20, 2}, {20, 20, 30, 30, 2}, {4990, 1290, W, H, 200}, {600, 600, 601, 601, 1}});
    const auto draw = [&](int x, int y, int w, int h, uint8_t* out) {
        for (int j = 0; j < h; ++j) std::memcpy(out + size_t(j) * w, &want[size_t(y + j) * W + x], size_t(w));
    };
    const auto path = folder / "s.regions.map.zarr";
    const cs::LabelTable table{{1, {"tumour", 0xffd62728}}, {2, {"“stroma”", 0xff2ca02c}}, {7, {"empty", 0xff000001}}};
    cs::writeLabelMap(path, slide, draw, table, {{"kind", "test"}});
    CHECK(cs::LabelMap::of(slide, folder) == std::vector{path});
    const auto map = cs::LabelMap::open(path);
    CHECK(map->labels() == table && map->label(200).name == "label 200" && map->label(200).color == cs::LabelMap::defaultColor(200));
    CHECK(labelsOf(*map->pyramid(), 0) == want);
    std::vector<uint8_t> half;
    for (int y = 0; y < H; y += 2)
        for (int x = 0; x < W; x += 2) half.push_back(want[size_t(y) * W + x]);
    CHECK(labelsOf(*map->pyramid(), 1) == half);
    // background is not stored: only the shards with labels are there
    CHECK(std::filesystem::exists(path / "0/c/0/0") && std::filesystem::exists(path / "0/c/0/1") && !std::filesystem::exists(folder / ".s.regions.map.zarr.partial"));

    // neither replaced, nor half written
    CHECK(!refusal([&] { cs::writeLabelMap(path, slide, draw, table, {}); }).empty());
    const std::atomic<bool> cancel = true;
    CHECK(!refusal([&] { cs::writeLabelMap(folder / "s.no.map.zarr", slide, draw, table, {}, {&cancel}); }).empty());
    CHECK(std::distance(std::filesystem::directory_iterator(folder), {}) == 2);
    // a mask is not a slide, nor a slide a mask
    CHECK(refusal([&] { cs::ZarrPyramid::open(path); }).find("mask") != std::string::npos);
    CHECK(!refusal([&] { cs::LabelMap::open(slide); }).empty());

    for (const int block : {1, 2, 8}) {
        const auto traced = cs::traceMask(*map->pyramid(), {}, block);
        const auto count = traced.countByLabel();
        CHECK(traced.size() == 6 && count[1] == 2 && count[2] == 2 && count[7] == 1 && count[200] == 1);
        bool ring = false;
        for (size_t i = 0; i < traced.size(); ++i) {
            const auto g = traced.geometry(i);
            CHECK(g.type == cs::Geometry::Type::Polygon && cs::problem(g).empty());
            if (traced.label(i) == 1 && g.parts.size() == 2) ring = g.parts[0].size() == 5 && g.parts[1].size() == 5;  // corners only, closed
        }
        CHECK(ring);
    }
    std::filesystem::remove_all(folder);
}

void layersBecomeMasks() {
    const auto folder = std::filesystem::temp_directory_path() / ("compass-studio-export-" + std::to_string(getpid()));
    constexpr int W = 700, H = 600;
    const auto slide = folder / "s.zarr", db = folder / "s.a.ann.sqlite";
    makeSlide(slide, W, H);
    cs::Sidecar::create(db, "a", {W, H, 0.5});
    const auto holed = polygon({box(100, 100, 300, 300), box(150, 150, 200, 200)});
    const cs::Geometry point{cs::Geometry::Type::Point, {{{5, 6}}}}, line{cs::Geometry::Type::Line, {{{0, 0}, {10, 0}}}};
    {
        cs::Sidecar s(db);
        const QJsonObject labels{{"9", QJsonObject{{"name", "late"}, {"color", "#010203"}}}};
        s.createLayer("l", {"early", "late"}, 6, [&](size_t i) {
            const std::vector<cs::Geometry> all{holed, polygon({box(250, 250, 350, 350)}), polygon({box(500.5, 10.5, 502.5, 12.5)}), polygon({box(690, 590, 900, 900)}), point, line};
            return cs::Sidecar::NewObject{i == 1 ? 1u : 0u, all[i], {}, {}};
        }, labels, {});
    }
    const auto exported = [&](const char* name) {
        const cs::AnnotationStore store(db);
        cs::LayerToMask work;
        work.store = db, work.layer = store.layers()[0].id, work.slide = slide;
        for (const auto& g : store.layers()[0].groups) work.groups.push_back({g.id, g.name, g.color.value_or(0xff112233), g.label});
        const auto result = work.write(folder / name);
        CHECK(result.overlapping == 2500 && result.leftOut == 2);
        return cs::LabelMap::open(folder / name);
    };
    const auto map = exported("s.one.map.zarr");
    // the label and the colour that the layer had are kept; the other group takes the first free one
    CHECK((map->labels() == cs::LabelTable{{1, {"early", 0xff112233}}, {9, {"late", 0xff010203}}}));
    // pixel centres on the edge at 500.5 are inside at the left and top, outside at the right and bottom
    const auto got = labelsOf(*map->pyramid(), 0);
    CHECK(got == paint(W, H, {{100, 100, 300, 300, 1}, {150, 150, 200, 200, 0}, {250, 250, 350, 350, 9}, {500, 10, 502, 12, 1}, {690, 590, W, H, 1}}));

    // the numbers survive a new name and leave with the group
    {
        cs::Sidecar s(db);
        const auto layer = cs::AnnotationStore(db).layers()[0];
        s.renameLayer(layer.id, "other"), s.renameGroup(layer.groups[1].id, "last");
        const auto now = cs::AnnotationStore(db).layers()[0];
        CHECK(now.groups[1].label == 9 && now.groups[1].name == "last" && now.groups[1].color == 0xff010203u && now.groups[0].label == 0);
        s.removeLayer(layer.id);
        const auto next = s.createLayer("other", {"last"}, {});
        CHECK(next != layer.id && cs::AnnotationStore(db).layers()[0].groups[0].label == 0);
    }
    std::filesystem::remove_all(folder);
}

void masksAreDrawnOverTheImage() {
    cs::Tile image, mask;
    image.width = image.height = 1, image.pixels = {0xff204060};
    mask.width = mask.height = 4, mask.labels = {0, 1, 2, 0, 1, 1, 2, 2, 0, 0, 0, 0, 3, 3, 3, 3};
    cs::TilePlan plan;
    cs::MaskPlan over;
    plan.tileSize = over.tiles.tileSize = 512;
    cs::TileQuad quad{};
    quad.x1 = 32, quad.y1 = 32, quad.tile = std::make_shared<const cs::Tile>(image);
    plan.quads.push_back(quad);
    quad.tile = std::make_shared<const cs::Tile>(mask);
    over.tiles.quads.push_back(quad);
    cs::MaskColors colors{};
    colors[1] = 0xffff0000, colors[3] = 0xff00ff00;  // 2 is not ticked
    over.colors = std::make_shared<const cs::MaskColors>(colors);
    cs::Scene scene;
    scene.style.maskOpacity = 1;
    const cs::View view{0, 0, 8, 32, 32};
    std::vector<uint32_t> px(32 * 32);
    const auto wanted = [&](uint32_t one, uint32_t three) {
        int wrong = 0;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x) {
                const int label = mask.labels[size_t(y / 8 * 4 + x / 8)];
                wrong += px[size_t(y * 32 + x)] != (label == 1 ? one : label == 3 ? three : 0xff204060);
            }
        return wrong;
    };
    cs::drawOnCpu(plan, scene, view, px.data(), {over});
    CHECK(wanted(0xffff0000, 0xff00ff00) == 0);  // sharp edges, no colour between two labels
    scene.style.maskOpacity = 0.5f;
    cs::drawOnCpu(plan, scene, view, px.data(), {over});
    CHECK(wanted(0xff8f2030, 0xff109f30) == 0);
    scene.style.maskOpacity = 0;
    cs::drawOnCpu(plan, scene, view, px.data(), {over});
    CHECK(wanted(0xff204060, 0xff204060) == 0);
}

}  // namespace

int main() {
    masksAreWrittenReadAndTraced();
    layersBecomeMasks();
    masksAreDrawnOverTheImage();
    objectsAreScanned();
    geoJsonGoesOutAndIn();
    linesAndPointsAreDrawn();
    databasesAreMadeAndEditedDirectly();
    polygonsAreSortedIntoChunks();
    fillsHolesAndEdges();
    opacityFadesImageAndAnnotations();
    mostFrequentGroupWins();
    simplifiedOutlinesStayClose();
    storeIsReadWithoutChangingIt();
    geometriesAreChecked();
    editsGoToTheSidecar();
    std::printf(failures ? "%d check(s) failed\n" : "all passed\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
