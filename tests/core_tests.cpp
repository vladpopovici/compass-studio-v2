// Tests of the parts without a window, on small stores made here.
#include <sqlite3.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>

#include "annot/annotation_store.h"
#include "core/parallel.h"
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
    const auto a = store.loadPolygons(1), b = store.loadPolygons(2);
    CHECK(a->size() == n * 9 / 10 && b->size() == n / 10);
    CHECK(store.loadPolygons(99)->size() == 0);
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

}  // namespace

int main() {
    polygonsAreSortedIntoChunks();
    fillsHolesAndEdges();
    opacityFadesImageAndAnnotations();
    mostFrequentGroupWins();
    simplifiedOutlinesStayClose();
    storeIsReadWithoutChangingIt();
    std::printf(failures ? "%d check(s) failed\n" : "all passed\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
