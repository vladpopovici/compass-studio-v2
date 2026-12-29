#pragma once
#include <functional>

namespace cs {

/// Threads used by parallelFor, the calling thread included.
int parallelThreads();
/// Limits drawing to `n` threads (call before the first parallelFor).
void setParallelThreads(int n);

/// Runs body(i) for i in [0, count) on a shared pool and waits for all of them.
/// Calls from several threads take turns. The body must not throw or nest.
void parallelFor(int count, const std::function<void(int)>& body);

/// The same on threads of its own, at most half the cores, so that drawing never
/// waits for it. For background work.
void parallelForInBackground(int count, const std::function<void(int)>& body);

/// The same for work that can fail: the first exception ends it and is thrown again here.
void parallelTasks(int count, const std::function<void(int)>& body);

}  // namespace cs
