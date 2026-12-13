#include <algorithm>
#include <cstring>
// xsource: WAD3 miptex -> RGBA (implementation; kept for the Half-Life fonts)
// Written from scratch. Documentation: Quake/HL modding docs. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/pixels.hpp"

namespace xs {

bool MipTexToRgba(const uint8_t* bytes, size_t fileSize, size_t mipOff, ImageRgba& out) {
  out = ImageRgba{};
  if (!bytes || mipOff + 40 > fileSize) return false;

  // header: name[16], width u32, height u32, offsets[4] u32
  auto u32at = [&](size_t pos) -> uint32_t {
    return (uint32_t)bytes[pos] | ((uint32_t)bytes[pos + 1] << 8) |
           ((uint32_t)bytes[pos + 2] << 16) | ((uint32_t)bytes[pos + 3] << 24);
  };
  int32_t w = (int32_t)u32at(mipOff + 16);
  int32_t h = (int32_t)u32at(mipOff + 20);
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
  uint32_t mip0 = u32at(mipOff + 24);
  if (mip0 == 0) return false; // texture lives in a wad / no pixels
  size_t pixOff = mipOff + mip0;
  size_t needed = (size_t)w * h * 1.25; // mip0 + 1/4 + 1/16 + 1/64 = 1.328
  // precise: mip0 + w*h/4 + w*h/16 + w*h/64
  needed = (size_t)w * h + (size_t)w * h / 4 + (size_t)w * h / 16 + (size_t)w * h / 64;
  if (pixOff + needed + 2 + 768 > fileSize) return false;

  // palette: 2-byte id (0x0B01) then 768 bytes (256 * RGB)
  size_t palOff = pixOff + needed + 2;
  out.w = w;
  out.h = h;
  out.pixels.resize((size_t)w * h * 4);
  bool anyTransparent = false;
  for (int i = 0; i < w * h; i++) {
    uint8_t idx = bytes[pixOff + (size_t)i];
    size_t p = (size_t)i * 4;
    out.pixels[p + 0] = bytes[palOff + (size_t)idx * 3 + 0];
    out.pixels[p + 1] = bytes[palOff + (size_t)idx * 3 + 1];
    out.pixels[p + 2] = bytes[palOff + (size_t)idx * 3 + 2];
    if (idx == 255) {
      out.pixels[p + 3] = 0;
      anyTransparent = true;
    } else {
      out.pixels[p + 3] = 255;
    }
  }
  out.hasTransparency = anyTransparent;
  return true;
}

int MipLevelCount(int w, int h) {
  int n = 1;
  for (int m = std::max(w, h); m > 1; m >>= 1) n++;
  return n;
}

void BuildMipChain(const ImageRgba& base, std::vector<ImageRgba>& below) {
  below.clear();
  const ImageRgba* src = &base;
  while (src->w > 1 || src->h > 1) {
    ImageRgba d;
    d.w = std::max(1, src->w / 2);
    d.h = std::max(1, src->h / 2);
    d.hasTransparency = base.hasTransparency;
    d.pixels.resize((size_t)d.w * d.h * 4);
    for (int y = 0; y < d.h; y++)
      for (int x = 0; x < d.w; x++) {
        const int x0 = std::min(x * 2, src->w - 1), x1 = std::min(x * 2 + 1, src->w - 1);
        const int y0 = std::min(y * 2, src->h - 1), y1 = std::min(y * 2 + 1, src->h - 1);
        for (int c = 0; c < 4; c++) {
          const auto px = [&](int xx, int yy) { return (int)src->pixels[((size_t)yy * src->w + xx) * 4 + c]; };
          d.pixels[((size_t)y * d.w + x) * 4 + c] =
              (uint8_t)((px(x0, y0) + px(x1, y0) + px(x0, y1) + px(x1, y1) + 2) / 4);
        }
      }
    below.push_back(std::move(d));
    src = &below.back();
  }
}

uint16_t FloatToHalf(float f) {
  uint32_t x;
  std::memcpy(&x, &f, 4);
  const uint32_t sign = (x >> 16) & 0x8000u;
  const uint32_t absx = x & 0x7FFFFFFFu;
  if (absx >= 0x7F800000u)  // inf or NaN (a NaN keeps a payload bit)
    return (uint16_t)(sign | 0x7C00u | (absx > 0x7F800000u ? 0x200u : 0u));
  if (absx >= 0x477FF000u) return (uint16_t)(sign | 0x7C00u);  // rounds past 65504: inf
  if (absx < 0x38800000u) {  // below the smallest normal half: subnormal or zero
    if (absx < 0x33000000u) return (uint16_t)sign;
    const uint32_t mant = (absx & 0x7FFFFFu) | 0x800000u;
    const int shift = 126 - (int)(absx >> 23);  // 14..24
    uint32_t h = mant >> shift;
    const uint32_t rem = mant & ((1u << shift) - 1u), half = 1u << (shift - 1);
    if (rem > half || (rem == half && (h & 1u))) h++;
    return (uint16_t)(sign | h);
  }
  // normal: rebias the exponent (127 -> 15), round the 13 dropped mantissa bits
  uint32_t h = ((absx - 0x38000000u) >> 13);
  const uint32_t rem = absx & 0x1FFFu;
  if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) h++;
  return (uint16_t)(sign | h);
}

float HalfToFloat(uint16_t h) {
  const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
  uint32_t exp = (h >> 10) & 0x1Fu, mant = h & 0x3FFu, x;
  if (exp == 0) {
    if (mant == 0) {
      x = sign;
    } else {  // subnormal: normalise
      int e = -1;
      do { e++; mant <<= 1; } while (!(mant & 0x400u));
      x = sign | ((uint32_t)(127 - 15 - e) << 23) | ((mant & 0x3FFu) << 13);
    }
  } else if (exp == 31) {
    x = sign | 0x7F800000u | (mant << 13);
  } else {
    x = sign | ((exp + 112u) << 23) | (mant << 13);
  }
  float f;
  std::memcpy(&f, &x, 4);
  return f;
}

} // namespace xs
