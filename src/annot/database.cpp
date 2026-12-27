#include "annot/database.h"

#include <cstring>
#include <stdexcept>

namespace cs {

std::string uriOf(const std::filesystem::path& path, const char* query) {
    static const char* hex = "0123456789ABCDEF";
    std::string uri = "file:";
    for (const unsigned char c : std::filesystem::absolute(path).string()) {
        if (std::isalnum(c) || std::strchr("/-_.~", c)) uri += char(c);
        else uri += {'%', hex[c >> 4], hex[c & 15]};
    }
    return uri + query;
}

Database::Database(const std::filesystem::path& path, Mode mode) : name_(path.filename().string()) {
    const auto fail = [this] {
        const std::string why = sqlite3_errmsg(db_);
        sqlite3_close(db_);
        throw std::runtime_error(name_ + ": " + why);
    };
    if (mode != Mode::ReadOnly) {
        if (!tryOpen(uriOf(path, mode == Mode::Create ? "?mode=rwc" : "?mode=rw"),
                     SQLITE_OPEN_READWRITE | (mode == Mode::Create ? SQLITE_OPEN_CREATE : 0)))
            fail();
        return;
    }
    if (!tryOpen(uriOf(path, "?mode=ro"), SQLITE_OPEN_READONLY)) {
        // a store in WAL mode in a folder that cannot be written needs this
        sqlite3_close(db_);
        if (!tryOpen(uriOf(path, "?mode=ro&immutable=1"), SQLITE_OPEN_READONLY)) fail();
    }
    sqlite3_exec(db_, "PRAGMA query_only = ON; PRAGMA mmap_size = 8589934592", nullptr, nullptr, nullptr);
}

bool Database::tryOpen(const std::string& uri, int flags) {
    return sqlite3_open_v2(uri.c_str(), &db_, flags | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX, nullptr) == SQLITE_OK &&
           sqlite3_exec(db_, "SELECT 1 FROM sqlite_master", nullptr, nullptr, nullptr) == SQLITE_OK;
}

void Database::run(const char* sql) const {
    if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) fail();
}

Query::Query(const Database& db, const char* sql) : db_(db) {
    if (sqlite3_prepare_v2(db.get(), sql, -1, &stmt_, nullptr) != SQLITE_OK) db.fail();
}

bool Query::next() {
    const int rc = sqlite3_step(stmt_);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) db_.fail();
    return rc == SQLITE_ROW;
}

std::string Query::textAt(int c) const {
    const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, c));
    return t ? t : "";
}

std::optional<ObjectInfo> readObject(const Database& db, int64_t id) {
    Query q(db,
            "SELECT o.type_code, o.name, o.wkb, g.layer_id, g.group_id, s.ids_u32, s.vals_f32 FROM objects o"
            " JOIN object_groups og ON og.object_id = o.object_id JOIN groups g ON g.group_id = og.group_id"
            " LEFT JOIN object_scalar_sparse s ON s.object_id = o.object_id"
            " WHERE o.object_id = ? ORDER BY g.group_id LIMIT 1");
    if (!q.integer(id).next()) return {};
    ObjectInfo o;
    o.id = id, o.type = int(q.integerAt(0));
    if (!q.isNull(1)) o.name = q.textAt(1);
    o.geometry = fromWkb(q.blobAt(2));
    o.layer = q.integerAt(3), o.group = q.integerAt(4);
    const auto ids = q.blobAt(5), values = q.blobAt(6);
    for (size_t at = 0; at + 4 <= std::min(ids.size(), values.size()); at += 4) {
        uint32_t attribute;
        float value;
        std::memcpy(&attribute, &ids[at], 4), std::memcpy(&value, &values[at], 4);
        Query name(db, "SELECT attr_name FROM scalar_attributes WHERE attr_id = ?");
        if (name.integer(attribute).next()) o.values[name.textAt(0)] = value;
    }
    return o;
}

}  // namespace cs
