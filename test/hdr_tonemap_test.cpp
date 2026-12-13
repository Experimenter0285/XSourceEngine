// xsource: tests of the HDR exposure control (Source's viewpostprocess.cpp rules)
// and the half-float helpers. No game data.
#include <cmath>
#include <cstdio>
#include <vector>

#include "xsource/hdr_tonemap.hpp"
#include "xsource/pixels.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

// a w x h meter where `bright` texels have linear luminance lb and the rest ld
std::vector<uint8_t> Meter(int w, int h, int bright, float lb, float ld) {
  std::vector<uint8_t> v((size_t)w * h);
  const uint8_t eb = (uint8_t)std::lround(255.f * std::pow(lb, 1.f / 2.2f));
  const uint8_t ed = (uint8_t)std::lround(255.f * std::pow(ld, 1.f / 2.2f));
  for (int i = 0; i < w * h; i++) v[(size_t)i] = i < bright ? eb : ed;
  return v;
}
}  // namespace

int main() {
  using namespace xs;
  // half floats: exact values, rounding, specials
  CHECK(FloatToHalf(1.f) == 0x3C00, "1.0 -> 0x3C00");
  CHECK(FloatToHalf(0.5f) == 0x3800, "0.5 -> 0x3800");
  CHECK(FloatToHalf(-2.f) == 0xC000, "-2 -> 0xC000");
  CHECK(FloatToHalf(65504.f) == 0x7BFF, "max half");
  CHECK(FloatToHalf(1e6f) == 0x7C00, "overflow -> inf");
  CHECK(FloatToHalf(0.f) == 0, "zero");
  CHECK(HalfToFloat(0x3C00) == 1.f, "0x3C00 -> 1");
  CHECK(HalfToFloat(0x0001) > 0.f && HalfToFloat(0x0001) < 1e-7f, "smallest subnormal");
  for (float f : {0.1f, 0.333f, 1.7f, 16.f, 3.14159f, 0.0004f}) {
    const float back = HalfToFloat(FloatToHalf(f));
    CHECK(Near(back, f, f * 0.001f), "half round trip within 0.1 %");
  }

  hdr::ToneSettings s;  // algorithm 1, 2 % bright pixels to 60 %, min avg 3 %
  hdr::ToneMapper tm;
  // the 16 + 1 ranges: pow(i/16, 1.5), the last one counts all
  tm.Measure(nullptr, 0, 0, s);
  CHECK(tm.Bins().size() == 17, "algorithm 1 has 17 ranges");
  CHECK(Near(tm.Bins()[1].minLum, std::pow(1.f / 16.f, 1.5f), 1e-6f), "range 1 starts at (1/16)^1.5");
  CHECK(Near(tm.Bins()[15].maxLum, 1.f, 1e-6f), "range 15 ends at 1");
  CHECK(!tm.HasData(), "no data without a meter");
  CHECK(Near(tm.TargetScalar(s, 1.f), 1.f, 1e-5f), "no data: as if on target (60 % / 60 %)");

  // a uniform frame at linear 0.6 (inside the target's own bin): sticky, x1
  {
    std::vector<uint8_t> m = Meter(64, 64, 0, 0.f, 0.6f);
    tm.Measure(m.data(), 64, 64, s);
    CHECK(tm.HasData(), "measured");
    CHECK(tm.Bins().back().pixels > 0, "the last range counts the metered pixels");
    const float t = tm.TargetScalar(s, 1.f);
    CHECK(Near(t, 1.f, 1e-4f), "a frame on target keeps the scale");
    CHECK(Near(tm.TargetScalar(s, 1.5f), 1.5f, 1e-4f), "the target multiplies the last scale");
  }
  // a dark frame (all at 0.05): the 2 % border is in a low bin, the scale grows
  {
    std::vector<uint8_t> m = Meter(64, 64, 0, 0.f, 0.05f);
    tm.Measure(m.data(), 64, 64, s);
    const float loc = tm.LocationOfPercentBrightPixels(2.f);
    CHECK(loc > 0.03f && loc < 0.09f, "dark frame: the 2 % border near 0.05");
    const float t = tm.TargetScalar(s, 1.f);
    CHECK(t > 5.f, "dark frame: brighten");
  }
  // a frame with 10 % at full white: the brightest 2 % sit in the top bin
  {
    std::vector<uint8_t> m = Meter(100, 100, 1000, 1.f, 0.2f);
    tm.Measure(m.data(), 100, 100, s);
    const float loc = tm.LocationOfPercentBrightPixels(2.f);
    CHECK(loc > 0.83f && loc <= 1.f, "white sky: the border in the top bin");
    const float t = tm.TargetScalar(s, 1.f);
    CHECK(t < 1.f, "white sky: darken");
  }
  // the centre crop: bright texels only at the left edge do not count
  {
    std::vector<uint8_t> m((size_t)100 * 100, (uint8_t)std::lround(255.f * std::pow(0.6f, 1.f / 2.2f)));
    for (int y = 0; y < 100; y++)
      for (int x = 0; x < 4; x++) m[(size_t)y * 100 + x] = 255;
    tm.Measure(m.data(), 100, 100, s);
    int topBin = tm.Bins()[15].pixels;
    CHECK(topBin == 0, "edge texels outside the 90 % centre are not metered");
  }

  // the moving average: 10 targets, V weights, then clamped
  {
    hdr::ToneMapper a;
    a.Reset(1.f);
    for (int i = 0; i < 9; i++) a.PushTarget(2.f, 0.5f, 2.f);
    CHECK(Near(a.Goal(), 2.f, 1e-6f), "before the window is full the goal is the last target");
    a.PushTarget(4.f, 0.5f, 2.f);
    CHECK(Near(a.Goal(), 2.f, 1e-6f), "full window: weighted average clamped to the max");
    hdr::ToneMapper b;
    for (int i = 0; i < 10; i++) b.PushTarget(i == 9 ? 1.5f : 1.f, 0.f, 10.f);
    // weights |i-5|/5: the last (i = 9) weighs 0.8 of the sum 5
    CHECK(Near(b.Goal(), 1.f + 0.5f * 0.8f / 5.f, 1e-5f), "the V weights");
  }
  // the adaptation: algorithm 1 moves at most 1/64 of the gap per frame
  {
    hdr::ToneMapper c;
    c.Reset(1.f);
    c.PushTarget(2.f, 0.5f, 2.f);  // goal 2
    const float cur = c.Advance(1.f, s);
    CHECK(Near(cur, 1.f + (2.f - 1.f) / 64.f, 1e-5f), "1/64 of the gap per frame at most");
    hdr::ToneSettings s0 = s;
    s0.algorithm = 0;
    hdr::ToneMapper d;
    d.Reset(1.f);
    d.PushTarget(2.f, 0.5f, 2.f);
    const float cur0 = d.Advance(0.1f, s0);  // rate 1 * 0.1 s
    CHECK(Near(cur0, 1.1f, 1e-5f), "algorithm 0: rate x dt");
    hdr::ToneMapper e;
    e.Reset(2.f);
    e.PushTarget(0.5f, 0.5f, 2.f);  // over-exposed: faster down
    const float down = e.Advance(0.1f, s0);
    CHECK(Near(down, 2.f - 1.5f * 0.3f, 1e-4f), "over-exposed: up to 3x faster");
  }
  // algorithm 0: the 31 log ranges, a fixed point of 0.15 / mean
  {
    hdr::ToneSettings s0 = s;
    s0.algorithm = 0;
    hdr::ToneMapper o;
    std::vector<uint8_t> m = Meter(50, 50, 0, 0.f, 0.3f);
    o.Measure(m.data(), 50, 50, s0);
    CHECK(o.Bins().size() == 31, "algorithm 0 has 31 ranges");
    const float t = o.TargetScalar(s0, 1.f);
    CHECK(t > 0.3f && t < 0.7f, "algorithm 0: about 0.15 / 0.3");
  }
  // the bloom amount follows its target by 5 % a frame
  {
    hdr::BloomAmount b;
    float v = 0.f;
    for (int i = 0; i < 200; i++) v = b.Update(0.4f, 0.05f);
    CHECK(Near(v, 0.4f, 1e-3f), "bloom amount converges");
  }

  if (g_fail) {
    std::printf("%d failure(s)\n", g_fail);
    return 1;
  }
  std::printf("hdr tonemap: all checks passed\n");
  return 0;
}
