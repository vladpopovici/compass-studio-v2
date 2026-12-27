#include "annot/sidecar.h"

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

double now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

std::string resolved(const std::filesystem::path& p) { return std::filesystem::weakly_canonical(p).string(); }

std::string metaOf(const Database& db, const char* key) {
    Query q(db, "SELECT value FROM meta WHERE key = ?");
    return q.text(std::string(key)).next() ? q.textAt(0) : std::string();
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

Sidecar::Sidecar(const std::filesystem::path& path, const std::filesystem::path& store)
    : path_(path), store_(resolved(store)),
      db_(path, std::filesystem::exists(path) ? Database::Mode::ReadWrite : Database::Mode::Create) {
    sqlite3_busy_timeout(db_.get(), 3000);
    db_.run("PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON");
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
    const int64_t floor = std::strcmp(table, "objects") ? -1 : kNewIds - 1;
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

QJsonObject Sidecar::applyOne(const QJsonObject& op, std::vector<int64_t>& created) {
    const QString kind = op["op"].toString();
    // geometries are checked here, whoever made them
    const auto geometry = [&] {
        const Geometry g = fromJson(op["geometry"].toObject());
        if (const auto why = problem(g); !why.empty()) throw std::runtime_error(why);
        return g;
    };
    const auto typeCode = [](const Geometry& g) { return g.type == Geometry::Type::Point ? 1 : g.type == Geometry::Type::Line ? 3 : 4; };

    if (kind == "create") {
        const int64_t group = op["group_id"].toInteger();
        layerOf(group);
        const Geometry g = geometry();
        const auto b = g.bounds();
        const int64_t id = op.contains("object_id") ? op["object_id"].toInteger() : allocate("objects", "object_id", "last_object_id", 1);
        const auto name = op["name"].isString() ? std::optional(op["name"].toString().toStdString()) : std::nullopt;
        Query(db_, "INSERT INTO objects(object_id, type_code, name, wkb, circle_r, min_x, min_y, max_x, max_y) VALUES (?, ?, ?, ?, NULL, ?, ?, ?, ?)")
            .integer(id).integer(typeCode(g)).text(name).blob(toWkb(g)).real(b.x0).real(b.y0).real(b.x1).real(b.y1).run();
        Query(db_, "INSERT INTO object_groups(object_id, group_id) VALUES (?, ?)").integer(id).integer(group).run();
        if (const auto values = op["values"].toObject(); !values.isEmpty()) setValues(id, values);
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
    if (cancel)
        sqlite3_progress_handler(db_.get(), 100000, [](void* c) { return int(static_cast<const std::atomic<bool>*>(c)->load()); },
                                 const_cast<std::atomic<bool>*>(cancel));
    const auto finish = [&] {
        sqlite3_progress_handler(db_.get(), 0, nullptr, nullptr);
        sqlite3_exec(db_.get(), "DETACH DATABASE src", nullptr, nullptr, nullptr);
    };
    try {
        Query(db_, "ATTACH DATABASE ? AS src").text(uriOf(store_, "?mode=ro")).run();
        transaction([&] {
            // tables can be dropped only when no statement is left open
            const std::string original = [&] {
                Query q(db_, "SELECT name FROM src.layers WHERE layer_id = ?");
                if (!q.integer(storeLayer).next()) throw std::runtime_error("the layer does not exist in the annotation file");
                return q.textAt(0);
            }();
            if (forks().contains(storeLayer)) throw std::runtime_error("the layer already has an editable copy");
            const auto taken = [&](const std::string& name) { return Query(db_, "SELECT 1 FROM layers WHERE name = ?").text(name).next(); };
            std::string name = original;
            for (int i = 2; taken(name); ++i) name = original + " " + std::to_string(i);

            layer = allocate("layers", "layer_id", "last_layer_id", 1);
            Query(db_, "INSERT INTO layers(layer_id, name) VALUES (?, ?)").integer(layer).text(name).run();
            std::vector<std::pair<int64_t, std::string>> groups;
            Query g(db_, "SELECT group_id, name FROM src.groups WHERE layer_id = ? ORDER BY group_id");
            for (g.integer(storeLayer); g.next();) groups.emplace_back(g.integerAt(0), g.textAt(1));
            int64_t next = groups.empty() ? 0 : allocate("groups", "group_id", "last_group_id", int64_t(groups.size()));
            db_.run("CREATE TEMP TABLE gmap(old INTEGER PRIMARY KEY, new INTEGER)");
            for (const auto& [old, groupName] : groups) {
                Query(db_, "INSERT INTO groups(group_id, layer_id, name) VALUES (?, ?, ?)").integer(next).integer(layer).text(groupName).run();
                Query(db_, "INSERT INTO gmap VALUES (?, ?)").integer(old).integer(next++).run();
            }
            db_.run("CREATE TEMP TABLE ids(id INTEGER PRIMARY KEY);"
                    "INSERT OR IGNORE INTO ids SELECT og.object_id FROM gmap CROSS JOIN src.object_groups og ON og.group_id = gmap.old");
            const int64_t most = [&] {
                Query q(db_, "SELECT max(id) FROM ids");
                q.next();
                return q.isNull(0) ? -1 : q.integerAt(0);
            }();
            if (most >= 0) {
                if (most >= kNewIds) throw std::runtime_error("the object ids of this layer are too large to copy it");
                const int64_t last = std::max(int64_t(std::stoll(metaOf(db_, "last_object_id"))), most);
                Query(db_, "UPDATE meta SET value = ? WHERE key = 'last_object_id'").text(std::to_string(last)).run();
            }
            db_.run("INSERT INTO objects(object_id, type_code, name, wkb, circle_r, min_x, min_y, max_x, max_y)"
                    " SELECT o.object_id, o.type_code, o.name, o.wkb, o.circle_r, o.min_x, o.min_y, o.max_x, o.max_y"
                    " FROM ids CROSS JOIN src.objects o ON o.object_id = ids.id;"
                    "INSERT INTO object_groups(object_id, group_id) SELECT og.object_id, gmap.new"
                    " FROM ids CROSS JOIN src.object_groups og ON og.object_id = ids.id JOIN gmap ON gmap.old = og.group_id");
            // attributes keep their names; their ids can differ from the store's
            db_.run("INSERT OR IGNORE INTO scalar_attributes SELECT * FROM src.scalar_attributes");
            bool sameIds = true;
            for (Query q(db_, "SELECT 1 FROM src.scalar_attributes s LEFT JOIN scalar_attributes m ON m.attr_id = s.attr_id"
                              " WHERE m.attr_name IS NOT s.attr_name LIMIT 1"); q.next();) sameIds = false;
            if (sameIds) {
                db_.run("INSERT INTO object_scalar_sparse SELECT s.* FROM ids CROSS JOIN src.object_scalar_sparse s ON s.object_id = ids.id");
            } else {
                std::map<uint32_t, std::string> names;
                for (Query q(db_, "SELECT attr_id, attr_name FROM src.scalar_attributes"); q.next();) names[uint32_t(q.integerAt(0))] = q.textAt(1);
                for (Query q(db_, "SELECT s.object_id, s.ids_u32, s.vals_f32 FROM ids CROSS JOIN src.object_scalar_sparse s ON s.object_id = ids.id"); q.next();) {
                    const auto a = q.blobAt(1), b = q.blobAt(2);
                    std::map<std::string, double> values;
                    for (size_t at = 0; at + 4 <= std::min(a.size(), b.size()); at += 4) {
                        uint32_t k;
                        float v;
                        std::memcpy(&k, &a[at], 4), std::memcpy(&v, &b[at], 4);
                        values[names[k]] = v;
                    }
                    setValues(q.integerAt(0), toJson(values));
                }
            }
            const auto v = [&]() -> std::optional<std::string> {
                Query q(db_, "SELECT value FROM src.meta WHERE key = 'schema_version'");
                return q.next() ? std::optional(q.textAt(0)) : std::nullopt;
            }();
            Query(db_, "INSERT INTO cs_forks VALUES (?, ?, ?, ?, ?)").integer(layer).text(store_.string()).integer(storeLayer).text(v).real(now()).run();
            db_.run("DROP TABLE temp.gmap; DROP TABLE temp.ids");
            setSavePoint(layer, bump({QJsonObject{{"op", "fork_layer"}, {"source_layer_id", qint64(storeLayer)}, {"layer_id", qint64(layer)}}}, {}, {}));
        });
    } catch (...) {
        finish();
        if (cancel && *cancel) throw std::runtime_error("cancelled");
        throw;
    }
    finish();
    return layer;
}

int64_t Sidecar::createLayer(const std::string& name, const std::vector<std::string>& groups) {
    int64_t layer = 0;
    transaction([&] {
        if (Query(db_, "SELECT 1 FROM layers WHERE name = ?").text(name).next()) throw std::runtime_error("there is already a layer named " + name);
        layer = allocate("layers", "layer_id", "last_layer_id", 1);
        Query(db_, "INSERT INTO layers(layer_id, name) VALUES (?, ?)").integer(layer).text(name).run();
        int64_t next = allocate("groups", "group_id", "last_group_id", int64_t(groups.size()));
        QJsonArray names;
        for (const auto& g : groups) {
            Query(db_, "INSERT INTO groups(group_id, layer_id, name) VALUES (?, ?, ?)").integer(next++).integer(layer).text(g).run();
            names.append(QString::fromStdString(g));
        }
        setSavePoint(layer, bump({QJsonObject{{"op", "create_layer"}, {"layer_id", qint64(layer)}, {"name", QString::fromStdString(name)}, {"groups", names}}}, {}, {}));
    });
    return layer;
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
