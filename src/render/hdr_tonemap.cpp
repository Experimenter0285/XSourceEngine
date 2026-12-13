// xsource: Source's integer-HDR exposure control (see hdr_tonemap.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/hdr_tonemap.hpp"

#include <algorithm>
#include <cmath>

namespace xs::hdr {

ToneMapper::ToneMapper() {
  for (float& v : window_) v = 1.f;
  BuildRanges(1);
}

// UpdateLuminanceRanges: algorithm 1 has 16 ranges spread as pow(i/16, 1.5)
// (more of them in the dark end), algorithm 0 has 30 on a logarithmic ramp
// from 0 to 1; the extra last range [0, 100000] counts every metered pixel
// (Source used it to scale occlusion counts that some boards inflate with AA)
void ToneMapper::BuildRanges(int algorithm) {
  algorithm_ = algorithm;
  const int n = algorithm == 1 ? 17 : 31;
  bins_.assign((size_t)n, LumBin{});
  for (int b = 0; b < n - 1; b++) {
    LumBin& e = bins_[(size_t)b];
    if (algorithm == 0) {
      const float a = std::log(0.01f), z = std::log(1.01f);
      e.minLum = -0.01f + std::exp(a + (z - a) * (float)b / (float)(n - 1));
      e.maxLum = -0.01f + std::exp(a + (z - a) * (float)(b + 1) / (float)(n - 1));
    } else {
      const float lo = (float)b / (float)(n - 1), hi = (float)(b + 1) / (float)(n - 1);
      e.minLum = lo > 0.f ? std::pow(lo, 1.5f) : lo;
      e.maxLum = hi > 0.f ? std::pow(hi, 1.5f) : hi;
    }
  }
  bins_.back().minLum = 0.f;
  bins_.back().maxLum = 100000.f;
  measured_ = false;
}

void ToneMapper::Measure(const uint8_t* lum, int w, int h, const ToneSettings& s) {
  if (s.algorithm != algorithm_) BuildRanges(s.algorithm == 0 ? 0 : 1);
  for (LumBin& b : bins_) b.pixels = 0;
  measured_ = false;
  if (!lum || w <= 0 || h <= 0) return;
  // the centre of the frame (CHistogram_entry_t::IssueQuery: the edges skipped
  // are half of (1 - region) of the size on each side)
  const int skipX = (int)((float)w * 0.5f * (1.f - std::clamp(s.regionX, 0.f, 1.f)));
  const int skipY = (int)((float)h * 0.5f * (1.f - std::clamp(s.regionY, 0.f, 1.f)));
  fullPixels_ = w * h;
  int count[256] = {0};
  int metered = 0;
  for (int y = skipY; y < h - skipY; y++) {
    const uint8_t* row = lum + (size_t)y * (size_t)w;
    for (int x = skipX; x < w - skipX; x++) count[row[x]]++;
    metered += std::max(0, w - 2 * skipX);
  }
  if (metered <= 0) return;
  float L[256];
  for (int v = 0; v < 256; v++) L[v] = std::pow((float)v / 255.f, 2.2f);
  // luminance_compare: step(min, L) * step(L, max); a range ending at 1 counts
  // everything brighter too
  for (LumBin& b : bins_) {
    const float hi = b.maxLum >= 0.9999f ? 10000.f : b.maxLum;
    for (int v = 0; v < 256; v++)
      if (count[v] && L[v] >= b.minLum && L[v] <= hi) b.pixels += count[v];
  }
  measured_ = true;
}

float ToneMapper::LocationOfPercentBrightPixels(float percent, float snapTarget) const {
  if (algorithm_ != 1 || !measured_) return -1.f;
  const int n = (int)bins_.size();
  long total = 0;
  for (int i = 0; i < n - 1; i++) total += bins_[(size_t)i].pixels;
  if (total == 0) return -1.f;
  float rangeTested = 0.f, pixelsTested = 0.f;
  for (int i = n - 2; i >= 0; i--) {  // from the bright end down
    const LumBin& b = bins_[(size_t)i];
    const float needed = percent / 100.f - pixelsTested;
    const float share = (float)b.pixels / (float)total;
    const float range = b.maxLum - b.minLum;
    if (share >= needed) {
      if (snapTarget >= 0.f && b.minLum <= snapTarget / 100.f && b.maxLum >= snapTarget / 100.f)
        return snapTarget / 100.f;  // the target's own bin: the scale stays
      const float frac = share > 0.f ? needed / share : 0.f;
      const float border = 1.f - (rangeTested + range * frac);
      return std::max(b.minLum, std::min(b.maxLum, border));
    }
    pixelsTested += share;
    rangeTested += range;
  }
  return -1.f;
}

float ToneMapper::TargetScalar(const ToneSettings& s, float lastScale, bool idealForDebug) const {
  if (algorithm_ == 1) {
    float loc = idealForDebug ? LocationOfPercentBrightPixels(s.percentBrightPixels)
                              : LocationOfPercentBrightPixels(s.percentBrightPixels, s.percentTarget);
    if (loc < 0.f) loc = s.percentTarget / 100.f;  // no data: as if on target
    loc = std::max(0.0001f, loc);
    float target = (s.percentTarget / 100.f) / loc;
    // the second rule: the median brightened up to mat_tonemap_min_avglum %
    const float median = LocationOfPercentBrightPixels(50.f);
    if (median > 0.f) target = std::max(target, (s.minAvgLum / 100.f) / median);
    target *= lastScale;
    return std::max(0.001f, target);
  }
  // the original algorithm: the mean of the range midpoints, weighted by the
  // pixels (as Source sums it: every range adds the full rectangle to the
  // divisor, and the counts are rescaled by full / metered)
  float average = 0.5f;
  if (measured_ && bins_.back().pixels > 0) {
    float scale = (float)fullPixels_ / (float)bins_.back().pixels;
    if (!std::isfinite(scale)) scale = 1.f;
    double total = 0.0, totalPixels = 0.0;
    for (size_t i = 0; i + 1 < bins_.size(); i++) {
      total += scale * bins_[i].pixels * 0.5 * (bins_[i].minLum + bins_[i].maxLum);
      totalPixels += fullPixels_;
    }
    average = totalPixels > 0.0 ? (float)(total / totalPixels) : 0.5f;
  }
  average = std::max(0.0001f, average);
  return 0.005f / average;
}

void ToneMapper::PushTarget(float target, float minExposure, float maxExposure) {
  if (!std::isfinite(target)) return;
  goal_ = target;
  if (inAverage_ < 10) {
    window_[inAverage_++] = target;
  } else {
    for (int i = 0; i < 9; i++) window_[i] = window_[i + 1];
    window_[9] = target;
  }
  if (inAverage_ == 10) {  // the full window: V-shaped weights around its middle
    float avg = 0.f, sum = 0.f;
    for (int i = 0; i < 10; i++) {
      const float wgt = (float)std::abs(i - 5) * (1.f / 5.f);
      sum += wgt;
      avg += wgt * window_[i];
    }
    avg /= sum;
    goal_ = std::min(maxExposure, std::max(minExposure, avg));
  }
}

float ToneMapper::Advance(float dt, const ToneSettings& s) {
  if (dt <= 0.f) return cur_;
  float rate = s.manualRate;
  if (s.algorithm == 1) rate *= 2.f;  // "so it feels the same as the original"
  if (rate == 0.f) {
    cur_ = goal_;
    return cur_;
  }
  if (goal_ < cur_) {  // over-exposed: up to accelerateDown x faster
    const float acc = s.accelerateDown;
    rate = std::min(acc * rate, rate + (acc * rate - rate) * (cur_ - goal_) / 1.5f);
  }
  float step = rate * dt;
  if (s.algorithm == 1) step = std::min(step, (1.f / 16.f) * 0.25f);  // 16 bins: no riding the histogram's wave
  const float a = std::max(0.f, std::min(1.f, step));
  cur_ = goal_ * a + cur_ * (1.f - a);
  if (!std::isfinite(cur_)) cur_ = goal_;
  return cur_;
}

void ToneMapper::Reset(float value) {
  cur_ = value;
  goal_ = 1.f;
  inAverage_ = 0;
}

void ToneMapper::Force(float value) {
  cur_ = value;
  goal_ = 1.f;
}

}  // namespace xs::hdr
