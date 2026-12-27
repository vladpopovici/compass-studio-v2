#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "annot/annotation_store.h"
#include "annot/database.h"

namespace cs {

/// The curation database of a COMPASS store ("<store>.curation.sqlite"): editable
/// copies of its layers and new layers. The store itself is never written.
///
/// The file is the one of the browser version (its decision D8, sidecar version 1):
/// the COMPASS schema plus cs_* tables with a revision counter, a log of all
/// operations with their inverses, where copies came from, and save points. Both
/// programs can have it open at the same time.
///
/// Operations are JSON objects as in that log:
///   create {group_id, geometry, object_id?, name?, values?}, delete {object_id},
///   update_geometry {object_id, geometry}, move {object_id, group_id},
///   update_attributes {object_id, values: {name: number | null}}
/// Not thread-safe, but it may be used from one thread after another.
class Sidecar {
public:
    static constexpr int64_t kNewIds = int64_t(1) << 40;  // objects made here; copies keep their ids

    /// The curation database that belongs to `store`, in the same folder; empty if none.
    static std::filesystem::path find(const std::filesystem::path& store);
    /// Where it is created.
    static std::filesystem::path defaultPath(const std::filesystem::path& store);

    /// Opens it, or creates it. Throws when it belongs to another store.
    Sidecar(const std::filesystem::path& path, const std::filesystem::path& store);

    const std::filesystem::path& path() const { return path_; }
    int64_t revision() const;
    /// Changes when another connection commits.
    int64_t dataVersion() const;

    struct Entry {
        int64_t revision;
        double time;  // seconds since 1970
        QString client;
        QJsonArray ops, inverse;  // the inverse of ops[i] is inverse[n - 1 - i]
    };
    std::vector<Entry> log(int64_t since) const;
    std::optional<Entry> entry(int64_t revision) const;

    struct Committed {
        int64_t revision = 0;
        std::vector<int64_t> created;
    };
    /// Applies all operations or, throwing, none. `saveLayer` makes the result its save point.
    Committed apply(const QJsonArray& ops, const QString& client, std::optional<int64_t> saveLayer = {});

    /// Copies a layer of the store; takes about 10 s per million objects. Returns the
    /// new layer; throws when `cancel` becomes true.
    int64_t fork(int64_t storeLayer, const std::atomic<bool>* cancel = nullptr);
    std::map<int64_t, int64_t> forks() const;  // store layer -> copy
    int64_t createLayer(const std::string& name, const std::vector<std::string>& groups);

    /// Revisions that changed the layer after its save point.
    std::set<int64_t> unsaved(int64_t layer) const;
    void save(int64_t layer);
    /// Back to the save point, as one operation batch. `client` makes the label from the
    /// revisions reverted, newest first.
    std::optional<Committed> discard(int64_t layer, const std::function<QString(const std::vector<int64_t>&)>& client,
                                     std::vector<int64_t>* reverted);

    std::optional<ObjectInfo> object(int64_t id) const { return readObject(db_, id); }

private:
    struct Unsaved {
        int64_t revision;
        QJsonArray inverse;  // of the operations on the layer
    };
    std::vector<Unsaved> unsavedEntries(int64_t layer) const;
    QJsonObject applyOne(const QJsonObject& op, std::vector<int64_t>& created);
    std::map<std::string, double> setValues(int64_t object, const QJsonObject& values);
    int64_t allocate(const char* table, const char* column, const char* key, int64_t n);
    int64_t bump(const QJsonArray& ops, const QJsonArray& inverse, const QString& client);
    void setSavePoint(int64_t layer, int64_t revision);
    int64_t groupOf(int64_t object) const;
    int64_t layerOf(int64_t group) const;
    void transaction(const std::function<void()>& body);

    std::filesystem::path path_, store_;
    Database db_;
};

}  // namespace cs
