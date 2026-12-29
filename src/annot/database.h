#pragma once
#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

#include "annot/annotation_store.h"

namespace cs {

/// A connection to an SQLite file. Errors are thrown as std::runtime_error with the
/// file name and SQLite's message.
class Database {
public:
    enum class Mode { ReadOnly, ReadWrite, Create };
    explicit Database(const std::filesystem::path& path, Mode mode = Mode::ReadOnly);
    ~Database() { sqlite3_close(db_); }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    void run(const char* sql) const;  // one or more statements without parameters
    [[noreturn]] void fail() const { throw std::runtime_error(name_ + ": " + sqlite3_errmsg(db_)); }
    sqlite3* get() const { return db_; }
    const std::string& name() const { return name_; }

private:
    bool tryOpen(const std::string& uri, int flags);
    std::string name_;
    sqlite3* db_ = nullptr;
};

/// A prepared statement; parameters are bound in order.
class Query {
public:
    Query(const Database& db, const char* sql);
    ~Query() { sqlite3_finalize(stmt_); }
    Query(const Query&) = delete;
    Query& operator=(const Query&) = delete;

    Query& integer(int64_t v) { return check(sqlite3_bind_int64(stmt_, ++bound_, v)); }
    Query& real(double v) { return check(sqlite3_bind_double(stmt_, ++bound_, v)); }
    Query& text(const std::string& v) { return check(sqlite3_bind_text(stmt_, ++bound_, v.data(), int(v.size()), SQLITE_TRANSIENT)); }
    Query& text(const std::optional<std::string>& v) { return v ? text(*v) : check(sqlite3_bind_null(stmt_, ++bound_)); }
    Query& blob(std::span<const uint8_t> v) { return check(sqlite3_bind_blob(stmt_, ++bound_, v.data(), int(v.size()), SQLITE_TRANSIENT)); }

    /// To run it again with other parameters.
    Query& reset() { return sqlite3_reset(stmt_), bound_ = 0, *this; }

    bool next();
    void run() {
        while (next()) {}
    }
    bool isNull(int c) const { return sqlite3_column_type(stmt_, c) == SQLITE_NULL; }
    int64_t integerAt(int c) const { return sqlite3_column_int64(stmt_, c); }
    double realAt(int c) const { return sqlite3_column_double(stmt_, c); }
    std::string textAt(int c) const;
    std::span<const uint8_t> blobAt(int c) const {
        const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(stmt_, c));
        return {p, size_t(sqlite3_column_bytes(stmt_, c))};
    }

private:
    Query& check(int rc) {
        if (rc != SQLITE_OK) db_.fail();
        return *this;
    }
    const Database& db_;
    sqlite3_stmt* stmt_ = nullptr;
    int bound_ = 0;
};

std::string uriOf(const std::filesystem::path& path, const char* query);
std::optional<ObjectInfo> readObject(const Database& db, int64_t id);
/// Where COMPASS keeps the labels of a layer that was made from a mask: a key of the table
/// meta, whose value is JSON, {"1": {"name": "tumor", "color": "#d62728"}, ...}.
inline std::string labelTableKey(const std::string& layer) { return "label_table:" + layer; }

}  // namespace cs
