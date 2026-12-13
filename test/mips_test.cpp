// The mip chain of the renderers: sizes down to 1x1 (non-square, odd), the 2x2
// box average. Synthetic images only. SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cstdio>
#include <vector>

#include "xsource/pixels.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
}  // namespace

int main() {
  xs::ImageRgba img;
  img.w = 4;
  img.h = 2;
  img.pixels.assign(4 * 2 * 4, 0);
  // the left 2x2 block white, the right one black
  for (int y = 0; y < 2; y++)
    for (int x = 0; x < 2; x++)
      for (int c = 0; c < 4; c++) img.pixels[((size_t)y * 4 + x) * 4 + c] = 255;
  std::vector<xs::ImageRgba> chain;
  xs::BuildMipChain(img, chain);
  Check(chain.size() == 2 && chain[0].w == 2 && chain[0].h == 1 && chain[1].w == 1 && chain[1].h == 1,
        "4x2 -> 2x1 -> 1x1");
  Check(chain.size() == 2 && chain[0].pixels[0] == 255 && chain[0].pixels[4] == 0, "a 2x2 block averages to one texel");
  Check(chain.size() == 2 && chain[1].pixels[0] == 128, "the last level is the average of all");
  Check(xs::MipLevelCount(4, 2) == 3 && xs::MipLevelCount(1, 1) == 1 && xs::MipLevelCount(512, 256) == 10,
        "the level count is 1 + log2 of the larger side");
  xs::ImageRgba odd;
  odd.w = 3;
  odd.h = 3;
  odd.pixels.assign(3 * 3 * 4, 100);
  xs::BuildMipChain(odd, chain);
  Check(chain.size() == 1 && chain[0].w == 1 && chain[0].h == 1 && chain[0].pixels[0] == 100,
        "an odd size halves down (3 -> 1) and keeps a flat colour");
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
