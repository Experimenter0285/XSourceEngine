// xsource: Source's integer-HDR exposure control and bloom amount.
// Reproduces the client's viewpostprocess.cpp (CLuminanceHistogramSystem,
// GetTargetTonemapScalar, SetToneMapScale's moving average, GetBloomAmount) and
// the material system's CMatRenderContextBase::TurnOnToneMapping (the current
// scale chasing the goal). Checked against SDK 2013 and the leaked engine
// sources (facts only; the code is ours). The rules are in docs/study/hdr_bloom.md.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <vector>

namespace xs::hdr {

// the cvars of the exposure control (their Source defaults)
struct ToneSettings {
  int algorithm = 1;                 // mat_tonemap_algorithm: 1 = percentile (HL2), 0 = original (average)
  float percentBrightPixels = 2.f;   // mat_tonemap_percent_bright_pixels
  float percentTarget = 60.f;        // mat_tonemap_percent_target
  float minAvgLum = 3.f;             // mat_tonemap_min_avglum
  float manualRate = 1.f;            // mat_hdr_manual_tonemap_rate (env_tonemap_controller SetTonemapRate)
  float accelerateDown = 3.f;        // mat_accelerate_adjust_exposure_down
  float regionX = 0.9f, regionY = 0.85f;  // mat_exposure_center_region_x / _y: the metered centre
};

// one histogram bin: the luminance range [minLum, maxLum] and the pixels in it
struct LumBin {
  float minLum = 0.f, maxLum = 0.f;
  int pixels = 0;
};

class ToneMapper {
 public:
  ToneMapper();

  // the histogram of a metered frame: `lum` is one byte per texel holding
  // 255 * L^(1/2.2) of the linear luminance L (0.2125 R + 0.7154 G + 0.0721 B,
  // luminance_compare_ps2x), w x h texels row by row. Only the centre
  // (regionX x regionY of the frame) counts, as Source's occlusion queries.
  // The bins follow the algorithm (17 ranges: pow(i/16, 1.5); 31: a log ramp),
  // the last one is the "every pixel" range.
  void Measure(const uint8_t* lum, int w, int h, const ToneSettings& s);
  bool HasData() const { return measured_; }
  const std::vector<LumBin>& Bins() const { return bins_; }

  // FindLocationOfPercentBrightPixels (algorithm 1): the luminance below which
  // all but `percent` % of the pixels lie, interpolated inside its bin; when
  // that bin also holds snapTarget % (>= 0) the target itself is returned (the
  // "sticky bin"). -1: no data.
  float LocationOfPercentBrightPixels(float percent, float snapTarget = -1.f) const;

  // GetTargetTonemapScalar: the scale that brings the frame to the target, given
  // the scale the frame was drawn with (algorithm 1 multiplies by it)
  float TargetScalar(const ToneSettings& s, float lastScale, bool idealForDebug = false) const;

  // SetToneMapScale: the clamped target goes into a 10-frame window; once it is
  // full the goal is the window's V-weighted average (|i - 5| / 5), clamped
  void PushTarget(float target, float minExposure, float maxExposure);

  // TurnOnToneMapping: the current scale moves toward the goal by
  // rate * dt (rate = mat_hdr_manual_tonemap_rate, x2 for algorithm 1, up to
  // mat_accelerate_adjust_exposure_down x faster when over-exposed); algorithm
  // 1 moves at most 1/64 of the gap per frame. Returns the current scale.
  float Advance(float dt, const ToneSettings& s);

  // ResetToneMappingScale / ResetToneMapping: the scale jumps to `value`, the
  // goal back to 1, the window empties
  void Reset(float value);
  // a forced scale (mat_force_tonemap_scale > 0, mat_fullbright): set at once
  void Force(float value);

  float Current() const { return cur_; }
  float Goal() const { return goal_; }

 private:
  void BuildRanges(int algorithm);

  std::vector<LumBin> bins_;
  int algorithm_ = -1;
  int fullPixels_ = 0;  // the metered rectangle's pixels before the centre crop (algorithm 0 uses it)
  bool measured_ = false;
  float window_[10];
  int inAverage_ = 0;
  float cur_ = 1.f, goal_ = 1.f;
};

// GetBloomAmount: the bloom scale follows the target by `rate` of the gap per
// frame (mat_bloomamount_rate 0.05), starting from 1
class BloomAmount {
 public:
  float Update(float target, float rate) {
    cur_ = target * rate + (1.f - rate) * cur_;
    return cur_;
  }
  void Reset() { cur_ = 1.f; }

 private:
  float cur_ = 1.f;
};

}  // namespace xs::hdr
