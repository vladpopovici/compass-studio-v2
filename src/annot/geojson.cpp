#include "annot/geojson.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace cs {
namespace {

void check(const std::atomic<bool>* cancel) {
    if (cancel && *cancel) throw std::runtime_error("cancelled");
}

/// The class of a feature: newer files have "names", from the general to the specific one.
QString classOf(const QJsonObject& properties) {
    const auto c = properties["classification"];
    if (c.isString()) return c.toString();
    const auto o = c.toObject();
    if (o["name"].isString()) return o["name"].toString();
    QStringList names;
    for (const auto& n : o["names"].toArray()) names << n.toString();
    return names.join(": ");
}

std::map<std::string, double> measurementsOf(const QJsonObject& properties) {
    std::map<std::string, double> out;
    const auto put = [&](const QString& name, const QJsonValue& v) {
        if (v.isDouble() && !name.isEmpty()) out[name.toStdString()] = v.toDouble();
    };
    const auto m = properties["measurements"];
    for (const auto& v : m.toArray()) put(v.toObject()["name"].toString(), v.toObject()["value"]);
    const auto o = m.toObject();
    for (auto it = o.begin(); it != o.end(); ++it) put(it.key(), it.value());
    return out;
}

std::vector<QJsonObject> partsOf(const QJsonObject& geometry) {
    const QString type = geometry["type"].toString();
    std::vector<QJsonObject> out;
    if (type == "GeometryCollection") {
        for (const auto& g : geometry["geometries"].toArray())
            for (auto& p : partsOf(g.toObject())) out.push_back(std::move(p));
    } else if (type.startsWith("Multi")) {
        for (const auto& c : geometry["coordinates"].toArray()) out.push_back({{"type", type.mid(5)}, {"coordinates", c}});
    } else if (!type.isEmpty()) {
        out.push_back(geometry);
    }
    return out;
}

}  // namespace

int64_t writeGeoJson(const std::filesystem::path& path, const std::vector<GeoJsonExport>& what, const std::atomic<bool>* cancel) {
    const std::filesystem::path partial = path.string() + ".partial";
    QFile file(QString::fromStdString(partial.string()));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) throw std::runtime_error("cannot write " + path.filename().string() + ": " + file.errorString().toStdString());
    int64_t n = 0;
    try {
        file.write("{\"type\":\"FeatureCollection\",\"features\":[");
        for (const auto& e : what) {
            const Database db(e.store);
            std::map<uint32_t, QString> attributes;
            for (Query q(db, "SELECT attr_id, attr_name FROM scalar_attributes"); q.next();) attributes[uint32_t(q.integerAt(0))] = QString::fromStdString(q.textAt(1));
            for (const int64_t group : e.groups) {
                Query name(db, "SELECT name FROM groups WHERE group_id = ?");
                name.integer(group).next();
                QJsonObject cls{{"name", QString::fromStdString(name.textAt(0))}};
                if (const auto c = e.colors.find(group); c != e.colors.end()) cls["color"] = QJsonArray{int(c->second >> 16 & 255), int(c->second >> 8 & 255), int(c->second & 255)};
                Query q(db, "SELECT o.object_id, o.type_code, o.name, o.wkb, s.ids_u32, s.vals_f32 FROM object_groups og CROSS JOIN objects o ON o.object_id = og.object_id"
                            " LEFT JOIN object_scalar_sparse s ON s.object_id = o.object_id WHERE og.group_id = ?");
                for (q.integer(group); q.next();) {
                    const auto type = q.integerAt(1);
                    if (type != 1 && type != 3 && type != 4) continue;  // point sets and circles are not shown either
                    QJsonObject properties{{"objectType", "annotation"}, {"classification", cls}};
                    if (!q.isNull(2)) properties["name"] = QString::fromStdString(q.textAt(2));
                    const auto ids = q.blobAt(4), values = q.blobAt(5);
                    QJsonObject measurements;
                    for (size_t at = 0; at + 4 <= std::min(ids.size(), values.size()); at += 4) {
                        uint32_t k;
                        float v;
                        std::memcpy(&k, &ids[at], 4), std::memcpy(&v, &values[at], 4);
                        if (std::isfinite(v)) measurements[attributes[k]] = v;  // JSON has no other numbers
                    }
                    if (!measurements.isEmpty()) properties["measurements"] = measurements;
                    if (n) file.write(",");
                    file.write("\n");
                    file.write(QJsonDocument(QJsonObject{{"type", "Feature"}, {"geometry", toJson(fromWkb(q.blobAt(3)))}, {"properties", properties}}).toJson(QJsonDocument::Compact));
                    if (++n % 1000 == 0) check(cancel);
                }
            }
        }
        file.write("\n]}\n");
        if (!file.flush() || file.error() != QFile::NoError) throw std::runtime_error("cannot write " + path.filename().string() + ": " + file.errorString().toStdString());
        file.close();
        std::filesystem::rename(partial, path);
    } catch (...) {
        file.remove();
        throw;
    }
    return n;
}

GeoJsonImport readGeoJson(const std::filesystem::path& path, const std::atomic<bool>* cancel) {
    QFile file(QString::fromStdString(path.string()));
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (doc.isNull()) throw std::runtime_error("it is not valid JSON: " + error.errorString().toStdString());
    check(cancel);
    QJsonArray features;
    if (doc.isArray()) features = doc.array();
    else if (doc["type"].toString() == "FeatureCollection") features = doc["features"].toArray();
    else if (doc["type"].toString() == "Feature") features = {doc.object()};
    else throw std::runtime_error("it has no GeoJSON features");

    GeoJsonImport out;
    std::map<QString, size_t> groups;
    int64_t seen = 0;
    for (const auto& v : features) {
        if (++seen % 1000 == 0) check(cancel);
        const auto f = v.toObject(), properties = f["properties"].toObject();
        const auto refuse = [&](const std::string& why) {
            if (!out.refused++) out.why = why;
        };
        const auto parts = partsOf(f["geometry"].toObject());
        if (parts.empty()) refuse("it has no geometry");
        for (const auto& part : parts) {
            try {
                Geometry g = clean(fromJson(part));
                if (const auto why = problem(g); !why.empty()) throw std::runtime_error(why);
                QString name = classOf(properties);
                if (name.isEmpty()) name = "Unclassified";
                const auto [group, added] = groups.try_emplace(name, out.groups.size());
                if (added) out.groups.push_back(name.toStdString());
                const auto called = properties["name"];
                out.objects.push_back({group->second, std::move(g), called.isString() ? std::optional(called.toString().toStdString()) : std::nullopt, measurementsOf(properties)});
            } catch (const std::exception& e) {
                refuse(e.what());
            }
        }
    }
    return out;
}

}  // namespace cs
