#include "annot/object_scan.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <thread>

#include "annot/database.h"

namespace cs {
namespace {

constexpr float kNone = std::numeric_limits<float>::quiet_NaN();

float valueIn(std::span<const uint8_t> ids, std::span<const uint8_t> values, uint32_t wanted) {
    for (size_t at = 0; at + 4 <= std::min(ids.size(), values.size()); at += 4) {
        uint32_t id;
        std::memcpy(&id, &ids[at], 4);
        if (id != wanted) continue;
        float v;
        std::memcpy(&v, &values[at], 4);
        return v;
    }
    return kNone;
}

bool passes(const ObjectFilter& f, float v) {
    // as stored, so that "= 0.1" finds what was typed as 0.1
    const float limit = float(f.value);
    switch (f.test) {
        case ObjectFilter::Test::None: return true;
        case ObjectFilter::Test::AtLeast: return v >= limit;
        case ObjectFilter::Test::AtMost: return v <= limit;
        case ObjectFilter::Test::Equal: return v == limit;
    }
    return true;
}

}  // namespace

std::vector<ObjectRow> scanObjects(const std::filesystem::path& store, const ObjectFilter& filter, const std::atomic<bool>* cancel) {
    const auto check = [&] {
        if (cancel && *cancel) throw std::runtime_error("cancelled");
    };
    std::vector<ObjectRow> rows;
    const Database db(store);
    for (size_t g = 0; g < filter.groups.size(); ++g) {
        Query q(db, "SELECT object_id FROM object_groups WHERE group_id = ? ORDER BY object_id");
        const auto middle = ptrdiff_t(rows.size());
        for (q.integer(filter.groups[g]); q.next();) {
            rows.push_back({q.integerAt(0), kNone, uint32_t(g)});
            if (rows.size() % 65536 == 0) check();
        }
        std::inplace_merge(rows.begin(), rows.begin() + middle, rows.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    }
    check();
    if (filter.attribute.empty()) return rows;

    std::optional<uint32_t> attribute;
    {
        Query q(db, "SELECT attr_id FROM scalar_attributes WHERE attr_name = ?");
        if (q.text(filter.attribute).next()) attribute = uint32_t(q.integerAt(0));
    }
    if (attribute && !rows.empty()) {
        const size_t cores = std::max(1u, std::thread::hardware_concurrency() / 2);
        const size_t parts = std::clamp<size_t>(rows.size() / 20000, 1, std::min<size_t>(cores, 8));
        std::vector<std::exception_ptr> errors(parts);
        std::vector<std::thread> threads;
        for (size_t p = 0; p < parts; ++p)
            threads.emplace_back([&, p] {
                try {
                    const auto from = rows.begin() + ptrdiff_t(rows.size() * p / parts), to = rows.begin() + ptrdiff_t(rows.size() * (p + 1) / parts);
                    const Database own(store);
                    size_t n = 0;
                    if (to[-1].id - from->id < 20 * (to - from)) {
                        Query q(own, "SELECT object_id, ids_u32, vals_f32 FROM object_scalar_sparse WHERE object_id BETWEEN ? AND ? ORDER BY object_id");
                        q.integer(from->id).integer(to[-1].id);
                        for (auto row = from; q.next();) {
                            const int64_t id = q.integerAt(0);
                            while (row != to && row->id < id) ++row;
                            for (; row != to && row->id == id; ++row) row->value = valueIn(q.blobAt(1), q.blobAt(2), *attribute);
                            if (++n % 8192 == 0) check();
                        }
                    } else {  // few of a large file
                        Query q(own, "SELECT ids_u32, vals_f32 FROM object_scalar_sparse WHERE object_id = ?");
                        for (auto row = from; row != to; ++row) {
                            if (q.reset().integer(row->id).next()) row->value = valueIn(q.blobAt(0), q.blobAt(1), *attribute);
                            if (++n % 8192 == 0) check();
                        }
                    }
                } catch (...) {
                    errors[p] = std::current_exception();
                }
            });
        for (auto& t : threads) t.join();
        for (const auto& e : errors)
            if (e) std::rethrow_exception(e);
    }
    std::erase_if(rows, [&](const ObjectRow& r) { return !passes(filter, r.value); });
    return rows;
}

void sortObjects(std::vector<ObjectRow>& rows, ObjectOrder order, bool descending) {
    std::stable_sort(rows.begin(), rows.end(), [=](const ObjectRow& a, const ObjectRow& b) {
        if (order == ObjectOrder::Value) {
            if (std::isnan(a.value) || std::isnan(b.value)) return !std::isnan(a.value) && std::isnan(b.value);
            return descending ? a.value > b.value : a.value < b.value;
        }
        if (order == ObjectOrder::Group) return descending ? a.group > b.group : a.group < b.group;
        return descending ? a.id > b.id : a.id < b.id;
    });
}

}  // namespace cs
