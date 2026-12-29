#include "annot/sidecar.h"

#include <fcntl.h>
#include <unistd.h>

#include <QJsonDocument>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace cs {
namespace {

// The COMPASS schema, version 1 (compass/core/annot/schema.py), then the browser version's tables.
constexpr const char* kSchema = R"sql(
CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS layers (layer_id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE);
CREATE TABLE IF NOT EXISTS groups (
  group_id INTEGER PRIMARY KEY,
  layer_id INTEGER NOT NULL REFERENCES layers(layer_id) ON DELETE CASCADE,
  name     TEXT NOT NULL,
  UNIQUE(layer_id, name)
);
CREATE INDEX IF NOT EXISTS idx_groups_layer ON groups(layer_id);
CREATE TABLE IF NOT EXISTS objects (
  object_id  INTEGER PRIMARY KEY,
  type_code  INTEGER NOT NULL,
  name       TEXT,
  wkb        BLOB    NOT NULL,
  circle_r   REAL,
  min_x      REAL    NOT NULL,
  min_y      REAL    NOT NULL,
  max_x      REAL    NOT NULL,
  max_y      REAL    NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_objects_type ON objects(type_code);
CREATE TABLE IF NOT EXISTS object_groups (
  object_id INTEGER NOT NULL REFERENCES objects(object_id) ON DELETE CASCADE,
  group_id  INTEGER NOT NULL REFERENCES groups(group_id)  ON DELETE CASCADE,
  PRIMARY KEY (object_id, group_id)
) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS idx_object_groups_group  ON object_groups(group_id);
CREATE INDEX IF NOT EXISTS idx_object_groups_object ON object_groups(object_id);
CREATE TRIGGER IF NOT EXISTS trg_object_groups_one_layer
BEFORE INSERT ON object_groups
BEGIN
  SELECT CASE
    WHEN EXISTS (
      SELECT 1
      FROM object_groups og
      JOIN groups g_existing ON g_existing.group_id = og.group_id
      JOIN groups g_new      ON g_new.group_id      = NEW.group_id
      WHERE og.object_id = NEW.object_id
        AND g_existing.layer_id != g_new.layer_id
    )
    THEN RAISE(ABORT, 'Object cannot belong to groups from multiple layers')
  END;
END;
CREATE VIRTUAL TABLE IF NOT EXISTS objects_rtree USING rtree(object_id, min_x, max_x, min_y, max_y);
CREATE TRIGGER IF NOT EXISTS trg_objects_insert AFTER INSERT ON objects
BEGIN
  INSERT INTO objects_rtree(object_id, min_x, max_x, min_y, max_y)
  VALUES (NEW.object_id, NEW.min_x, NEW.max_x, NEW.min_y, NEW.max_y);
END;
CREATE TRIGGER IF NOT EXISTS trg_objects_delete AFTER DELETE ON objects
BEGIN
  DELETE FROM objects_rtree WHERE object_id = OLD.object_id;
END;
CREATE TRIGGER IF NOT EXISTS trg_objects_bbox_update
AFTER UPDATE OF min_x, max_x, min_y, max_y ON objects
BEGIN
  UPDATE objects_rtree
  SET min_x = NEW.min_x, max_x = NEW.max_x, min_y = NEW.min_y, max_y = NEW.max_y
  WHERE object_id = NEW.object_id;
END;
CREATE TABLE IF NOT EXISTS scalar_attributes (attr_id INTEGER PRIMARY KEY, attr_name TEXT NOT NULL UNIQUE);
CREATE TABLE IF NOT EXISTS object_scalar_sparse (
  object_id INTEGER PRIMARY KEY REFERENCES objects(object_id) ON DELETE CASCADE,
  ids_u32   BLOB NOT NULL,
  vals_f32  BLOB NOT NULL
);
CREATE TABLE IF NOT EXISTS cs_state (id INTEGER PRIMARY KEY CHECK (id = 1), revision INTEGER NOT NULL);
INSERT OR IGNORE INTO cs_state(id, revision) VALUES (1, 0);
CREATE TABLE IF NOT EXISTS cs_oplog (
  revision INTEGER PRIMARY KEY,
  ts       REAL NOT NULL,
  client   TEXT,
  ops      TEXT NOT NULL,
  inverse  TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS cs_forks (
  layer_id        INTEGER PRIMARY KEY REFERENCES layers(layer_id) ON DELETE CASCADE,
  source_store    TEXT NOT NULL,
  source_layer_id INTEGER NOT NULL,
  source_version  TEXT,
  created         REAL NOT NULL
);
INSERT OR IGNORE INTO meta(key, value) VALUES
  ('schema_version', '1'), ('cs_sidecar_version', '1'), ('last_layer_id', '0'), ('last_group_id', '0'), ('last_object_id', '-1');
)sql";
// Added to files of any age.
constexpr const char* kSaves = R"sql(
CREATE TABLE IF NOT EXISTS cs_saves (
  layer_id INTEGER PRIMARY KEY REFERENCES layers(layer_id) ON DELETE CASCADE,
  revision INTEGER NOT NULL
);
)sql";
constexpr const char* kSuffix = ".curation.sqlite";
constexpr const char* kOwn = "cs_own";  // in meta: 1 for a store made here

double now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

std::string resolved(const std::filesystem::path& p) { return std::filesystem::weakly_canonical(p).string(); }

std::string metaOf(const Database& db, const char* key) {
    Query q(db, "SELECT value FROM meta WHERE key = ?");
    return q.text(std::string(key)).next() ? q.textAt(0) : std::string();
}

void removeDatabase(const std::filesystem::path& path) {
    std::error_code ec;
    for (const char* more : {"", "-wal", "-shm", "-journal"}) std::filesystem::remove(path.string() + more, ec);
}

void syncToDisk(const std::filesystem::path& path) {
    if (const int f = ::open(path.c_str(), O_RDONLY); f >= 0) ::fsync(f), ::close(f);
}

// Python writes NaN and Infinity as bare words, which JSON does not have: attribute
// values can be such. They are strings in memory.
std::string dump(const QJsonArray& a) {
    std::string s = QJsonDocument(a).toJson(QJsonDocument::Compact).toStdString();
    for (const char* word : {"NaN", "Infinity", "-Infinity"}) {
        const std::string quoted = std::string("\"\\u0001") + word + "\"";
        for (size_t at = 0; (at = s.find(quoted, at)) != std::string::npos;) s.replace(at, quoted.size(), word);
    }
    return s;
}
QJsonArray parse(const std::string& s) {
    std::string t;
    bool quoted = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (quoted) {
            t += c;
            if (c == '\\' && i + 1 < s.size()) t += s[++i];
            else if (c == '"') quoted = false;
            continue;
        }
        size_t n = 0;
        for (const char* word : {"NaN", "Infinity", "-Infinity"})
            if (s.compare(i, std::strlen(word), word) == 0) n = std::strlen(word);
        if (n) t += "\"\\u0001" + s.substr(i, n) + "\"", i += n - 1;
        else t += c, quoted = c == '"';
    }
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(t), &error);
    if (!doc.isArray()) throw std::runtime_error("the edit log cannot be read: " + error.errorString().toStdString());
    return doc.array();
}
QJsonValue number(double v) {
    if (std::isfinite(v)) return v;
    return QString(QChar(1)) + (std::isnan(v) ? "NaN" : v > 0 ? "Infinity" : "-Infinity");
}
double numberOf(const QJsonValue& v) {
    if (v.isDouble()) return v.toDouble();
    const QString s = v.toString();
    if (s == QString(QChar(1)) + "NaN") return std::nan("");
    if (s == QString(QChar(1)) + "Infinity") return HUGE_VAL;
    if (s == QString(QChar(1)) + "-Infinity") return -HUGE_VAL;
    throw std::runtime_error("an attribute is not a number");
}
QJsonObject toJson(const std::map<std::string, double>& values) {
    QJsonObject out;
    for (const auto& [k, v] : values) out[QString::fromStdString(k)] = number(v);
    return out;
}

constexpr const char* kPutObject = "INSERT INTO objects(object_id, type_code, name, wkb, circle_r, min_x, min_y, max_x, max_y) VALUES (?, ?, ?, ?, NULL, ?, ?, ?, ?)";
constexpr const char* kPutMember = "INSERT INTO object_groups(object_id, group_id) VALUES (?, ?)";
int typeCode(const Geometry& g) { return g.type == Geometry::Type::Point ? 1 : g.type == Geometry::Type::Line ? 3 : 4; }

void putObject(Query& put, Query& member, int64_t id, int64_t group, const Geometry& g, const std::optional<std::string>& name) {
    const auto b = g.bounds();
    put.reset().integer(id).integer(typeCode(g)).text(name).blob(toWkb(g)).real(b.x0).real(b.y0).real(b.x1).real(b.y1).run();
    member.reset().integer(id).integer(group).run();
}

/// The path of the store a curation database belongs to; empty when it is none.
std::string sourceOf(const std::filesystem::path& path) {
    try {
        const Database db(path);
        return metaOf(db, "cs_sidecar_version").empty() ? "" : metaOf(db, "cs_source");
    } catch (const std::exception&) {
        return "";
    }
}

}  // namespace

std::filesystem::path Sidecar::defaultPath(const std::filesystem::path& store) {
    std::string name = store.filename().string();
    if (name.ends_with(".ann.sqlite")) name.resize(name.size() - std::strlen(".ann.sqlite"));
    // as the browser version makes an id from the name
    for (char& c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && !std::strchr("_-.", c) && static_cast<unsigned char>(c) < 128) c = '-';
    return store.parent_path() / (name + kSuffix);
}

std::filesystem::path Sidecar::find(const std::filesystem::path& store) {
    const std::string source = resolved(store);
    const auto usual = defaultPath(store);
    std::error_code ec;
    if (std::filesystem::exists(usual, ec)) return usual;
    // the browser version names it after the id the store was served with
    std::vector<std::filesystem::path> others;
    for (const auto& e : std::filesystem::directory_iterator(store.parent_path(), ec))
        if (e.path().string().ends_with(kSuffix) && sourceOf(e.path()) == source) others.push_back(e.path());
    std::sort(others.begin(), others.end());
    return others.empty() ? std::filesystem::path() : others.front();
}

bool Sidecar::isOwn(const std::filesystem::path& store) {
    try {
        const Database db(store);
        return metaOf(db, kOwn) == "1" && metaOf(db, "cs_sidecar_version") == "1";
    } catch (const std::exception&) {
        return false;
    }
}

Sidecar::Sidecar(const std::filesystem::path& path, const std::filesystem::path& store, Database::Mode mode)
    : path_(path), store_(store), db_(path, mode) {
    sqlite3_busy_timeout(db_.get(), 3000);
    db_.run("PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON");
}

Sidecar::Sidecar(const std::filesystem::path& own) : Sidecar(own, {}, Database::Mode::ReadWrite) {
    if (metaOf(db_, kOwn) != "1" || metaOf(db_, "cs_sidecar_version") != "1")
        throw std::runtime_error(db_.name() + " was not made by Compass Studio");
}

void Sidecar::create(const std::filesystem::path& path, const std::string& name, const ImageInfo& image) {
    if (std::filesystem::exists(path)) throw std::runtime_error(path.filename().string() + " exists already");
    try {
        Sidecar s(path, {}, Database::Mode::Create);
        s.db_.run("PRAGMA journal_mode = WAL");
        s.transaction([&] {
            s.db_.run(kSchema), s.db_.run(kSaves);
            const auto meta = [&](const char* key, const std::string& value) {
                Query(s.db_, "INSERT OR REPLACE INTO meta(key, value) VALUES (?, ?)").text(std::string(key)).text(value).run();
            };
            meta(kOwn, "1"), meta("name", name);
            if (image.width > 0) meta("image_width", std::to_string(image.width)), meta("image_height", std::to_string(image.height));
            if (image.micronsPerPixel) meta("mpp", QString::number(*image.micronsPerPixel, 'g', 17).toStdString());
        });
    } catch (...) {
        removeDatabase(path);
        throw;
    }
}

void Sidecar::saveAs(const std::filesystem::path& path, const std::string& name, const std::filesystem::path& store,
                     const std::optional<std::filesystem::path>& edits, const std::atomic<bool>* cancel) {
    if (std::filesystem::exists(path)) throw std::runtime_error(path.filename().string() + " exists already");
    const std::filesystem::path partial = path.string() + ".partial";
    removeDatabase(partial);
    try {
        {
            create(partial, name, {});
            Sidecar s(partial);
            // nothing to protect until it is complete
            s.db_.run("PRAGMA journal_mode = OFF; PRAGMA synchronous = OFF; PRAGMA cache_size = -262144");
            Query(s.db_, "ATTACH DATABASE ? AS src").text(uriOf(store, "?mode=ro")).run();
            if (edits) Query(s.db_, "ATTACH DATABASE ? AS edits").text(uriOf(*edits, "?mode=ro")).run();
            s.transaction(cancel, [&] {
                s.db_.run("INSERT OR IGNORE INTO meta SELECT key, value FROM src.meta WHERE key NOT LIKE 'cs\\_%' ESCAPE '\\' AND key NOT LIKE 'last\\_%' ESCAPE '\\'");
                int64_t most = -1;
                for (const char* from : {"src", "edits"}) {
                    if (from[0] == 'e' && !edits) continue;
                    Query q(s.db_, (std::string("SELECT max(object_id) FROM ") + from + ".objects WHERE object_id < " + std::to_string(kNewIds)).c_str());
                    if (q.next() && !q.isNull(0)) most = std::max(most, q.integerAt(0));
                }
                std::map<int64_t, int64_t> copies;
                std::vector<int64_t> original, made;
                for (Query q(s.db_, "SELECT layer_id FROM src.layers ORDER BY layer_id"); q.next();) original.push_back(q.integerAt(0));
                if (edits) {
                    for (Query q(s.db_, "SELECT source_layer_id, layer_id FROM edits.cs_forks"); q.next();) copies[q.integerAt(0)] = q.integerAt(1);
                    for (Query q(s.db_, "SELECT layer_id FROM edits.layers WHERE layer_id NOT IN (SELECT layer_id FROM edits.cs_forks) ORDER BY layer_id"); q.next();)
                        made.push_back(q.integerAt(0));
                }
                const auto copy = [&](const char* from, int64_t layer) {
                    const int64_t to = s.copyLayer(from, layer, most + 1);
                    s.setSavePoint(to, s.bump({QJsonObject{{"op", "create_layer"}, {"layer_id", qint64(to)}}}, {}, {}));
                };
                for (const int64_t l : original) {
                    const auto it = copies.find(l);
                    if (it == copies.end()) copy("src", l);
                    else copy("edits", it->second);
                }
                for (const int64_t l : made) copy("edits", l);
            });
            if (cancel && *cancel) throw std::runtime_error("cancelled");
            s.db_.run("DETACH DATABASE src");
            if (edits) s.db_.run("DETACH DATABASE edits");
            s.db_.run("PRAGMA synchronous = FULL; PRAGMA journal_mode = WAL");
        }
        syncToDisk(partial);
        std::filesystem::rename(partial, path);
    } catch (...) {
        removeDatabase(partial);
        if (cancel && *cancel) throw std::runtime_error("cancelled");
        throw;
    }
}

Sidecar::Sidecar(const std::filesystem::path& path, const std::filesystem::path& store)
    : Sidecar(path, resolved(store), std::filesystem::exists(path) ? Database::Mode::ReadWrite : Database::Mode::Create) {
    if (!Query(db_, "SELECT 1 FROM sqlite_master").next()) {
        db_.run("PRAGMA journal_mode = WAL");
        transaction([&] {
            db_.run(kSchema), db_.run(kSaves);
            Query(db_, "INSERT OR IGNORE INTO meta(key, value) VALUES ('cs_source', ?)").text(store_.string()).run();
        });
    }
    if (metaOf(db_, "cs_sidecar_version") != "1") throw std::runtime_error(db_.name() + ": not a curation database of version 1");
    if (const auto source = metaOf(db_, "cs_source"); source != store_.string())
        throw std::runtime_error(db_.name() + " belongs to another annotation file: " + (source.empty() ? "none recorded" : source));
}

void Sidecar::transaction(const std::function<void()>& body) {
    db_.run("BEGIN IMMEDIATE");
    try {
        body();
        db_.run("COMMIT");
    } catch (...) {
        if (!sqlite3_get_autocommit(db_.get())) sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

void Sidecar::transaction(const std::atomic<bool>* cancel, const std::function<void()>& body) {
    if (!cancel) return transaction(body);
    sqlite3_progress_handler(db_.get(), 100000, [](void* c) { return int(static_cast<const std::atomic<bool>*>(c)->load()); },
                             const_cast<std::atomic<bool>*>(cancel));
    try {
        transaction(body);
    } catch (...) {
        sqlite3_progress_handler(db_.get(), 0, nullptr, nullptr);
        if (*cancel) throw std::runtime_error("cancelled");
        throw;
    }
    sqlite3_progress_handler(db_.get(), 0, nullptr, nullptr);
}

int64_t Sidecar::revision() const {
    Query q(db_, "SELECT revision FROM cs_state WHERE id = 1");
    q.next();
    return q.integerAt(0);
}

int64_t Sidecar::dataVersion() const {
    Query q(db_, "PRAGMA data_version");
    q.next();
    return q.integerAt(0);
}

std::vector<Sidecar::Entry> Sidecar::log(int64_t since) const {
    std::vector<Entry> out;
    Query q(db_, "SELECT revision, ts, client, ops, inverse FROM cs_oplog WHERE revision > ? ORDER BY revision");
    for (q.integer(since); q.next();)
        out.push_back({q.integerAt(0), q.realAt(1), QString::fromStdString(q.textAt(2)), parse(q.textAt(3)), parse(q.textAt(4))});
    return out;
}

std::optional<Sidecar::Entry> Sidecar::entry(int64_t revision) const {
    Query q(db_, "SELECT revision, ts, client, ops, inverse FROM cs_oplog WHERE revision = ?");
    if (!q.integer(revision).next()) return {};
    return Entry{q.integerAt(0), q.realAt(1), QString::fromStdString(q.textAt(2)), parse(q.textAt(3)), parse(q.textAt(4))};
}

int64_t Sidecar::allocate(const char* table, const char* column, const char* key, int64_t n) {
    Query q(db_, (std::string("SELECT max(") + column + ") FROM " + table).c_str());
    q.next();
    const int64_t used = q.isNull(0) ? -1 : q.integerAt(0);
    const int64_t floor = own() || std::strcmp(table, "objects") ? -1 : kNewIds - 1;
    const int64_t start = std::max({int64_t(std::stoll(metaOf(db_, key))), used, floor}) + 1;
    Query(db_, "UPDATE meta SET value = ? WHERE key = ?").text(std::to_string(start + n - 1)).text(std::string(key)).run();
    return start;
}

int64_t Sidecar::bump(const QJsonArray& ops, const QJsonArray& inverse, const QString& client) {
    const int64_t next = revision() + 1;
    Query(db_, "UPDATE cs_state SET revision = ? WHERE id = 1").integer(next).run();
    Query(db_, "INSERT INTO cs_oplog(revision, ts, client, ops, inverse) VALUES (?, ?, ?, ?, ?)")
        .integer(next).real(now()).text(client.isEmpty() ? std::optional<std::string>() : client.toStdString()).text(dump(ops)).text(dump(inverse)).run();
    return next;
}

void Sidecar::setSavePoint(int64_t layer, int64_t revision) {
    db_.run(kSaves);
    Query(db_, "INSERT OR REPLACE INTO cs_saves(layer_id, revision) VALUES (?, ?)").integer(layer).integer(revision).run();
}

std::string Sidecar::layerName(int64_t layer) const {
    Query q(db_, "SELECT name FROM layers WHERE layer_id = ?");
    return q.integer(layer).next() ? q.textAt(0) : std::string();
}

QJsonObject Sidecar::labelTable(const char* from, const std::string& layer) const {
    Query q(db_, (std::string("SELECT value FROM ") + from + ".meta WHERE key = ?").c_str());
    return q.text(labelTableKey(layer)).next() ? QJsonDocument::fromJson(QByteArray::fromStdString(q.textAt(0))).object() : QJsonObject();
}

/// None: removed.
void Sidecar::setLabelTable(const std::string& layer, const QJsonObject& table) {
    if (table.isEmpty()) return Query(db_, "DELETE FROM main.meta WHERE key = ?").text(labelTableKey(layer)).run();
    Query(db_, "INSERT OR REPLACE INTO main.meta(key, value) VALUES (?, ?)").text(labelTableKey(layer)).text(QJsonDocument(table).toJson(QJsonDocument::Compact).toStdString()).run();
}

int64_t Sidecar::layerOf(int64_t group) const {
    Query q(db_, "SELECT layer_id FROM groups WHERE group_id = ?");
    if (!q.integer(group).next()) throw std::runtime_error("the group does not exist any more");
    return q.integerAt(0);
}

int64_t Sidecar::groupOf(int64_t object) const {
    Query q(db_, "SELECT min(group_id) FROM object_groups WHERE object_id = ?");
    q.integer(object).next();
    if (q.isNull(0)) throw std::runtime_error("object " + std::to_string(object) + " does not exist any more");
    return q.integerAt(0);
}

Sidecar::Committed Sidecar::apply(const QJsonArray& ops, const QString& client, std::optional<int64_t> saveLayer) {
    Committed done;
    transaction([&] {
        QJsonArray inverse;
        for (const auto& op : ops) inverse.prepend(applyOne(op.toObject(), done.created));
        done.revision = bump(ops, inverse, client);
        if (saveLayer) setSavePoint(*saveLayer, done.revision);
    });
    return done;
}

void Sidecar::insertObject(int64_t id, int64_t group, const Geometry& g, const std::optional<std::string>& name, const QJsonObject& values) {
    Query put(db_, kPutObject), member(db_, kPutMember);
    putObject(put, member, id, group, g, name);
    if (!values.isEmpty()) setValues(id, values);
}

QJsonObject Sidecar::applyOne(const QJsonObject& op, std::vector<int64_t>& created) {
    const QString kind = op["op"].toString();
    // geometries are checked here, whoever made them
    const auto geometry = [&] {
        const Geometry g = fromJson(op["geometry"].toObject());
        if (const auto why = problem(g); !why.empty()) throw std::runtime_error(why);
        return g;
    };
    if (kind == "create") {
        const int64_t group = op["group_id"].toInteger();
        layerOf(group);
        const Geometry g = geometry();
        const int64_t id = op.contains("object_id") ? op["object_id"].toInteger() : allocate("objects", "object_id", "last_object_id", 1);
        insertObject(id, group, g, op["name"].isString() ? std::optional(op["name"].toString().toStdString()) : std::nullopt, op["values"].toObject());
        created.push_back(id);
        return {{"op", "delete"}, {"object_id", qint64(id)}};
    }
    const int64_t id = op["object_id"].toInteger(-1), group = groupOf(id);
    if (kind == "update_geometry") {
        const auto old = object(id);
        const Geometry g = geometry();
        const auto b = g.bounds();
        Query(db_, "UPDATE objects SET type_code = ?, wkb = ?, circle_r = NULL, min_x = ?, min_y = ?, max_x = ?, max_y = ? WHERE object_id = ?")
            .integer(typeCode(g)).blob(toWkb(g)).real(b.x0).real(b.y0).real(b.x1).real(b.y1).integer(id).run();
        return {{"op", kind}, {"object_id", qint64(id)}, {"geometry", cs::toJson(old->geometry)}};
    }
    if (kind == "update_attributes") {
        const auto values = op["values"].toObject();
        const auto had = setValues(id, values);
        QJsonObject old;
        for (const auto& k : values.keys()) {
            const auto it = had.find(k.toStdString());
            old[k] = it == had.end() ? QJsonValue() : number(it->second);
        }
        return {{"op", kind}, {"object_id", qint64(id)}, {"values", old}};
    }
    if (kind == "move") {
        const int64_t to = op["group_id"].toInteger();
        if (layerOf(to) != layerOf(group)) throw std::runtime_error("the groups are in different layers");
        Query(db_, "UPDATE object_groups SET group_id = ? WHERE object_id = ? AND group_id = ?").integer(to).integer(id).integer(group).run();
        return {{"op", kind}, {"object_id", qint64(id)}, {"group_id", qint64(group)}};
    }
    if (kind == "delete") {
        const auto old = object(id);
        Query(db_, "DELETE FROM objects WHERE object_id = ?").integer(id).run();
        return {{"op", "create"}, {"object_id", qint64(id)}, {"group_id", qint64(group)},
                {"name", old->name ? QJsonValue(QString::fromStdString(*old->name)) : QJsonValue()},
                {"geometry", cs::toJson(old->geometry)}, {"values", toJson(old->values)}};
    }
    throw std::runtime_error("unknown operation " + kind.toStdString());
}

/// Returns the values before.
std::map<std::string, double> Sidecar::setValues(int64_t id, const QJsonObject& values) {
    const auto before = object(id)->values;
    auto now = before;
    for (auto it = values.begin(); it != values.end(); ++it) {
        if (it.value().isNull()) now.erase(it.key().toStdString());
        else now[it.key().toStdString()] = numberOf(it.value());
    }
    if (now.empty()) {
        Query(db_, "DELETE FROM object_scalar_sparse WHERE object_id = ?").integer(id).run();
        return before;
    }
    std::map<uint32_t, float> byId;
    for (const auto& [name, v] : now) {
        Query(db_, "INSERT OR IGNORE INTO scalar_attributes(attr_name) VALUES (?)").text(name).run();
        Query q(db_, "SELECT attr_id FROM scalar_attributes WHERE attr_name = ?");
        q.text(name).next();
        byId[uint32_t(q.integerAt(0))] = float(v);
    }
    std::vector<uint8_t> ids, vals;
    for (const auto& [k, v] : byId) {
        const auto *a = reinterpret_cast<const uint8_t*>(&k), *b = reinterpret_cast<const uint8_t*>(&v);
        ids.insert(ids.end(), a, a + 4), vals.insert(vals.end(), b, b + 4);
    }
    Query(db_, "INSERT OR REPLACE INTO object_scalar_sparse(object_id, ids_u32, vals_f32) VALUES (?, ?, ?)").integer(id).blob(ids).blob(vals).run();
    return before;
}

std::map<int64_t, int64_t> Sidecar::forks() const {
    std::map<int64_t, int64_t> out;
    for (Query q(db_, "SELECT source_layer_id, layer_id FROM cs_forks"); q.next();) out[q.integerAt(0)] = q.integerAt(1);
    return out;
}

int64_t Sidecar::fork(int64_t storeLayer, const std::atomic<bool>* cancel) {
    int64_t layer = 0;
    const auto detach = [&] { sqlite3_exec(db_.get(), "DETACH DATABASE src", nullptr, nullptr, nullptr); };
    try {
        Query(db_, "ATTACH DATABASE ? AS src").text(uriOf(store_, "?mode=ro")).run();
        transaction(cancel, [&] {
            if (forks().contains(storeLayer)) throw std::runtime_error("the layer already has an editable copy");
            layer = copyLayer("src", storeLayer, {});
            const auto v = [&]() -> std::optional<std::string> {
                Query q(db_, "SELECT value FROM src.meta WHERE key = 'schema_version'");
                return q.next() ? std::optional(q.textAt(0)) : std::nullopt;
            }();
            Query(db_, "INSERT INTO cs_forks VALUES (?, ?, ?, ?, ?)").integer(layer).text(store_.string()).integer(storeLayer).text(v).real(now()).run();
            setSavePoint(layer, bump({QJsonObject{{"op", "fork_layer"}, {"source_layer_id", qint64(storeLayer)}, {"layer_id", qint64(layer)}}}, {}, {}));
        });
    } catch (...) {
        detach();
        throw;
    }
    detach();
    return layer;
}

int64_t Sidecar::copyLayer(const std::string& from, int64_t source, std::optional<int64_t> renumber) {
    const auto sql = [&](std::string text) {
        for (size_t at = 0; (at = text.find("src.", at)) != std::string::npos; at += from.size() + 1) text.replace(at, 3, from);
        return text;
    };
    // tables can be dropped only when no statement is left open
    const std::string original = [&] {
        Query q(db_, sql("SELECT name FROM src.layers WHERE layer_id = ?").c_str());
        if (!q.integer(source).next()) throw std::runtime_error("the layer does not exist in the annotation file");
        return q.textAt(0);
    }();
    const auto taken = [&](const std::string& name) { return Query(db_, "SELECT 1 FROM main.layers WHERE name = ?").text(name).next(); };
    std::string name = original;
    for (int i = 2; taken(name); ++i) name = original + " " + std::to_string(i);

    const int64_t layer = allocate("main.layers", "layer_id", "last_layer_id", 1);
    Query(db_, "INSERT INTO main.layers(layer_id, name) VALUES (?, ?)").integer(layer).text(name).run();
    std::vector<std::pair<int64_t, std::string>> groups;
    {
        Query g(db_, sql("SELECT group_id, name FROM src.groups WHERE layer_id = ? ORDER BY group_id").c_str());
        for (g.integer(source); g.next();) groups.emplace_back(g.integerAt(0), g.textAt(1));
    }
    setLabelTable(name, labelTable(from.c_str(), original));
    int64_t next = groups.empty() ? 0 : allocate("main.groups", "group_id", "last_group_id", int64_t(groups.size()));
    db_.run("CREATE TEMP TABLE gmap(old INTEGER PRIMARY KEY, new INTEGER)");
    for (const auto& [old, groupName] : groups) {
        Query(db_, "INSERT INTO main.groups(group_id, layer_id, name) VALUES (?, ?, ?)").integer(next).integer(layer).text(groupName).run();
        Query(db_, "INSERT INTO gmap VALUES (?, ?)").integer(old).integer(next++).run();
    }
    const std::string first = std::to_string(kNewIds), to = std::to_string(renumber.value_or(kNewIds));
    db_.run(sql("CREATE TEMP TABLE ids(id INTEGER PRIMARY KEY, new INTEGER);"
                "INSERT OR IGNORE INTO ids SELECT og.object_id, CASE WHEN og.object_id >= " + first + " THEN og.object_id - " + first + " + " + to +
                " ELSE og.object_id END FROM gmap CROSS JOIN src.object_groups og ON og.group_id = gmap.old").c_str());
    const int64_t most = [&] {
        Query q(db_, "SELECT max(new) FROM ids");
        q.next();
        return q.isNull(0) ? -1 : q.integerAt(0);
    }();
    if (most >= 0) {
        if (most >= kNewIds) throw std::runtime_error("the object ids of this layer are too large to copy it");
        const int64_t last = std::max(int64_t(std::stoll(metaOf(db_, "last_object_id"))), most);
        Query(db_, "UPDATE main.meta SET value = ? WHERE key = 'last_object_id'").text(std::to_string(last)).run();
    }
    db_.run(sql("INSERT INTO main.objects(object_id, type_code, name, wkb, circle_r, min_x, min_y, max_x, max_y)"
                " SELECT ids.new, o.type_code, o.name, o.wkb, o.circle_r, o.min_x, o.min_y, o.max_x, o.max_y"
                " FROM ids CROSS JOIN src.objects o ON o.object_id = ids.id;"
                "INSERT INTO main.object_groups(object_id, group_id) SELECT ids.new, gmap.new"
                " FROM ids CROSS JOIN src.object_groups og ON og.object_id = ids.id JOIN gmap ON gmap.old = og.group_id").c_str());
    // attributes keep their names; their ids can differ from the store's
    db_.run(sql("INSERT OR IGNORE INTO main.scalar_attributes SELECT * FROM src.scalar_attributes;"
                "INSERT OR IGNORE INTO main.scalar_attributes(attr_name) SELECT attr_name FROM src.scalar_attributes").c_str());
    bool sameIds = true;
    for (Query q(db_, sql("SELECT 1 FROM src.scalar_attributes s LEFT JOIN main.scalar_attributes m ON m.attr_id = s.attr_id"
                          " WHERE m.attr_name IS NOT s.attr_name LIMIT 1").c_str()); q.next();) sameIds = false;
    if (sameIds) {
        db_.run(sql("INSERT INTO main.object_scalar_sparse SELECT ids.new, s.ids_u32, s.vals_f32"
                    " FROM ids CROSS JOIN src.object_scalar_sparse s ON s.object_id = ids.id").c_str());
    } else {
        std::map<uint32_t, uint32_t> now;
        for (Query q(db_, sql("SELECT s.attr_id, m.attr_id FROM src.scalar_attributes s JOIN main.scalar_attributes m ON m.attr_name = s.attr_name").c_str()); q.next();)
            now[uint32_t(q.integerAt(0))] = uint32_t(q.integerAt(1));
        Query put(db_, "INSERT INTO main.object_scalar_sparse(object_id, ids_u32, vals_f32) VALUES (?, ?, ?)");
        for (Query q(db_, sql("SELECT ids.new, s.ids_u32, s.vals_f32 FROM ids CROSS JOIN src.object_scalar_sparse s ON s.object_id = ids.id").c_str()); q.next();) {
            const auto a = q.blobAt(1), b = q.blobAt(2);
            std::vector<std::pair<uint32_t, float>> values(std::min(a.size(), b.size()) / 4);
            for (size_t i = 0; i < values.size(); ++i) {
                uint32_t k;
                std::memcpy(&k, &a[i * 4], 4), std::memcpy(&values[i].second, &b[i * 4], 4);
                values[i].first = now.at(k);
            }
            std::sort(values.begin(), values.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
            std::vector<uint8_t> keys(values.size() * 4), numbers(values.size() * 4);
            for (size_t i = 0; i < values.size(); ++i) std::memcpy(&keys[i * 4], &values[i].first, 4), std::memcpy(&numbers[i * 4], &values[i].second, 4);
            put.reset().integer(q.integerAt(0)).blob(keys).blob(numbers).run();
        }
    }
    db_.run("DROP TABLE temp.gmap; DROP TABLE temp.ids");
    return layer;
}

QJsonObject Sidecar::valuesToJson(const std::map<std::string, double>& values) { return toJson(values); }

int64_t Sidecar::createLayer(const std::string& name, const std::vector<std::string>& groups) { return createLayer(name, groups, {}); }

int64_t Sidecar::createLayer(const std::string& name, const std::vector<std::string>& groups, const std::vector<NewObject>& objects,
                             const std::atomic<bool>* cancel) {
    return createLayer(name, groups, objects.size(), [&](size_t i) { return objects[i]; }, {}, {cancel, nullptr});
}

int64_t Sidecar::createLayer(const std::string& name, const std::vector<std::string>& groups, size_t count, const std::function<NewObject(size_t)>& object,
                             const QJsonObject& labels, const Progress& progress) {
    int64_t layer = 0;
    transaction(progress.cancel, [&] {
        if (Query(db_, "SELECT 1 FROM layers WHERE name = ?").text(name).next()) throw std::runtime_error("there is already a layer named " + name);
        layer = allocate("layers", "layer_id", "last_layer_id", 1);
        Query(db_, "INSERT INTO layers(layer_id, name) VALUES (?, ?)").integer(layer).text(name).run();
        int64_t next = allocate("groups", "group_id", "last_group_id", int64_t(groups.size()));
        const int64_t first = next;
        QJsonArray names;
        for (const auto& g : groups) {
            Query(db_, "INSERT INTO groups(group_id, layer_id, name) VALUES (?, ?, ?)").integer(next++).integer(layer).text(g).run();
            names.append(QString::fromStdString(g));
        }
        const int64_t id = count ? allocate("objects", "object_id", "last_object_id", int64_t(count)) : 0;
        {
            Query put(db_, kPutObject), member(db_, kPutMember);
            for (size_t i = 0; i < count; ++i) {
                const NewObject o = object(i);
                putObject(put, member, id + int64_t(i), first + int64_t(o.group), o.geometry, o.name);
                if (!o.values.empty()) setValues(id + int64_t(i), toJson(o.values));
                if (i % 1000 == 0) progress.check(), progress.show(double(i) / double(count));
            }
        }
        setLabelTable(name, labels);
        setSavePoint(layer, bump({QJsonObject{{"op", "create_layer"}, {"layer_id", qint64(layer)}, {"name", QString::fromStdString(name)}, {"groups", names}}}, {}, {}));
    });
    return layer;
}

int64_t Sidecar::createGroup(int64_t layer, const std::string& name) {
    int64_t group = 0;
    transaction([&] {
        if (Query(db_, "SELECT 1 FROM groups WHERE layer_id = ? AND name = ?").integer(layer).text(name).next())
            throw std::runtime_error("the layer already has a group named " + name);
        group = allocate("groups", "group_id", "last_group_id", 1);
        Query(db_, "INSERT INTO groups(group_id, layer_id, name) VALUES (?, ?, ?)").integer(group).integer(layer).text(name).run();
        bump({QJsonObject{{"op", "create_group"}, {"layer_id", qint64(layer)}, {"group_id", qint64(group)}, {"name", QString::fromStdString(name)}}}, {}, {});
    });
    return group;
}

void Sidecar::renameLayer(int64_t layer, const std::string& name) {
    transaction([&] {
        if (Query(db_, "SELECT 1 FROM layers WHERE name = ? AND layer_id != ?").text(name).integer(layer).next())
            throw std::runtime_error("there is already a layer named " + name);
        const std::string before = layerName(layer);
        const auto labels = labelTable("main", before);
        setLabelTable(before, {}), setLabelTable(name, labels);
        Query(db_, "UPDATE layers SET name = ? WHERE layer_id = ?").text(name).integer(layer).run();
        bump({QJsonObject{{"op", "rename_layer"}, {"layer_id", qint64(layer)}, {"name", QString::fromStdString(name)}}}, {}, {});
    });
}

void Sidecar::renameGroup(int64_t group, const std::string& name) {
    transaction([&] {
        const int64_t layer = layerOf(group);
        if (Query(db_, "SELECT 1 FROM groups WHERE layer_id = ? AND name = ? AND group_id != ?").integer(layer).text(name).integer(group).next())
            throw std::runtime_error("the layer already has a group named " + name);
        Query old(db_, "SELECT name FROM groups WHERE group_id = ?");
        old.integer(group).next();
        const std::string in = layerName(layer);
        auto labels = labelTable("main", in);
        for (const auto& key : labels.keys())
            if (auto label = labels[key].toObject(); label["name"].toString().toStdString() == old.textAt(0)) label["name"] = QString::fromStdString(name), labels[key] = label;
        setLabelTable(in, labels);
        Query(db_, "UPDATE groups SET name = ? WHERE group_id = ?").text(name).integer(group).run();
        bump({QJsonObject{{"op", "rename_group"}, {"group_id", qint64(group)}, {"name", QString::fromStdString(name)}}}, {}, {});
    });
}

void Sidecar::removeObjects(const char* groups, int64_t id) {
    // in an object's other groups, if it has any, it stays
    const std::string mine = std::string("SELECT group_id FROM groups WHERE ") + groups + " = ?1";
    db_.run("CREATE TEMP TABLE gone(id INTEGER PRIMARY KEY)");
    Query(db_, ("INSERT OR IGNORE INTO gone SELECT object_id FROM object_groups WHERE group_id IN (" + mine + ")").c_str()).integer(id).run();
    Query(db_, ("DELETE FROM object_groups WHERE group_id IN (" + mine + ")").c_str()).integer(id).run();
    db_.run("DELETE FROM objects WHERE object_id IN (SELECT id FROM gone) AND NOT EXISTS"
            " (SELECT 1 FROM object_groups og WHERE og.object_id = objects.object_id);"
            "DROP TABLE temp.gone");
}

void Sidecar::removeLayer(int64_t layer, const std::atomic<bool>* cancel) {
    transaction(cancel, [&] {
        removeObjects("layer_id", layer);
        setLabelTable(layerName(layer), {});
        Query(db_, "DELETE FROM layers WHERE layer_id = ?").integer(layer).run();
        bump({QJsonObject{{"op", "delete_layer"}, {"layer_id", qint64(layer)}}}, {}, {});
    });
}

void Sidecar::removeGroup(int64_t group, const std::atomic<bool>* cancel) {
    transaction(cancel, [&] {
        const int64_t layer = layerOf(group);
        removeObjects("group_id", group);
        Query(db_, "DELETE FROM groups WHERE group_id = ?").integer(group).run();
        // earlier edits may be on objects that are gone, so they cannot be discarded
        setSavePoint(layer, bump({QJsonObject{{"op", "delete_group"}, {"group_id", qint64(group)}}}, {}, {}));
    });
}

std::vector<Sidecar::Unsaved> Sidecar::unsavedEntries(int64_t layer) const {
    int64_t saved = 0;
    if (Query(db_, "SELECT 1 FROM sqlite_master WHERE name = 'cs_saves'").next())
        if (Query q(db_, "SELECT revision FROM cs_saves WHERE layer_id = ?"); q.integer(layer).next()) saved = q.integerAt(0);
    const auto entries = log(saved);
    std::map<int64_t, int64_t> layerOfGroup;
    for (Query q(db_, "SELECT group_id, layer_id FROM groups"); q.next();) layerOfGroup[q.integerAt(0)] = q.integerAt(1);
    // an object never changes its layer; one deleted since is known from the operation that did it
    std::map<int64_t, int64_t> layerOfObject;
    for (const auto& e : entries)
        for (const auto* list : {&e.ops, &e.inverse})
            for (const auto& v : *list)
                if (const auto op = v.toObject(); op.contains("group_id") && op.contains("object_id"))
                    layerOfObject[op["object_id"].toInteger()] = layerOfGroup[op["group_id"].toInteger()];
    const auto isMine = [&](const QJsonObject& op) {
        if (op.contains("group_id")) return layerOfGroup[op["group_id"].toInteger()] == layer;
        if (!op.contains("object_id")) return false;
        const int64_t id = op["object_id"].toInteger();
        if (!layerOfObject.contains(id)) {
            Query q(db_, "SELECT min(group_id) FROM object_groups WHERE object_id = ?");
            q.integer(id).next();
            layerOfObject[id] = q.isNull(0) ? -1 : layerOfGroup[q.integerAt(0)];
        }
        return layerOfObject[id] == layer;
    };
    std::vector<Unsaved> out;
    for (const auto& e : entries) {
        const qsizetype n = e.inverse.size();  // none for forks, new layers and save points
        QJsonArray mine;
        for (qsizetype i = 0; i < n; ++i)
            if (isMine(e.inverse[i].toObject()) || isMine(e.ops[n - 1 - i].toObject())) mine.append(e.inverse[i]);
        if (!mine.isEmpty()) out.push_back({e.revision, mine});
    }
    return out;
}

std::set<int64_t> Sidecar::unsaved(int64_t layer) const {
    std::set<int64_t> out;
    for (const auto& e : unsavedEntries(layer)) out.insert(e.revision);
    return out;
}

void Sidecar::save(int64_t layer) {
    transaction([&] { setSavePoint(layer, bump({QJsonObject{{"op", "save_layer"}, {"layer_id", qint64(layer)}}}, {}, {})); });
}

std::optional<Sidecar::Committed> Sidecar::discard(int64_t layer, const std::function<QString(const std::vector<int64_t>&)>& client,
                                                   std::vector<int64_t>* reverted) {
    const auto entries = unsavedEntries(layer);
    if (entries.empty()) return {};
    QJsonArray ops;
    std::vector<int64_t> revisions;
    for (auto e = entries.rbegin(); e != entries.rend(); ++e) {
        for (const auto& op : e->inverse) ops.append(op);
        revisions.push_back(e->revision);
    }
    if (reverted) *reverted = revisions;
    return apply(ops, client(revisions), layer);
}

}  // namespace cs
