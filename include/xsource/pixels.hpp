// xsource: pixel texture decoding (goldsrc MIP -> RGBA; WAD3 archives)
// Moololog documented publicly (Quake/HL modding). Written from scratch.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace xs {

struct ImageRgba {
  int32_t w = 0, h = 0;
  std::vector<uint8_t> pixels; // RGBA, w*h*4
  bool hasTransparency = false;
  bool mipmaps = false;  // the renderer builds and samples a mip chain (world/model materials)
  // a mip chain built ahead of time (build 0023: the pool builds it while the
  // map loads); a renderer uses it instead of calling BuildMipChain itself
  std::vector<ImageRgba> mipChain;
};

// the mip chain below a base image: each level half the previous (at least 1),
// a 2x2 box filter (the odd last row/column folds into its neighbour); ends at 1x1
void BuildMipChain(const ImageRgba& base, std::vector<ImageRgba>& below);
// how many levels a w x h image has with its chain (1 + floor(log2(max)))
int MipLevelCount(int w, int h);

// IEEE 754 half precision (the RGBA16F textures: HDR lightmaps and skies);
// round to nearest even, overflow to infinity, NaN kept, subnormals kept
uint16_t FloatToHalf(float f);
float HalfToFloat(uint16_t h);

// // Decode one GoldSrc/HL miptex (header 40 bytes + mips + 768-byte palette).
// `bytes[fileSize..]` = whole .bsp/.wad blob; `mipOff` = offset of the miptex
// structure inside `bytes`. Indices: palette entry 255 is index-tested (transparent)
// for miptex with flags & 0x04 (transparent flag).
bool MipTexToRgba(const uint8_t* bytes, size_t fileSize, size_t mipOff, ImageRgba& out);

} // namespace xs
