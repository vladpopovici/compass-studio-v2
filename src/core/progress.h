#pragma once
#include <algorithm>
#include <atomic>
#include <stdexcept>

namespace cs {

/// How long work in the background reports how far it is, and learns that it was cancelled.
struct Progress {
    const std::atomic<bool>* cancel = nullptr;
    std::atomic<int>* percent = nullptr;

    /// Throws when the work was cancelled.
    void check() const {
        if (cancel && *cancel) throw std::runtime_error("cancelled");
    }
    void show(double share) const {
        if (percent) *percent = std::clamp(int(share * 100), 0, 100);
    }
};

}  // namespace cs
