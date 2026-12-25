// Persistent worker pool. One job at a time runs on every worker; the calling
// thread waits and can run a periodic "tick" (used for the live progress line).
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "../platform/platform.h"

namespace mb {

class ThreadPool {
 public:
  explicit ThreadPool(int threads) : givesWay_(qv::givesWay()) {
    threads = std::max(1, threads);
    for (int i = 0; i < threads; ++i) workers_.emplace_back([this, i] { loop(i); });
  }
  ~ThreadPool() {
    {
      std::lock_guard<std::mutex> lk(m_);
      stop_ = true;
    }
    cvStart_.notify_all();
    for (auto& t : workers_) t.join();
  }
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  int size() const { return int(workers_.size()); }

  // Runs job(workerIndex) once on every worker and blocks until all return.
  // The first error of a worker is thrown again here.
  void run(const std::function<void(int)>& job, const std::function<void()>& tick = {},
           double tickSeconds = 0.1) {
    std::unique_lock<std::mutex> lk(m_);
    job_ = &job;
    pending_ = size();
    ++generation_;
    cvStart_.notify_all();
    const auto period = std::chrono::duration<double>(tickSeconds);
    while (pending_ > 0) {
      if (tick) {
        cvDone_.wait_for(lk, period);
        if (pending_ > 0) {
          lk.unlock();
          tick();
          lk.lock();
        }
      } else {
        cvDone_.wait(lk);
      }
    }
    job_ = nullptr;
    if (error_) std::rethrow_exception(std::exchange(error_, nullptr));
  }

 private:
  void loop(int index) {
    qv::preferFastCores();
    if (givesWay_) qv::giveWay();
    uint64_t seen = 0;
    for (;;) {
      const std::function<void(int)>* job = nullptr;
      {
        std::unique_lock<std::mutex> lk(m_);
        cvStart_.wait(lk, [&] { return stop_ || generation_ != seen; });
        if (stop_) return;
        seen = generation_;
        job = job_;
      }
      std::exception_ptr error;
      try {
        (*job)(index);
      } catch (...) {
        error = std::current_exception();
      }
      {
        std::lock_guard<std::mutex> lk(m_);
        if (error && !error_) error_ = error;
        if (--pending_ == 0) cvDone_.notify_all();
      }
    }
  }

  const bool givesWay_;  // like the thread that made the pool
  std::vector<std::thread> workers_;
  std::mutex m_;
  std::condition_variable cvStart_, cvDone_;
  const std::function<void(int)>* job_ = nullptr;
  uint64_t generation_ = 0;
  int pending_ = 0;
  std::exception_ptr error_;
  bool stop_ = false;
};

// Dynamic parallel loop over [0, count) handing out chunks of `grain` items.
inline void parallelFor(ThreadPool& pool, size_t count, size_t grain,
                        const std::function<void(size_t, size_t, int)>& fn,
                        const std::function<void()>& tick = {}) {
  if (count == 0) return;
  grain = std::max<size_t>(1, grain);
  std::atomic<size_t> next{0};
  pool.run(
      [&](int worker) {
        for (;;) {
          const size_t b = next.fetch_add(grain, std::memory_order_relaxed);
          if (b >= count) break;
          fn(b, std::min(count, b + grain), worker);
        }
      },
      tick);
}

}  // namespace mb
