#pragma once
#include "core/json.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace simrun {

// A thread that is waited for at the end of its scope (std::jthread, which Apple's library does not have).
class JoiningThread {
 public:
  template <class Work>
  explicit JoiningThread(Work&& work) : thread_(std::forward<Work>(work)) {}
  JoiningThread(JoiningThread&&) = default;
  ~JoiningThread() {
    if (thread_.joinable()) thread_.join();
  }

 private:
  std::thread thread_;
};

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
    std::vector<JoiningThread> pool;
    for (unsigned t = 0; t < threads; ++t) pool.emplace_back(loop);
  }
  if (error) std::rethrow_exception(error);
}

// One record per run. Unlike std::vector it does not fill the memory first, which for millions of runs
// would take longer than the simulation; every record is written by its run.
template <class Record>
class Records {
 public:
  explicit Records(std::int64_t count)
      : size_(static_cast<std::size_t>(count)), data_(std::make_unique_for_overwrite<Record[]>(size_)) {}
  Record& operator[](std::int64_t i) { return data_[static_cast<std::size_t>(i)]; }
  std::span<const Record> all() const { return {data_.get(), size_}; }

 private:
  std::size_t size_;
  std::unique_ptr<Record[]> data_;
};

// Works out several result fields at the same time.
inline json parallel_fields(unsigned threads, const std::vector<std::pair<std::string, std::function<json()>>>& fields) {
  std::vector<json> values(fields.size());
  parallel_runs(static_cast<std::int64_t>(fields.size()), threads, [&] {
    return [&](std::int64_t i) { values[static_cast<std::size_t>(i)] = fields[static_cast<std::size_t>(i)].second(); };
  });
  json out = json::object();
  for (std::size_t i = 0; i < fields.size(); ++i) out[fields[i].first] = std::move(values[i]);
  return out;
}

}  // namespace simrun
