#include "annot/annotation_store.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <thread>

namespace cs {
namespace {

constexpr int kPolygon = 4;  // objects.type_code
constexpr const char* kSuffix = ".ann.sqlite";

std::string uriOf(const std::filesystem::path& path, const char* query) {
    static const char* hex = "0123456789ABCDEF";
    std::string uri = "file:";
    for (const unsigned char c : std::filesystem::absolute(path).string()) {
        if (std::isalnum(c) || std::strchr("/-_.~", c)) uri += char(c);
        else uri += {'%', hex[c >> 4], hex[c & 15]};
    }
    return uri + query;
}

class Database {
public:
    explicit Database(const std::filesystem::path& path) : name_(path.filename().string()) {
        if (!tryOpen(uriOf(path, "?mode=ro"))) {
            // a store in WAL mode in a folder that cannot be written needs this
            sqlite3_close(db_);
            if (!tryOpen(uriOf(path, "?mode=ro&immutable=1"))) {
                const std::string why = sqlite3_errmsg(db_);
                sqlite3_close(db_);
                throw std::runtime_error(name_ + ": " + why);
            }
        }
        sqlite3_exec(db_, "PRAGMA query_only = ON; PRAGMA mmap_size = 8589934592", nullptr, nullptr, nullptr);
    }
    ~Database() { sqlite3_close(db_); }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    [[noreturn]] void fail() const { throw std::runtime_error(name_ + ": " + sqlite3_errmsg(db_)); }
    sqlite3* get() const { return db_; }
    const std::string& name() const { return name_; }

private:
    bool tryOpen(const std::string& uri) {
        return sqlite3_open_v2(uri.c_str(), &db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX, nullptr) == SQLITE_OK &&
               sqlite3_exec(db_, "SELECT 1 FROM sqlite_master", nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    std::string name_;
    sqlite3* db_ = nullptr;
};

class Query {
public:
    Query(const Database& db, const char* sql) : db_(db) {
        if (sqlite3_prepare_v2(db.get(), sql, -1, &stmt_, nullptr) != SQLITE_OK) db.fail();
    }
    ~Query() { sqlite3_finalize(stmt_); }
    Query(const Query&) = delete;
    Query& operator=(const Query&) = delete;

    Query& bind(int at, int64_t v) {
        sqlite3_bind_int64(stmt_, at, v);
        return *this;
    }
    bool next() {
        const int rc = sqlite3_step(stmt_);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE) db_.fail();
        return rc == SQLITE_ROW;
    }
    int64_t integer(int c) const { return sqlite3_column_int64(stmt_, c); }
    double real(int c) const { return sqlite3_column_double(stmt_, c); }
    std::string text(int c) const {
        const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, c));
        return t ? t : "";
    }
    std::span<const uint8_t> blob(int c) const {
        const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(stmt_, c));
        return {p, size_t(sqlite3_column_bytes(stmt_, c))};
    }

private:
    const Database& db_;
    sqlite3_stmt* stmt_ = nullptr;
};

template <class T>
T take(std::span<const uint8_t>& from) {
    if (from.size() < sizeof(T)) throw std::runtime_error("a geometry is truncated");
    T v;
    std::memcpy(&v, from.data(), sizeof(T));
    from = from.subspan(sizeof(T));
    return v;
}

/// Appends a little-endian WKB polygon. Rings are stored closed there, and here.
void appendPolygon(std::span<const uint8_t> wkb, Rings& to) {
    if (take<uint8_t>(wkb) != 1 || take<uint32_t>(wkb) != 3) throw std::runtime_error("a geometry is not a plain polygon");
    const auto rings = take<uint32_t>(wkb);
    for (uint32_t r = 0; r < rings; ++r) {
        const auto n = take<uint32_t>(wkb);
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
}

}  // namespace

AnnotationStore::AnnotationStore(std::filesystem::path path) : path_(std::move(path)) {
    const Database db(path_);
    std::string version;
    for (Query q(db, "SELECT key, value FROM meta"); q.next();) {
        const auto key = q.text(0);
        if (key == "schema_version") version = q.text(1);
        if (key == "image_width") width_ = std::atoi(q.text(1).c_str());
        if (key == "image_height") height_ = std::atoi(q.text(1).c_str());
    }
    if (version != "1") throw std::runtime_error(db.name() + ": not a COMPASS annotation store of version 1");
    for (Query q(db, "SELECT layer_id, name FROM layers ORDER BY layer_id"); q.next();)
        layers_.push_back({q.integer(0), q.text(1), {}});
    for (Query q(db, "SELECT layer_id, group_id, name FROM groups ORDER BY group_id"); q.next();)
        for (Layer& l : layers_)
            if (l.id == q.integer(0)) l.groups.push_back({q.integer(1), q.text(2)});
}

std::vector<std::pair<int64_t, int64_t>> AnnotationStore::countObjects() const {
    const Database db(path_);
    std::vector<std::pair<int64_t, int64_t>> out;
    for (Query q(db, "SELECT group_id, count(*) FROM object_groups GROUP BY group_id"); q.next();)
        out.emplace_back(q.integer(0), q.integer(1));
    return out;
}

PolygonSetPtr AnnotationStore::loadPolygons(int64_t group) const {
    // Split the group into runs of consecutive ids with about as many objects each.
    std::vector<int64_t> from;
    {
        const Database db(path_);
        std::vector<int64_t> ids;
        Query q(db, "SELECT object_id FROM object_groups WHERE group_id = ? ORDER BY object_id");
        for (q.bind(1, group); q.next();) ids.push_back(q.integer(0));
        const size_t cores = std::max(1u, std::thread::hardware_concurrency() / 2);
        const size_t parts = std::clamp<size_t>(ids.size() / 20000, 1, std::min<size_t>(cores, 8));
        for (size_t p = 0; p < parts && !ids.empty(); ++p) from.push_back(ids[ids.size() * p / parts]);
        if (!ids.empty()) from.push_back(ids.back() + 1);
    }
    const size_t parts = from.empty() ? 0 : from.size() - 1;
    std::vector<PolygonBatch> batches(parts);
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
                auto& b = batches[p];
                for (q.bind(1, group).bind(2, from[p]).bind(3, from[p + 1]); q.next();) {
                    if (q.integer(1) != kPolygon) continue;
                    appendPolygon(q.blob(6), b.rings);
                    b.ids.push_back(q.integer(0));
                    b.boxes.push_back({float(q.real(2)), float(q.real(3)), float(q.real(4)), float(q.real(5))});
                    b.firstRing.push_back(b.rings.rings());
                }
            } catch (...) {
                errors[p] = std::current_exception();
            }
        });
    for (auto& t : threads) t.join();
    for (const auto& e : errors)
        if (e) std::rethrow_exception(e);
    return std::make_shared<const PolygonSet>(std::move(batches));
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
