#include "image/tile_cache.h"

#include <atomic>
#include <exception>

namespace cs {

TileCache::TileCache(std::shared_ptr<const ZarrPyramid> image, int threads, size_t maxBytes)
    : image_(std::move(image)), id_([] {
          static std::atomic<uint64_t> last = 0;
          return ++last;
      }()), maxBytes_(maxBytes) {
    for (int i = 0; i < threads; ++i) threads_.emplace_back([this] { work(); });
}

TileCache::~TileCache() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    for (auto& t : threads_) t.join();
}

void TileCache::want(std::vector<TileKey> keys) {
    {
        std::lock_guard lock(mutex_);
        const auto now = Clock::now();
        std::unordered_map<TileKey, Clock::time_point, TileKeyHash> since;
        std::vector<TileKey> missing;
        for (const auto& k : keys) {
            if (tiles_.contains(k) || failed_.contains(k)) continue;
            const auto known = since_.find(k);
            since.emplace(k, known == since_.end() ? now : known->second);
            if (!reading_.contains(k)) missing.push_back(k);
        }
        // tiles being read keep their start time even when they left the view
        for (const auto& k : reading_)
            if (const auto known = since_.find(k); known != since_.end()) since.insert(*known);
        since_ = std::move(since);
        wanted_ = std::move(missing);
        nextWanted_ = 0;
    }
    wake_.notify_all();
}

TilePtr TileCache::find(const TileKey& key) {
    std::lock_guard lock(mutex_);
    const auto it = tiles_.find(key);
    if (it == tiles_.end()) return nullptr;
    uses_.splice(uses_.begin(), uses_, it->second.use);
    return it->second.tile;
}

bool TileCache::idle() const {
    std::lock_guard lock(mutex_);
    return nextWanted_ >= wanted_.size() && reading_.empty();
}

std::vector<double> TileCache::takeLatencies() {
    std::lock_guard lock(mutex_);
    return std::exchange(latencies_, {});
}

void TileCache::work() {
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || nextWanted_ < wanted_.size(); });
        if (stop_) return;
        const TileKey key = wanted_[nextWanted_++];
        reading_.insert(key);
        lock.unlock();
        TilePtr tile;
        try {
            tile = std::make_shared<const Tile>(image_->readTile(key));
        } catch (const std::exception& e) {
            qWarning("tile %d/%d/%d: %s", key.level, key.col, key.row, e.what());
        }
        lock.lock();
        reading_.erase(key);
        if (tile) {
            if (const auto s = since_.find(key); s != since_.end()) {
                latencies_.push_back(std::chrono::duration<double, std::milli>(Clock::now() - s->second).count());
                since_.erase(s);
            }
            uses_.push_front(key);
            bytes_ += tile->bytes();
            tiles_[key] = {std::move(tile), uses_.begin()};
            while (bytes_ > maxBytes_ && uses_.size() > 1) {
                const auto old = tiles_.find(uses_.back());
                bytes_ -= old->second.tile->bytes();
                tiles_.erase(old);
                uses_.pop_back();
            }
        } else {
            failed_.insert(key);
        }
        lock.unlock();
        emit tileReady();
        lock.lock();
    }
}

}  // namespace cs
