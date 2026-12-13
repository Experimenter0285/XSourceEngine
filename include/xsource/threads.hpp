// xsource: the engine's worker pool and its parallel-for (build 0023).
//
// The pool exists for the pure-CPU work of the engine: decoding textures and
// building their mip chains, the lightmap atlas fill, the visibility marks and
// the per-group culling of a frame. A job must not touch the renderer: every
// rhi::IRenderer call (texture/mesh creation, dynamic updates, draws) stays on
// the main thread, which also runs the game's own loop.
//
// The console variable xsource_mcore turns the pool on and off at runtime: off,
// every ParallelFor runs inline on the calling thread, so the result is
// bit-identical and the game can be compared A/B.
//
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace xs::threads {

class ThreadPool {
 public:
  static ThreadPool& Get();

  // one worker per core but one: the main thread keeps a core for the frame
  static unsigned DefaultWorkers();

  // starts `count` workers (stopping the old ones first); 0 stops every worker.
  // Call it from the main thread, outside a job.
  void SetWorkers(unsigned count);
  unsigned Workers() const;

  // xsource_mcore 0/1. Off: every ParallelFor runs inline and the workers are
  // stopped; on: they start again at the next parallel call.
  void SetEnabled(bool on);
  bool Enabled() const;

  // runs fn(0), fn(1), ... fn(n-1), splitting the indices between the calling
  // thread and the workers. A job must not call ParallelFor again (a nested
  // call runs inline). Small jobs run inline, where the wake-up would cost more
  // than the work.
  void ParallelFor(size_t n, const std::function<void(size_t)>& fn);

 private:
  ThreadPool();
  ~ThreadPool();
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  void WorkerLoop();
  void Work();
  void RunJob(size_t n, const std::function<void(size_t)>& fn);

  std::vector<std::thread> threads_;
  mutable std::mutex mutex_;
  std::condition_variable startCv_;
  std::condition_variable doneCv_;
  const std::function<void(size_t)>* job_ = nullptr;
  size_t jobN_ = 0;
  size_t jobGrain_ = 1;  // indices claimed per atomic step (see RunJob)
  std::atomic<size_t> next_{0};
  size_t acked_ = 0;
  std::exception_ptr jobError_;  // the first job/worker exception, rethrown by the caller
  uint64_t jobSeq_ = 0;
  bool stop_ = false;
  std::atomic<bool> enabled_{true};
  unsigned workers_ = 0;
};

inline ThreadPool& Pool() { return ThreadPool::Get(); }

// the convenience entry every subsystem uses
inline void ParallelFor(size_t n, std::function<void(size_t)> fn) {
  ThreadPool::Get().ParallelFor(n, std::move(fn));
}

// the default worker count; also the count the pool starts with
inline unsigned HardwareWorkers() { return ThreadPool::DefaultWorkers(); }

}  // namespace xs::threads
