#include "image/zarr_pyramid.h"

#include <blosc.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>

#include "image/crc32c.h"

namespace cs {
namespace {

constexpr uint64_t kMissing = ~uint64_t(0);

[[noreturn]] void fail(const std::filesystem::path& where, const std::string& what) {
    throw std::runtime_error(where.filename().string() + ": " + what);
}

QJsonObject readJson(const std::filesystem::path& path) {
    QFile f(QString::fromStdString(path.string()));
    if (!f.open(QIODevice::ReadOnly)) fail(path.parent_path(), "no readable zarr.json");
    const auto doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) fail(path.parent_path(), "zarr.json is not valid");
    return doc.object();
}

void readFully(int fd, void* to, size_t n, uint64_t offset) {
    auto* p = static_cast<uint8_t*>(to);
    while (n > 0) {
        const ssize_t got = ::pread(fd, p, n, off_t(offset));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) throw std::runtime_error("the image store ended unexpectedly");
        p += got;
        n -= size_t(got);
        offset += uint64_t(got);
    }
}

struct Shard {
    std::once_flag once;
    int fd = -1;                  // stays -1 when the shard does not exist (all background)
    std::vector<uint64_t> index;  // offset, size per inner chunk

    ~Shard() {
        if (fd >= 0) ::close(fd);
    }
};

struct Level {
    std::filesystem::path path;
    int width = 0, height = 0;
    // COMPASS clamps the inner chunk to the size of a level smaller than a tile
    int chunkWidth = 0, chunkHeight = 0;
    int shardChunkCols = 0, shardChunkRows = 0;  // inner chunks per shard
    int shardCols = 0, shardRows = 0;
    int fill = 0;
    int channels = 3;  // 1: labels, in an array of two dimensions
    bool indexAtEnd = true;
    std::string separator;
    std::unique_ptr<Shard[]> shards;

    const Shard& shard(int row, int col) const {
        Shard& s = shards[size_t(row) * shardCols + col];
        std::call_once(s.once, [&] {
            const auto file = path / ("c" + separator + std::to_string(row) + separator + std::to_string(col) +
                                      (channels == 3 ? separator + "0" : ""));
            const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                if (errno == ENOENT) return;
                fail(path, "a shard cannot be opened");
            }
            s.fd = fd;
            struct stat st{};
            const size_t entries = size_t(shardChunkRows) * shardChunkCols * 2;
            std::vector<uint8_t> raw(entries * 8 + 4);
            if (::fstat(fd, &st) != 0 || size_t(st.st_size) < raw.size()) fail(path, "a shard is too short");
            readFully(fd, raw.data(), raw.size(), indexAtEnd ? uint64_t(st.st_size) - raw.size() : 0);
            uint32_t crc;
            std::memcpy(&crc, raw.data() + entries * 8, 4);
            if (crc != crc32c(raw.data(), entries * 8)) fail(path, "a shard index is corrupt");
            s.index.resize(entries);
            std::memcpy(s.index.data(), raw.data(), entries * 8);
        });
        return s;
    }
};

Level parseLevel(const std::filesystem::path& path, ZarrPyramid::Content content) {
    const auto meta = readJson(path / "zarr.json");
    const auto unsupported = [&](const char* what) { fail(path.parent_path(), std::string("unsupported image: ") + what); };
    if (meta["zarr_format"].toInt() != 3 || meta["node_type"].toString() != "array") unsupported("not a Zarr v3 array");
    const auto shape = meta["shape"].toArray();
    const bool rgb = content == ZarrPyramid::Content::Rgb, bytes = meta["data_type"].toString() == "uint8";
    if (rgb && bytes && shape.size() == 2) fail(path.parent_path(), "this is a mask, not a slide: open the slide first, then the mask with File > Open mask");
    if (rgb && (shape.size() != 3 || shape[2].toInt() != 3 || !bytes)) unsupported("only 8-bit RGB images can be shown for now");
    if (!rgb && (shape.size() != 2 || !bytes)) fail(path.parent_path(), "not a mask (one 8-bit label per pixel)");
    const qsizetype dimensions = shape.size();
    const auto grid = meta["chunk_grid"].toObject();
    const auto keys = meta["chunk_key_encoding"].toObject();
    const auto codecs = meta["codecs"].toArray();
    if (grid["name"].toString() != "regular" || keys["name"].toString() != "default") unsupported("chunk layout");
    if (codecs.size() != 1 || codecs[0].toObject()["name"].toString() != "sharding_indexed") unsupported("not sharded");
    const auto sharding = codecs[0].toObject()["configuration"].toObject();
    const auto inner = sharding["codecs"].toArray();
    if (inner.size() != 2 || inner[0].toObject()["name"].toString() != "bytes" ||
        inner[1].toObject()["name"].toString() != "blosc")
        unsupported("compression other than Blosc");
    const auto indexCodecs = sharding["index_codecs"].toArray();
    if (indexCodecs.size() != 2 || indexCodecs[0].toObject()["name"].toString() != "bytes" ||
        indexCodecs[1].toObject()["name"].toString() != "crc32c")
        unsupported("shard index");

    const auto outerChunk = grid["configuration"].toObject()["chunk_shape"].toArray();
    const auto innerChunk = sharding["chunk_shape"].toArray();
    if (outerChunk.size() != dimensions || innerChunk.size() != dimensions) unsupported("chunk shape");
    Level l;
    l.path = path;
    l.channels = rgb ? 3 : 1;
    l.height = shape[0].toInt();
    l.width = shape[1].toInt();
    l.chunkHeight = innerChunk[0].toInt();
    l.chunkWidth = innerChunk[1].toInt();
    const int shardHeight = outerChunk[0].toInt(), shardWidth = outerChunk[1].toInt();
    if (l.width <= 0 || l.height <= 0 || l.chunkWidth <= 0 || l.chunkHeight <= 0 || (rgb && (innerChunk[2].toInt() != 3 || outerChunk[2].toInt() != 3)) ||
        shardWidth < l.chunkWidth || shardHeight < l.chunkHeight ||
        shardWidth % l.chunkWidth != 0 || shardHeight % l.chunkHeight != 0)
        unsupported("chunk shape");
    l.shardChunkCols = shardWidth / l.chunkWidth;
    l.shardChunkRows = shardHeight / l.chunkHeight;
    l.shardCols = (l.width + shardWidth - 1) / shardWidth;
    l.shardRows = (l.height + shardHeight - 1) / shardHeight;
    l.fill = meta["fill_value"].toInt();
    l.indexAtEnd = sharding["index_location"].toString("end") == "end";
    l.separator = keys["configuration"].toObject()["separator"].toString("/").toStdString();
    l.shards = std::make_unique<Shard[]>(size_t(l.shardCols) * l.shardRows);
    return l;
}

}  // namespace

struct ZarrPyramid::Impl {
    std::vector<Level> levels;
    int tile = 0;
    std::optional<double> mpp;
};

ZarrPyramid::ZarrPyramid(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ZarrPyramid::~ZarrPyramid() = default;

std::shared_ptr<const ZarrPyramid> ZarrPyramid::open(const std::filesystem::path& folder, Content content) {
    const auto attributes = readJson(folder / "zarr.json")["attributes"].toObject();
    const int count = attributes["level_count"].toInt();
    if (count <= 0) fail(folder, "not a COMPASS image (no pyramid levels)");
    auto impl = std::make_unique<Impl>();
    for (int i = 0; i < count; ++i) impl->levels.push_back(parseLevel(folder / std::to_string(i), content));
    impl->tile = std::max(impl->levels[0].chunkWidth, impl->levels[0].chunkHeight);
    const auto fits = [&](int chunk, int size) { return chunk == impl->tile || (chunk >= size && chunk < impl->tile); };
    for (const auto& l : impl->levels)
        if (!fits(l.chunkWidth, l.width) || !fits(l.chunkHeight, l.height))
            fail(folder, "unsupported image: tile size differs between levels");
    if (const double mpp = attributes["base_mpp"].toDouble(); mpp > 0) impl->mpp = mpp;
    return std::shared_ptr<const ZarrPyramid>(new ZarrPyramid(std::move(impl)));
}

int ZarrPyramid::width() const { return impl_->levels[0].width; }
int ZarrPyramid::height() const { return impl_->levels[0].height; }
int ZarrPyramid::levels() const { return int(impl_->levels.size()); }
int ZarrPyramid::tileSize() const { return impl_->tile; }
int ZarrPyramid::levelWidth(int level) const { return impl_->levels[level].width; }
int ZarrPyramid::levelHeight(int level) const { return impl_->levels[level].height; }
int ZarrPyramid::columns(int level) const { return (levelWidth(level) + tileSize() - 1) / tileSize(); }
int ZarrPyramid::rows(int level) const { return (levelHeight(level) + tileSize() - 1) / tileSize(); }
std::optional<double> ZarrPyramid::micronsPerPixel() const { return impl_->mpp; }

Tile ZarrPyramid::readTile(const TileKey& key) const {
    const Level& l = impl_->levels.at(key.level);
    if (key.col < 0 || key.row < 0 || key.col >= columns(key.level) || key.row >= rows(key.level))
        throw std::out_of_range("tile outside the image");
    Tile tile;
    tile.width = std::min(l.chunkWidth, l.width - key.col * l.chunkWidth);
    tile.height = std::min(l.chunkHeight, l.height - key.row * l.chunkHeight);
    const bool labels = l.channels == 1;
    const size_t pixels = size_t(tile.width) * tile.height;
    if (!labels) tile.pixels.assign(pixels, 0xff000000u | uint32_t(l.fill) * 0x010101u);
    else if (l.fill) tile.labels.assign(pixels, uint8_t(l.fill));

    const Shard& s = l.shard(key.row / l.shardChunkRows, key.col / l.shardChunkCols);
    if (s.fd < 0) return tile;
    const size_t at = (size_t(key.row % l.shardChunkRows) * l.shardChunkCols + key.col % l.shardChunkCols) * 2;
    const uint64_t offset = s.index[at], size = s.index[at + 1];
    if (offset == kMissing) return tile;

    thread_local std::vector<uint8_t> packed, raw;
    const size_t expected = size_t(l.chunkWidth) * l.chunkHeight * l.channels;
    if (size > expected + BLOSC_MAX_OVERHEAD) throw std::runtime_error("an image tile is corrupt");
    packed.resize(size);
    raw.resize(expected);
    readFully(s.fd, packed.data(), size, offset);
    size_t unpacked = 0;
    if (blosc_cbuffer_validate(packed.data(), size, &unpacked) != 0 || unpacked != expected ||
        blosc_decompress_ctx(packed.data(), raw.data(), expected, 1) != int(expected))
        throw std::runtime_error("an image tile is corrupt");
    if (labels) {
        tile.labels.resize(pixels);
        for (int y = 0; y < tile.height; ++y) std::memcpy(&tile.labels[size_t(y) * tile.width], &raw[size_t(y) * l.chunkWidth], size_t(tile.width));
        if (std::all_of(tile.labels.begin(), tile.labels.end(), [](uint8_t v) { return v == 0; })) tile.labels = {};
        return tile;
    }
    for (int y = 0; y < tile.height; ++y) {
        const uint8_t* from = &raw[size_t(y) * l.chunkWidth * 3];
        uint32_t* to = &tile.pixels[size_t(y) * tile.width];
        for (int x = 0; x < tile.width; ++x, from += 3)
            to[x] = 0xff000000u | uint32_t(from[0]) << 16 | uint32_t(from[1]) << 8 | from[2];
    }
    return tile;
}

}  // namespace cs
