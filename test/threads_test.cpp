// xsource: the worker pool and ParallelFor (build 0023).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/threads.hpp"

#include <atomic>
#include <cstdio>
#include <vector>

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
  if (!ok) {
    std::printf("FAIL line %d: %s\n", line, what);
    failures++;
  }
}

}  // namespace

#define CHECK(cond) Check((cond), #cond, __LINE__)

int main() {
  using xs::threads::Pool;

  // enabled: every index runs exactly once, the sum is the plain serial sum
  Pool().SetEnabled(true);
  {
    constexpr size_t kCount = 100000;
    std::vector<std::atomic<int>> hits(kCount);
    for (auto& h : hits) h.store(0);
    std::atomic<long long> sum{0};
    Pool().ParallelFor(kCount, [&](size_t i) {
      hits[i].fetch_add(1, std::memory_order_relaxed);
      sum.fetch_add((long long)i, std::memory_order_relaxed);
    });
    bool once = true;
    for (auto& h : hits) once = once && h.load(std::memory_order_relaxed) == 1;
    CHECK(once);
    CHECK(sum.load() == (long long)(kCount * (kCount - 1) / 2));
    if (xs::threads::HardwareWorkers() > 0) CHECK(Pool().Workers() > 0);
  }

  // xsource_mcore 0: the same calls run inline and stop the workers
  Pool().SetEnabled(false);
  {
    CHECK(Pool().Workers() == 0);
    long long sum = 0;
    Pool().ParallelFor(1000, [&](size_t i) { sum += (long long)i; });
    CHECK(sum == 999 * 1000 / 2);
  }

  // a nested ParallelFor (a job calling one) must not wait for the pool from
  // inside the pool: it runs inline
  Pool().SetEnabled(true);
  {
    std::atomic<long long> outer{0};
    Pool().ParallelFor(16, [&](size_t) {
      long long inner = 0;
      Pool().ParallelFor(64, [&](size_t j) { inner += (long long)j; });
      outer.fetch_add(inner, std::memory_order_relaxed);
    });
    CHECK(outer.load() == 16 * (63 * 64 / 2));
  }

  // zero items: nothing runs
  Pool().ParallelFor(0, [&](size_t) { CHECK(false); });

  // a small job stays inline even when enabled (a pool round trip costs more)
  {
    std::atomic<int> calls{0};
    Pool().ParallelFor(4, [&](size_t) { calls.fetch_add(1); });
    CHECK(calls.load() == 4);
  }

  Pool().SetWorkers(0);
  if (failures)
    std::printf("threads: %d failures\n", failures);
  else
    std::printf("threads: ok\n");
  return failures ? 1 : 0;
}
