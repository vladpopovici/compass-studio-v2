#pragma once
#include <QObject>
#include <chrono>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "image/zarr_pyramid.h"

namespace cs {

using TilePtr = std::shared_ptr<const Tile>;

/// Decoded tiles in memory, read by background threads. The canvas states what it
/// wants after every view change; tiles no longer wanted are never started.
class TileCache : public QObject {
    Q_OBJECT
public:
    TileCache(std::shared_ptr<const ZarrPyramid> image, int threads, size_t maxBytes);
    ~TileCache() override;

    const ZarrPyramid& image() const { return *image_; }
    /// Never used twice, unlike the address.
    uint64_t id() const { return id_; }

    /// Replaces the wish list, most urgent first.
    void want(std::vector<TileKey> keys);
    /// The tile if it is in memory (and marks it as recently used), else null.
    TilePtr find(const TileKey& key);
    /// True when nothing wanted is missing.
    bool idle() const;
    /// Milliseconds from first wanted to decoded, for every tile since the last call.
    std::vector<double> takeLatencies();

signals:
    void tileReady();  // from a reading thread

private:
    using Clock = std::chrono::steady_clock;
    struct Entry {
        TilePtr tile;
        std::list<TileKey>::iterator use;
    };
    void work();

    std::shared_ptr<const ZarrPyramid> image_;
    const uint64_t id_;
    const size_t maxBytes_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<TileKey> wanted_;
    size_t nextWanted_ = 0;
    std::unordered_set<TileKey, TileKeyHash> reading_;
    std::unordered_set<TileKey, TileKeyHash> failed_;
    std::unordered_map<TileKey, Clock::time_point, TileKeyHash> since_;
    std::unordered_map<TileKey, Entry, TileKeyHash> tiles_;
    std::list<TileKey> uses_;  // most recent first
    size_t bytes_ = 0;
    std::vector<double> latencies_;
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

}  // namespace cs
