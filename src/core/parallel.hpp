#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

namespace simrun {

// Runs work(0) .. work(count - 1) on a pool of threads. Each thread calls make_worker() once and keeps
// the returned function, so it can own things that must not be shared (like a Lua state).
// Store results by run number: then they are identical with any thread count.
// If runs fail, the error of the lowest run number is thrown, also with any thread count.
template <class MakeWorker>
void parallel_runs(std::int64_t count, unsigned threads, MakeWorker make_worker) {
  threads = static_cast<unsigned>(std::clamp<std::int64_t>(count, 1, std::max(threads, 1u)));
  const std::int64_t chunk = std::clamp<std::int64_t>(count / (std::int64_t{threads} * 64), 1, 4096);
  std::atomic<std::int64_t> next{0};
  std::atomic<std::int64_t> first_failure{std::numeric_limits<std::int64_t>::max()};
  std::exception_ptr error;
  std::mutex error_mutex;

  auto loop = [&] {
    std::int64_t i = 0;
    try {
      auto work = make_worker();
      while (true) {
        const std::int64_t begin = next.fetch_add(chunk, std::memory_order_relaxed);
        const std::int64_t end = std::min(begin + chunk, count);
        for (i = begin; i < end; ++i) {
          // Chunks are handed out in order, so every run below the failed one still gets done.
          if (i >= first_failure.load(std::memory_order_relaxed)) return;
          work(i);
        }
        if (end >= count) return;
      }
    } catch (...) {
      std::lock_guard lock(error_mutex);
      if (i < first_failure) {
        first_failure = i;
        error = std::current_exception();
      }
    }
  };

  if (threads == 1) {
    loop();
  } else {
    std::vector<std::jthread> pool;
    for (unsigned t = 0; t < threads; ++t) pool.emplace_back(loop);
  }
  if (error) std::rethrow_exception(error);
}

}  // namespace simrun
