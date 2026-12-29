#include "annot/annotation_store.h"

#include <QColor>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <thread>

#include "annot/database.h"

namespace cs {
namespace {

constexpr int kPoint = 1, kLine = 3, kPolygon = 4;  // objects.type_code
constexpr const char* kSuffix = ".ann.sqlite";

template <class T>
T take(std::span<const uint8_t>& from) {
    if (from.size() < sizeof(T)) throw std::runtime_error("a geometry is truncated");
    T v;
    std::memcpy(&v, from.data(), sizeof(T));
    from = from.subspan(sizeof(T));
    return v;
}

void appendVertices(std::span<const uint8_t>& wkb, uint32_t n, Rings& to) {
    if (wkb.size() / 16 < n) throw std::runtime_error("a geometry is truncated");
    const size_t at = to.xy.size();
    to.xy.resize(at + size_t(n) * 2);
    for (size_t k = 0; k < size_t(n) * 2; ++k) {
        double v;
        std::memcpy(&v, wkb.data() + k * 8, 8);
        to.xy[at + k] = float(v);
    }
    wkb = wkb.subspan(size_t(n) * 16);
    to.ringStart.push_back(to.vertices());
}

/// Appends a little-endian WKB polygon. Rings are stored closed there, and here.
void appendPolygon(std::span<const uint8_t> wkb, Rings& to) {
    if (take<uint8_t>(wkb) != 1 || take<uint32_t>(wkb) != 3) throw std::runtime_error("a geometry is not a plain polygon");
    const auto rings = take<uint32_t>(wkb);
    for (uint32_t r = 0; r < rings; ++r) {
        const auto n = take<uint32_t>(wkb);
        appendVertices(wkb, n, to);
    }
}

void appendLine(std::span<const uint8_t> wkb, Rings& to) {
    if (take<uint8_t>(wkb) != 1 || take<uint32_t>(wkb) != 2) throw std::runtime_error("a geometry is not a plain line");
    const auto n = take<uint32_t>(wkb);
    appendVertices(wkb, n, to);
}

}  // namespace

AnnotationStore::AnnotationStore(std::filesystem::path path) : path_(std::move(path)) {
    const Database db(path_);
    std::string version;
    for (Query q(db, "SELECT key, value FROM meta"); q.next();) {
        const auto key = q.textAt(0);
        if (key == "schema_version") version = q.textAt(1);
        if (key == "image_width") width_ = std::atoi(q.textAt(1).c_str());
        if (key == "image_height") height_ = std::atoi(q.textAt(1).c_str());
    }
    if (version != "1") throw std::runtime_error(db.name() + ": not a COMPASS annotation store of version 1");
    for (Query q(db, "SELECT layer_id, name FROM layers ORDER BY layer_id"); q.next();)
        layers_.push_back({q.integerAt(0), q.textAt(1), {}});
    for (Query q(db, "SELECT layer_id, group_id, name FROM groups ORDER BY group_id"); q.next();)
        for (Layer& l : layers_)
            if (l.id == q.integerAt(0)) l.groups.push_back({q.integerAt(1), q.textAt(2)});
    for (Layer& l : layers_) {
        Query q(db, "SELECT value FROM meta WHERE key = ?");
        if (!q.text(labelTableKey(l.name)).next()) continue;
        const auto table = QJsonDocument::fromJson(QByteArray::fromStdString(q.textAt(0))).object();
        for (auto it = table.begin(); it != table.end(); ++it)
            for (Group& g : l.groups)
                if (it.value().toObject()["name"].toString().toStdString() == g.name) {
                    g.label = it.key().toInt();
                    if (const QColor c(it.value().toObject()["color"].toString()); c.isValid()) g.color = c.rgb();
                }
    }
}

std::vector<std::pair<int64_t, int64_t>> AnnotationStore::countObjects() const {
    const Database db(path_);
    std::vector<std::pair<int64_t, int64_t>> out;
    for (Query q(db, "SELECT group_id, count(*) FROM object_groups GROUP BY group_id"); q.next();)
        out.emplace_back(q.integerAt(0), q.integerAt(1));
    return out;
}

std::optional<ObjectInfo> AnnotationStore::object(int64_t id) const { return readObject(Database(path_), id); }

std::vector<std::string> AnnotationStore::attributes() const {
    const Database db(path_);
    std::vector<std::string> out;
    for (Query q(db, "SELECT attr_name FROM scalar_attributes ORDER BY attr_name"); q.next();) out.push_back(q.textAt(0));
    return out;
}

GroupObjects AnnotationStore::load(int64_t group) const {
    // Split the group into runs of consecutive ids with about as many objects each.
    std::vector<int64_t> from;
    {
        const Database db(path_);
        std::vector<int64_t> ids;
        Query q(db, "SELECT object_id FROM object_groups WHERE group_id = ? ORDER BY object_id");
        for (q.integer(group); q.next();) ids.push_back(q.integerAt(0));
        const size_t cores = std::max(1u, std::thread::hardware_concurrency() / 2);
        const size_t parts = std::clamp<size_t>(ids.size() / 20000, 1, std::min<size_t>(cores, 8));
        for (size_t p = 0; p < parts && !ids.empty(); ++p) from.push_back(ids[ids.size() * p / parts]);
        if (!ids.empty()) from.push_back(ids.back() + 1);
    }
    const size_t parts = from.empty() ? 0 : from.size() - 1;
    std::array<std::vector<PolygonBatch>, 3> batches;  // by ShapeKind
    for (auto& b : batches) b.resize(parts);
    std::vector<std::exception_ptr> errors(parts);
    std::vector<std::thread> threads;
    for (size_t p = 0; p < parts; ++p)
        threads.emplace_back([&, p] {
            try {
                const Database db(path_);
                // CROSS JOIN fixes the order: COMPASS stores carry no statistics
                Query q(db,
                        "SELECT o.object_id, o.type_code, o.min_x, o.min_y, o.max_x, o.max_y, o.wkb"
                        " FROM object_groups og CROSS JOIN objects o ON o.object_id = og.object_id"
                        " WHERE og.group_id = ? AND og.object_id >= ? AND og.object_id < ?");
                for (q.integer(group).integer(from[p]).integer(from[p + 1]); q.next();) {
                    const auto type = q.integerAt(1);
                    if (type == kPoint) {
                        batches[int(ShapeKind::Point)][p].add(q.integerAt(0), float(q.realAt(2)), float(q.realAt(3)));
                        continue;
                    }
                    if (type != kPolygon && type != kLine) continue;
                    auto& b = batches[int(type == kPolygon ? ShapeKind::Polygon : ShapeKind::Line)][p];
                    if (type == kPolygon) appendPolygon(q.blobAt(6), b.rings);
                    else appendLine(q.blobAt(6), b.rings);
                    b.ids.push_back(q.integerAt(0));
                    b.boxes.push_back({float(q.realAt(2)), float(q.realAt(3)), float(q.realAt(4)), float(q.realAt(5))});
                    b.firstRing.push_back(b.rings.rings());
                }
            } catch (...) {
                errors[p] = std::current_exception();
            }
        });
    for (auto& t : threads) t.join();
    for (const auto& e : errors)
        if (e) std::rethrow_exception(e);
    const auto make = [&](ShapeKind kind) { return std::make_shared<const PolygonSet>(std::move(batches[int(kind)]), kind); };
    return {make(ShapeKind::Polygon), make(ShapeKind::Line), make(ShapeKind::Point)};
}

std::vector<std::filesystem::path> storesOf(const std::filesystem::path& image,
                                            const std::vector<std::filesystem::path>& folders) {
    const std::string slide = image.stem().string();
    std::vector<std::filesystem::path> out;
    for (const auto& folder : folders) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(folder, ec)) {
            const std::string name = e.path().filename().string();
            if (name.ends_with(kSuffix) && name.starts_with(slide + ".")) out.push_back(e.path());
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

}  // namespace cs
