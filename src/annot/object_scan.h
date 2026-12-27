#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cs {

struct ObjectFilter {
    enum class Test { None, AtLeast, AtMost, Equal };
    std::vector<int64_t> groups;
    std::string attribute;  // empty: no values are read
    Test test = Test::None;
    double value = 0;
};

struct ObjectRow {
    int64_t id;
    float value;     // NaN: it has none
    uint32_t group;  // position in ObjectFilter::groups
};

enum class ObjectOrder { Id, Group, Value };

/// The objects of the groups that pass the test, by id. Reads on several threads; throws
/// std::runtime_error("cancelled") when `cancel` becomes true.
std::vector<ObjectRow> scanObjects(const std::filesystem::path& store, const ObjectFilter& filter, const std::atomic<bool>* cancel = nullptr);

/// Objects without a value go last in both directions.
void sortObjects(std::vector<ObjectRow>& rows, ObjectOrder order, bool descending);

}  // namespace cs
