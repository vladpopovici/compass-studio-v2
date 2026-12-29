#include "image/label_map.h"

#include <blosc.h>

#include <QColor>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <set>
#include <stdexcept>

#include "core/parallel.h"
#include "image/crc32c.h"

namespace cs {
namespace {

constexpr int kTile = 512, kShardTiles = 8;  // as COMPASS writes them

QJsonObject attributesOf(const std::filesystem::path& folder) {
    QFile f(QString::fromStdString((folder / "zarr.json").string()));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll())["attributes"].toObject();
}

void writeFile(const std::filesystem::path& path, const char* data, size_t size) {
    QFile f(QString::fromStdString(path.string()));
    if (!f.open(QIODevice::WriteOnly) || f.write(data, qint64(size)) != qint64(size) || !f.flush())
        throw std::runtime_error("cannot write the mask: " + f.errorString().toStdString());
}
void writeJson(const std::filesystem::path& path, const QJsonObject& o) {
    const auto text = QJsonDocument(o).toJson();
    writeFile(path, text.constData(), size_t(text.size()));
}

QJsonObject named(const char* name, const QJsonObject& configuration = {}) {
    QJsonObject o{{"name", name}};
    if (!configuration.isEmpty()) o["configuration"] = configuration;
    return o;
}

/// Compresses the tiles of one shard and writes it; nothing when it is all background.
void writeShard(const std::filesystem::path& level, int row, int col, const std::vector<uint8_t>& labels, int w, int h, int tileW, int tileH) {
    constexpr size_t kTiles = size_t(kShardTiles) * kShardTiles;
    std::vector<uint64_t> index(2 * kTiles, ~uint64_t(0));
    std::vector<uint8_t> out, tile(size_t(tileW) * tileH), packed(tile.size() + BLOSC_MAX_OVERHEAD);
    for (int r = 0; r * tileH < h; ++r)
        for (int c = 0; c * tileW < w; ++c) {
            const int tw = std::min(tileW, w - c * tileW), th = std::min(tileH, h - r * tileH);
            std::fill(tile.begin(), tile.end(), uint8_t(0));
            for (int y = 0; y < th; ++y) std::memcpy(&tile[size_t(y) * tileW], &labels[size_t(r * tileH + y) * w + size_t(c) * tileW], size_t(tw));
            if (std::all_of(tile.begin(), tile.end(), [](uint8_t v) { return v == 0; })) continue;
            const int n = blosc_compress_ctx(5, BLOSC_BITSHUFFLE, 1, tile.size(), tile.data(), packed.data(), packed.size(), "zstd", 0, 1);
            if (n <= 0) throw std::runtime_error("a tile of the mask could not be compressed");
            const size_t at = 2 * (size_t(r) * kShardTiles + c);
            index[at] = out.size(), index[at + 1] = uint64_t(n);
            out.insert(out.end(), packed.begin(), packed.begin() + n);
        }
    if (out.empty()) return;
    const auto* bytes = reinterpret_cast<const uint8_t*>(index.data());
    const uint32_t check = crc32c(bytes, index.size() * 8);
    out.insert(out.end(), bytes, bytes + index.size() * 8);
    const auto* sum = reinterpret_cast<const uint8_t*>(&check);
    out.insert(out.end(), sum, sum + 4);
    const auto folder = level / "c" / std::to_string(row);
    std::filesystem::create_directories(folder);
    writeFile(folder / std::to_string(col), reinterpret_cast<const char*>(out.data()), out.size());
}

/// Which pixel of the level above each pixel of a level is.
std::vector<int> pixelsAbove(int size, int above) {
    const int step = std::max(1, int(std::nearbyint(double(above) / size)));
    const bool whole = std::abs(above - step * size) <= step;  // up to rounding
    std::vector<int> out(static_cast<size_t>(size));
    for (int i = 0; i < size; ++i) out[size_t(i)] = std::min(whole ? i * step : int(int64_t(i) * above / size), above - 1);
    return out;
}

}  // namespace

uint32_t LabelMap::defaultColor(int label) {
    const double hue = std::fmod(label * 0.618034, 1.0);
    // colorsys.hsv_to_rgb of Python
    const double s = label % 2 ? 0.75 : 0.55, v = 0.9;
    const int i = int(hue * 6);
    const double f = hue * 6 - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    const double rgb[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    uint32_t out = 0xff;
    for (const double c : rgb[i % 6]) out = out << 8 | uint32_t(std::nearbyint(255 * c));
    return out;
}

Label LabelMap::label(int value) const {
    const auto it = labels_.find(value);
    return it != labels_.end() ? it->second : Label{"label " + std::to_string(value), defaultColor(value)};
}

std::vector<std::filesystem::path> LabelMap::of(const std::filesystem::path& image, const std::filesystem::path& folder) {
    const std::string start = image.stem().string() + ".", end = kSuffix;
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(folder, ec)) {
        const std::string name = e.path().filename().string();
        if (name.size() > start.size() + end.size() && name.starts_with(start) && name.ends_with(end)) out.push_back(e.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::shared_ptr<const LabelMap> LabelMap::open(const std::filesystem::path& folder) {
    std::shared_ptr<LabelMap> map(new LabelMap);
    map->path_ = folder;
    map->pyramid_ = ZarrPyramid::open(folder, ZarrPyramid::Content::Labels);
    const auto fail = [&](const std::string& what) { throw std::runtime_error(folder.filename().string() + ": " + what); };
    const auto record = attributesOf(folder)["label_map"].toObject();
    if (record["version"].toInt(1) > 1) fail("made by a newer version of COMPASS");
    const auto table = record["labels"].toObject();
    for (auto it = table.begin(); it != table.end(); ++it) {
        const int value = it.key().toInt();
        if (value < 1 || value > 255) fail("label " + it.key().toStdString() + " is not in 1 to 255");
        const QColor color(it.value().toObject()["color"].toString());
        const QString name = it.value().toObject()["name"].toString();
        map->labels_[value] = {name.isEmpty() ? "label " + std::to_string(value) : name.toStdString(), color.isValid() ? color.rgb() : defaultColor(value)};
    }
    if (map->labels_.empty()) {
        const auto& p = *map->pyramid_;
        int level = 0;
        while (level + 1 < p.levels() && int64_t(p.levelWidth(level)) * p.levelHeight(level) > (int64_t(1) << 24)) ++level;
        std::array<bool, 256> seen{};
        for (int r = 0; r < p.rows(level); ++r)
            for (int c = 0; c < p.columns(level); ++c)
                for (const uint8_t v : p.readTile({level, c, r}).labels) seen[v] = true;
        for (int v = 1; v < 256; ++v)
            if (seen[size_t(v)]) map->labels_[v] = map->label(v);
    }
    return map;
}

void writeLabelMap(const std::filesystem::path& path, const std::filesystem::path& slide,
                   const std::function<void(int, int, int, int, uint8_t*)>& draw, const LabelTable& labels,
                   const std::map<std::string, std::string>& source, const Progress& progress) {
    if (std::filesystem::exists(path)) throw std::runtime_error(path.filename().string() + " exists already");
    const auto image = ZarrPyramid::open(slide);
    const auto about = attributesOf(slide), base = attributesOf(slide / "0");
    const double mpp = image->micronsPerPixel().value_or(1), mppX = base["mpp_x"].toDouble(mpp), mppY = base["mpp_y"].toDouble(mpp);
    const double step = about["base_mag_step"].toDouble(2), power = about["base_objective_power"].toDouble(10 / mpp);

    const std::filesystem::path partial = path.parent_path() / ("." + path.filename().string() + ".partial");
    std::filesystem::remove_all(partial);
    try {
        std::filesystem::create_directories(partial);
        double all = 0, done = 0;  // pixels
        for (int l = 0; l < image->levels(); ++l) all += double(image->levelWidth(l)) * image->levelHeight(l);
        for (int l = 0; l < image->levels(); ++l) {
            const int width = image->levelWidth(l), height = image->levelHeight(l);
            const int tileW = std::min(kTile, width), tileH = std::min(kTile, height), shardW = tileW * kShardTiles, shardH = tileH * kShardTiles;
            const auto folder = partial / std::to_string(l);
            std::filesystem::create_directories(folder);
            const double down = std::pow(step, l);
            writeJson(folder / "zarr.json",
                      {{"zarr_format", 3}, {"node_type", "array"}, {"shape", QJsonArray{height, width}}, {"data_type", "uint8"}, {"fill_value", 0},
                       {"chunk_grid", named("regular", {{"chunk_shape", QJsonArray{shardH, shardW}}})},
                       {"chunk_key_encoding", named("default", {{"separator", "/"}})},
                       {"codecs", QJsonArray{named("sharding_indexed",
                                                   {{"chunk_shape", QJsonArray{tileH, tileW}},
                                                    {"codecs", QJsonArray{named("bytes"), named("blosc", {{"typesize", 1}, {"cname", "zstd"}, {"clevel", 5}, {"shuffle", "bitshuffle"}, {"blocksize", 0}})}},
                                                    {"index_codecs", QJsonArray{named("bytes", {{"endian", "little"}}), named("crc32c")}},
                                                    {"index_location", "end"}})}},
                       {"attributes", QJsonObject{{"mpp_x", mppX * down}, {"mpp_y", mppY * down}, {"objective_power", power / down}, {"scale_factor", down}}},
                       {"storage_transformers", QJsonArray{}}});
            // a level is made from the one before, which is complete
            std::shared_ptr<const ZarrPyramid> above;
            std::vector<int> colsAbove, rowsAbove;
            if (l) {
                writeJson(partial / "zarr.json", {{"zarr_format", 3}, {"node_type", "group"}, {"attributes", QJsonObject{{"level_count", l}}}});
                above = ZarrPyramid::open(partial, ZarrPyramid::Content::Labels);
                colsAbove = pixelsAbove(width, image->levelWidth(l - 1)), rowsAbove = pixelsAbove(height, image->levelHeight(l - 1));
            }
            const int cols = (width + shardW - 1) / shardW, rows = (height + shardH - 1) / shardH;
            std::atomic<int64_t> pixels = 0;
            parallelTasks(cols * rows, [&](int i) {
                progress.check();
                const int col = i % cols, row = i / cols, x0 = col * shardW, y0 = row * shardH;
                const int w = std::min(shardW, width - x0), h = std::min(shardH, height - y0);
                std::vector<uint8_t> block(size_t(w) * h, 0);
                if (!l) {
                    draw(x0, y0, w, h, block.data());
                } else {
                    const int size = above->tileSize();
                    const int c0 = colsAbove[size_t(x0)] / size, c1 = colsAbove[size_t(x0 + w - 1)] / size;
                    const int r0 = rowsAbove[size_t(y0)] / size, r1 = rowsAbove[size_t(y0 + h - 1)] / size;
                    for (int r = r0; r <= r1; ++r)
                        for (int c = c0; c <= c1; ++c) {
                            const Tile t = above->readTile({l - 1, c, r});
                            if (t.labels.empty()) continue;
                            const auto from = [&](const std::vector<int>& v, int start, int n, int tile) {
                                return int(std::lower_bound(v.begin() + start, v.begin() + start + n, tile * size) - v.begin());
                            };
                            const int xa = from(colsAbove, x0, w, c), xb = from(colsAbove, x0, w, c + 1);
                            const int ya = from(rowsAbove, y0, h, r), yb = from(rowsAbove, y0, h, r + 1);
                            for (int y = ya; y < yb; ++y) {
                                const uint8_t* line = &t.labels[size_t(rowsAbove[size_t(y)] - r * size) * t.width];
                                uint8_t* to = &block[size_t(y - y0) * w];
                                for (int x = xa; x < xb; ++x) to[x - x0] = line[colsAbove[size_t(x)] - c * size];
                            }
                        }
                }
                writeShard(folder, row, col, block, w, h, tileW, tileH);
                progress.show((done + double(pixels += int64_t(w) * h)) / all);
            });
            done += double(width) * height;
        }
        QJsonObject table, from;
        for (const auto& [value, label] : labels)
            table[QString::number(value)] = QJsonObject{{"name", QString::fromStdString(label.name)}, {"color", QColor::fromRgb(label.color).name()}};
        for (const auto& [k, v] : source) from[QString::fromStdString(k)] = QString::fromStdString(v);
        writeJson(partial / "zarr.json",
                  {{"zarr_format", 3}, {"node_type", "group"},
                   {"attributes", QJsonObject{{"compass_version", 2}, {"level_count", image->levels()}, {"base_mpp", 0.5 * (mppX + mppY)}, {"base_mag_step", step},
                                              {"base_objective_power", power}, {"channel_names", QJsonArray{"label"}}, {"dimension_names", QJsonArray{"y", "x"}},
                                              {"label_map", QJsonObject{{"version", 1}, {"labels", table}, {"source", from}}}}}});
        progress.check();
        if (std::filesystem::exists(path)) throw std::runtime_error(path.filename().string() + " exists already");
        std::filesystem::rename(partial, path);
    } catch (...) {
        std::error_code ec;
        std::filesystem::remove_all(partial, ec);
        throw;
    }
}

}  // namespace cs
