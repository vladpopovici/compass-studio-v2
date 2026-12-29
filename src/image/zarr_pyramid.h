#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace cs {

struct TileKey {
    int level = 0, col = 0, row = 0;
    bool operator==(const TileKey&) const = default;
};

struct TileKeyHash {
    size_t operator()(const TileKey& k) const {
        return (size_t(k.level) << 56) ^ (size_t(uint32_t(k.row)) << 28) ^ size_t(uint32_t(k.col));
    }
};

/// Decoded pixels: 0xffRRGGBB of an image, or the labels of a mask. A tile of a mask that
/// is all background has neither.
struct Tile {
    int width = 0, height = 0;
    std::vector<uint32_t> pixels;
    std::vector<uint8_t> labels;

    bool blank() const { return pixels.empty() && labels.empty(); }
    size_t bytes() const { return sizeof(Tile) + pixels.size() * 4 + labels.size(); }
};

/// A COMPASS image or mask: a plain folder with one sharded Zarr v3 array per pyramid
/// level. Level l is downsampled by 2^l. A tile is one inner chunk, cropped at the image's
/// right and bottom edges. Reading is thread-safe; nothing is ever written.
///
/// This version reads 8-bit RGB images and 8-bit masks (LabelMap has their names and
/// colours). Multichannel images are refused.
class ZarrPyramid {
public:
    enum class Content { Rgb, Labels };
    /// Throws std::runtime_error with a message for the user.
    static std::shared_ptr<const ZarrPyramid> open(const std::filesystem::path& folder, Content content = Content::Rgb);
    ~ZarrPyramid();

    int width() const;
    int height() const;
    int levels() const;
    int tileSize() const;
    int levelWidth(int level) const;
    int levelHeight(int level) const;
    int columns(int level) const;
    int rows(int level) const;
    std::optional<double> micronsPerPixel() const;

    Tile readTile(const TileKey& key) const;

private:
    struct Impl;
    explicit ZarrPyramid(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace cs
