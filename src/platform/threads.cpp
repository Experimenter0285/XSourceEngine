// xsource: the engine's worker pool (see threads.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/threads.hpp"

#include <algorithm>
#include <exception>

namespace xs::threads {

namespace {
// a job under this size runs inline: waking the workers costs more than it saves
constexpr size_t kMinParallel = 8;
// the most workers a pool starts, however many cores the machine reports
constexpr unsigned kMaxWorkers = 31;

// a job never calls ParallelFor again from a worker; a nested call would wait
// for the pool from inside the pool
thread_local bool inWorker = false;
}  // namespace

ThreadPool& ThreadPool::Get() {
  static ThreadPool pool;
  return pool;
}

unsigned ThreadPool::DefaultWorkers() {
  const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
  if (hw <= 1) return 0;
  return std::min(hw - 1, kMaxWorkers);
}

void ThreadPool::SetWorkers(unsigned count) {
  count = std::min(count, kMaxWorkers);
  if (count == workers_ && (count == 0) == threads_.empty()) return;
  // stop the current workers: they leave the wait and return
  {
    std::lock_guard<std::mutex> lk(mutex_);
    stop_ = true;
  }
  startCv_.notify_all();
  for (std::thread& t : threads_) {
    if (t.joinable()) t.join();
  }
  threads_.clear();
  workers_ = 0;
  {
    std::lock_guard<std::mutex> lk(mutex_);
    stop_ = false;
  }
  if (count == 0) return;
  workers_ = count;
  threads_.reserve(count);
  for (unsigned i = 0; i < count; i++) threads_.emplace_back([this] { WorkerLoop(); });
}

unsigned ThreadPool::Workers() const { return workers_; }

void ThreadPool::SetEnabled(bool on) {
  enabled_.store(on);
  if (!on) SetWorkers(0);  // off: the workers are not needed until it is on again
}

bool ThreadPool::Enabled() const { return enabled_.load(); }

void ThreadPool::ParallelFor(size_t n, const std::function<void(size_t)>& fn) {
  if (n == 0) return;
  if (!enabled_.load() || n < kMinParallel || inWorker) {
    for (size_t i = 0; i < n; i++) fn(i);
    return;
  }
  if (threads_.empty()) SetWorkers(DefaultWorkers());
  if (threads_.empty()) {
    for (size_t i = 0; i < n; i++) fn(i);
    return;
  }
  RunJob(n, fn);
}

// A worker takes a small range of indices per atomic step. One index per
// fetch_add made a 200-group cull spend most of its time on the atomic and on
// the std::function call; a grain keeps the dynamic load balance but removes
// most of that overhead. The last range is clipped to the job size.
void ThreadPool::Work() {
  const size_t grain = jobGrain_ > 0 ? jobGrain_ : 1;
  for (;;) {
    const size_t begin = next_.fetch_add(grain, std::memory_order_relaxed);
    if (begin >= jobN_) return;
    const size_t end = std::min(jobN_, begin + grain);
    for (size_t i = begin; i < end; i++) (*job_)(i);
  }
}

void ThreadPool::WorkerLoop() {
  inWorker = true;
  uint64_t seen = 0;
  for (;;) {
    {
      std::unique_lock<std::mutex> lk(mutex_);
      startCv_.wait(lk, [&] { return stop_ || jobSeq_ != seen; });
      if (stop_) return;
      seen = jobSeq_;
    }
    try {
      Work();
    } catch (...) {
      // The caller rethrows after the join. Without this catch an exception
      // from a user job would terminate the process inside a worker thread.
      std::lock_guard<std::mutex> lk(mutex_);
      if (!jobError_) jobError_ = std::current_exception();
    }
    {
      std::lock_guard<std::mutex> lk(mutex_);
      acked_++;
    }
    doneCv_.notify_one();
  }
}

void ThreadPool::RunJob(size_t n, const std::function<void(size_t)>& fn) {
  {
    std::lock_guard<std::mutex> lk(mutex_);
    job_ = &fn;
    jobN_ = n;
    // eight ranges per worker keeps a variable-cost group list balanced while
    // the atomic/indirect-call cost stays amortized
    const unsigned participants = std::max(1u, workers_ + 1u);
    jobGrain_ = std::max<size_t>(1, n / ((size_t)participants * 8u));
    next_.store(0, std::memory_order_relaxed);
    acked_ = 0;
    jobError_ = nullptr;
    jobSeq_++;
  }
  startCv_.notify_all();
  // the calling thread takes a share of the job too, so a nested ParallelFor
  // from it must run inline exactly like one from a worker (otherwise it would
  // start a second job over the first one's state)
  const bool wasWorker = inWorker;
  inWorker = true;
  std::exception_ptr error;
  try {
    Work();
  } catch (...) {
    error = std::current_exception();
  }
  inWorker = wasWorker;
  {
    std::unique_lock<std::mutex> lk(mutex_);
    doneCv_.wait(lk, [&] { return acked_ >= threads_.size(); });
    if (!error) error = jobError_;
    jobError_ = nullptr;
    job_ = nullptr;
    jobN_ = 0;
  }
  if (error) std::rethrow_exception(error);
}

ThreadPool::ThreadPool() = default;

ThreadPool::~ThreadPool() {
  SetWorkers(0);
  stop_ = true;
}

}  // namespace xs::threads
