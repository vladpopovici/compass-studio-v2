#pragma once
#include <atomic>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "annot/sidecar.h"

namespace cs {

/// Annotation files as QuPath reads and writes them: a GeoJSON FeatureCollection in
/// level-0 pixels. A group is the "classification" of a feature, attributes are its
/// "measurements".
struct GeoJsonExport {
    std::filesystem::path store;           // what the groups are read from
    std::vector<int64_t> groups;
    std::map<int64_t, uint32_t> colors;    // 0xffRRGGBB
};

/// Returns the number of objects written. Nothing is left behind when it fails or
/// `cancel` becomes true.
int64_t writeGeoJson(const std::filesystem::path& path, const std::vector<GeoJsonExport>& what, const std::atomic<bool>* cancel = nullptr);

struct GeoJsonImport {
    std::vector<std::string> groups;  // "Unclassified" for features without a class
    std::vector<Sidecar::NewObject> objects;
    int64_t refused = 0;  // features without a usable geometry
    std::string why;      // the reason for the first of them
};

/// Parts of multi-geometries become objects of their own. Throws when it is no GeoJSON.
GeoJsonImport readGeoJson(const std::filesystem::path& path, const std::atomic<bool>* cancel = nullptr);

}  // namespace cs
