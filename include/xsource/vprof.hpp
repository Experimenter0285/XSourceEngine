// xsource: a frame budget profiler in the manner of Source's VPROF budget panel
// (vprof / showbudget): the frame is cut into named phases, each phase's time is
// summed, and a report gives the average milliseconds per frame. Cheap enough to
// stay compiled in (one clock read per phase change).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace xs::prof {

class Phases {
 public:
  // ends the running phase and starts `name` (a string literal: compared by address first)
  void Begin(const char* name) {
    const double t = Now();
    Close(t);
    cur_ = Slot(name);
    start_ = t;
  }
  // ends the running phase and counts one frame
  void EndFrame() {
    Close(Now());
    cur_ = -1;
    frames_++;
  }
  // the averages since the last report, "name ms" sorted by cost; false when no frames
  bool Report(std::string& out, int top = 24) {
    if (frames_ == 0) return false;
    std::vector<std::pair<double, const char*>> rows;
    double total = 0.0;
    for (const Entry& e : entries_) {
      rows.push_back({e.sum / frames_, e.name});
      total += e.sum;
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    char buf[128];
    std::snprintf(buf, sizeof buf, "frame %.2f ms (%d frames):", total / frames_ * 1000.0, frames_);
    out = buf;
    int n = 0;
    for (const auto& r : rows) {
      if (n++ >= top) break;
      std::snprintf(buf, sizeof buf, " %s %.2f", r.second, r.first * 1000.0);
      out += buf;
    }
    for (Entry& e : entries_) e.sum = 0.0;
    frames_ = 0;
    return true;
  }

 private:
  struct Entry {
    const char* name;
    double sum;
  };
  static double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  int Slot(const char* name) {
    // the names are string literals: a pointer-keyed map keeps the ~40 phase
    // changes per frame O(1) while the vector still drives the sorted report
    auto it = slot_.find(name);
    if (it != slot_.end()) return it->second;
    const int id = (int)entries_.size();
    entries_.push_back({name, 0.0});
    slot_.emplace(name, id);
    return id;
  }
  void Close(double t) {
    if (cur_ >= 0) entries_[(size_t)cur_].sum += t - start_;
  }

  std::vector<Entry> entries_;
  std::unordered_map<const char*, int> slot_;
  int cur_ = -1;
  double start_ = 0.0;
  int frames_ = 0;
};

// the main loop's budget
inline Phases& Main() {
  static Phases p;
  return p;
}

}  // namespace xs::prof
