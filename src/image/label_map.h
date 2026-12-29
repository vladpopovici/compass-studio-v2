#pragma once
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/progress.h"
#include "image/zarr_pyramid.h"

namespace cs {

/// A label of a mask, 1 to 255. 0 is the background.
struct Label {
    std::string name;
    uint32_t color = 0;  // 0xffRRGGBB
    bool operator==(const Label&) const = default;
};
using LabelTable = std::map<int, Label>;

/// Colour per label as drawn, 0xffRRGGBB; 0: not shown.
using MaskColors = std::array<uint32_t, 256>;

/// A mask, which COMPASS calls an object map: a pyramid of the shape of its slide with one
/// label per pixel, and names and colours for the labels. The format is that of COMPASS
/// (docs/maps.md there): "<slide>.<name>.map.zarr" beside the slide.
class LabelMap {
public:
    static constexpr const char* kSuffix = ".map.zarr";

    /// Throws std::runtime_error with a message for the user.
    static std::shared_ptr<const LabelMap> open(const std::filesystem::path& folder);
    /// The masks beside a slide, or in another folder, sorted by name.
    static std::vector<std::filesystem::path> of(const std::filesystem::path& image, const std::filesystem::path& folder);
    static bool isName(const std::filesystem::path& path) { return path.filename().string().ends_with(kSuffix); }
    /// The colour COMPASS gives a label that has none.
    static uint32_t defaultColor(int label);

    const std::filesystem::path& path() const { return path_; }
    const std::shared_ptr<const ZarrPyramid>& pyramid() const { return pyramid_; }
    /// Of a mask without names: those found in a reduced level, as "label 1" and so on.
    const LabelTable& labels() const { return labels_; }
    /// Also of a label that is not in the table.
    Label label(int value) const;

private:
    LabelMap() = default;
    std::filesystem::path path_;
    std::shared_ptr<const ZarrPyramid> pyramid_;
    LabelTable labels_;
};

/// Writes a new mask with the levels of `slide`, an image folder. `draw(x, y, w, h, out)`
/// fills a zeroed block of w x h labels; it is called from several threads. Lower levels take
/// every second pixel, as in COMPASS: labels are never averaged. `source` says where the
/// mask comes from (a JSON object). Throws when `path` exists. Nothing is left behind when it
/// fails or is cancelled.
void writeLabelMap(const std::filesystem::path& path, const std::filesystem::path& slide,
                   const std::function<void(int x, int y, int w, int h, uint8_t* out)>& draw, const LabelTable& labels,
                   const std::map<std::string, std::string>& source, const Progress& progress = {});

}  // namespace cs
