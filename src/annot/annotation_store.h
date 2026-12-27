#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "annot/polygon_set.h"

namespace cs {

/// A COMPASS annotation store (SQLite, schema version 1), opened read-only.
/// Opening reads only the names of layers and groups; objects are read per group.
class AnnotationStore {
public:
    struct Group {
        int64_t id;
        std::string name;
    };
    struct Layer {
        int64_t id;
        std::string name;
        std::vector<Group> groups;
    };

    /// Throws std::runtime_error with a message for the user.
    explicit AnnotationStore(std::filesystem::path path);

    const std::filesystem::path& path() const { return path_; }
    const std::vector<Layer>& layers() const { return layers_; }
    /// Size of the image it was made for, 0 when not recorded.
    int imageWidth() const { return width_; }
    int imageHeight() const { return height_; }

    /// Objects per group id; reads the whole membership index (0.1 to 0.2 s per
    /// 2.7 million objects), so call it from a background thread.
    std::vector<std::pair<int64_t, int64_t>> countObjects() const;

    /// The polygons of a group, read on several threads. Other object types are
    /// left out in this version. Call it from a background thread.
    PolygonSetPtr loadPolygons(int64_t group) const;

private:
    std::filesystem::path path_;
    std::vector<Layer> layers_;
    int width_ = 0, height_ = 0;
};

/// "<slide>.ann.sqlite" and "<slide>.*.ann.sqlite" for "<slide>.zarr", next to the
/// image or in the other given folders, sorted by name.
std::vector<std::filesystem::path> storesOf(const std::filesystem::path& image,
                                            const std::vector<std::filesystem::path>& folders);

}  // namespace cs
