#include "core/parallel.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace cs {
namespace {

int requestedThreads = 0;

class Pool {
public:
    explicit Pool(int threads) {
        for (int i = 1; i < threads; ++i) workers_.emplace_back([this] { work(); });
    }
    ~Pool() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (auto& w : workers_) w.join();
    }

    void run(int count, const std::function<void(int)>& body) {
        std::lock_guard turn(turn_);
        {
            std::lock_guard lock(mutex_);
            body_ = &body;
            count_ = count;
            next_ = 0;
            busy_ = int(workers_.size());
            ++generation_;
        }
        wake_.notify_all();
        drain(body, count);
        std::unique_lock lock(mutex_);
        done_.wait(lock, [this] { return busy_ == 0; });
    }

    int size() const { return int(workers_.size()) + 1; }

private:
    void drain(const std::function<void(int)>& body, int count) {
        for (int i; (i = next_.fetch_add(1)) < count;) body(i);
    }
    void work() {
        unsigned seen = 0;
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return stop_ || generation_ != seen; });
            if (stop_) return;
            seen = generation_;
            const auto* body = body_;
            const int count = count_;
            lock.unlock();
            drain(*body, count);
            lock.lock();
            if (--busy_ == 0) done_.notify_one();
        }
    }

    std::vector<std::thread> workers_;
    std::mutex turn_, mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(int)>* body_ = nullptr;
    std::atomic<int> next_{0};
    int count_ = 0, busy_ = 0;
    unsigned generation_ = 0;
    bool stop_ = false;
};

Pool& pool() {
    static Pool p(requestedThreads > 0 ? requestedThreads
                                       : std::clamp(int(std::thread::hardware_concurrency()), 1, 16));
    return p;
}

}  // namespace

int parallelThreads() { return pool().size(); }
void setParallelThreads(int n) { requestedThreads = n; }

void parallelFor(int count, const std::function<void(int)>& body) {
    if (count <= 0) return;
    if (count == 1) return body(0);
    pool().run(count, body);
}

void parallelForInBackground(int count, const std::function<void(int)>& body) {
    const int threads = std::min(count, std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 8));
    std::atomic<int> next = 0;
    const auto drain = [&] {
        for (int i; (i = next.fetch_add(1)) < count;) body(i);
    };
    std::vector<std::thread> helpers;
    for (int i = 1; i < threads; ++i) helpers.emplace_back(drain);
    drain();
    for (auto& t : helpers) t.join();
}

void parallelTasks(int count, const std::function<void(int)>& body) {
    std::exception_ptr error;
    std::once_flag first;
    std::atomic<bool> failed = false;
    parallelForInBackground(count, [&](int i) {
        if (failed) return;
        try {
            body(i);
        } catch (...) {
            std::call_once(first, [&] { error = std::current_exception(); });
            failed = true;
        }
    });
    if (error) std::rethrow_exception(error);
}

}  // namespace cs
