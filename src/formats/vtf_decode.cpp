// xsource: VTF pixel decoding (P4 stage 3): DXT1/3/5 and uncompressed formats
// to RGBA8. Block layouts follow the public DXT/BC specification. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstring>

#include "xsource/io.hpp"
#include "xsource/vtf.hpp"

namespace xs::vtf {

namespace {

// 5-6-5 colour expanded to 8 bits per channel (bit replication)
void Expand565(uint16_t c, uint8_t rgb[3]) {
  uint8_t r5 = (uint8_t)((c >> 11) & 31), g6 = (uint8_t)((c >> 5) & 63), b5 = (uint8_t)(c & 31);
  rgb[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
  rgb[1] = (uint8_t)((g6 << 2) | (g6 >> 4));
  rgb[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
}

// colour block shared by DXT1 (with optional 1-bit alpha) and DXT3/5
void DecodeColorBlock(const uint8_t* block, bool allowThreeColor, uint8_t rgba[16 * 4],
                      bool& anyTransparent) {
  const uint16_t c0 = io::u16at(block), c1 = io::u16at(block + 2);
  const uint32_t indices = io::u32at(block + 4);
  uint8_t pal[4][4];  // rgba
  Expand565(c0, pal[0]);
  Expand565(c1, pal[1]);
  pal[0][3] = pal[1][3] = 255;
  const bool fourColor = !allowThreeColor || c0 > c1;
  for (int k = 0; k < 3; k++) {
    if (fourColor) {
      pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
      pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
    } else {
      pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
      pal[3][k] = 0;  // transparent black
    }
  }
  pal[2][3] = 255;
  pal[3][3] = fourColor ? 255 : 0;
  anyTransparent = !fourColor;
  for (int i = 0; i < 16; i++) {
    const int idx = (int)((indices >> (2 * i)) & 3);
    std::memcpy(rgba + 4 * i, pal[idx], 4);
  }
}

}  // namespace

void DecodeDxt1Block(const uint8_t* block, uint8_t rgba[16 * 4], bool& anyTransparent) {
  DecodeColorBlock(block, /*allowThreeColor=*/true, rgba, anyTransparent);
}

void DecodeDxt3Block(const uint8_t* block, uint8_t rgba[16 * 4]) {
  bool unused = false;
  // DXT3/5 colour part is always in four-colour mode
  DecodeColorBlock(block + 8, /*allowThreeColor=*/false, rgba, unused);
  // explicit 4-bit alpha: 16 nibbles, pixel i in nibble i (low nibble first)
  for (int i = 0; i < 16; i++) {
    uint8_t nib = (uint8_t)((block[i / 2] >> ((i & 1) * 4)) & 15);
    rgba[4 * i + 3] = (uint8_t)(nib * 17);
  }
}

void DecodeDxt5Block(const uint8_t* block, uint8_t rgba[16 * 4]) {
  bool unused = false;
  DecodeColorBlock(block + 8, /*allowThreeColor=*/false, rgba, unused);
  // interpolated alpha: two endpoints + sixteen 3-bit indices in 48 bits
  const uint8_t a0 = block[0], a1 = block[1];
  uint8_t pal[8];
  pal[0] = a0;
  pal[1] = a1;
  if (a0 > a1) {
    for (int k = 1; k <= 6; k++)
      pal[k + 1] = (uint8_t)(((7 - k) * a0 + k * a1) / 7);
  } else {
    for (int k = 1; k <= 4; k++)
      pal[k + 1] = (uint8_t)(((5 - k) * a0 + k * a1) / 5);
    pal[6] = 0;
    pal[7] = 255;
  }
  uint64_t bits = 0;
  for (int b = 0; b < 6; b++) bits |= (uint64_t)block[2 + b] << (8 * b);
  for (int i = 0; i < 16; i++) {
    const int idx = (int)((bits >> (3 * i)) & 7);
    rgba[4 * i + 3] = pal[idx];
  }
}

bool DecodeHighResMip(const uint8_t* data, size_t size, const Info& info, int level,
                      int frame, int face, ImageRgba& out, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err) *err = msg;
    return false;
  };
  const int w = MipDim(info.width, level), h = MipDim(info.height, level);
  size_t off = 0, bytes = 0;
  if (!HighResSliceOffset(info, level, frame, face, 0, off, bytes))
    return fail("mip/frame/face out of range");
  if (off + bytes > size) return fail("slice beyond end of data");
  const uint8_t* src = data + off;

  out.w = w;
  out.h = h;
  out.pixels.assign((size_t)w * h * 4, 0);
  out.hasTransparency = false;
  uint8_t* dst = out.pixels.data();

  switch (info.highFormat) {
    case Format::DXT1:
    case Format::DXT1_ONEBITALPHA:
    case Format::DXT3:
    case Format::DXT5: {
      const bool dxt1 = info.highFormat == Format::DXT1 ||
                        info.highFormat == Format::DXT1_ONEBITALPHA;
      const size_t blockBytes = dxt1 ? 8 : 16;
      const int bw = (w + 3) / 4, bh = (h + 3) / 4;
      uint8_t blk[16 * 4];
      for (int by = 0; by < bh; by++) {
        for (int bx = 0; bx < bw; bx++) {
          const uint8_t* b = src + ((size_t)by * bw + bx) * blockBytes;
          bool transparent = false;
          if (dxt1) DecodeDxt1Block(b, blk, transparent);
          else if (info.highFormat == Format::DXT3) DecodeDxt3Block(b, blk);
          else DecodeDxt5Block(b, blk);
          if (transparent) out.hasTransparency = true;
          for (int py = 0; py < 4; py++) {
            for (int px = 0; px < 4; px++) {
              const int x = bx * 4 + px, y = by * 4 + py;
              if (x >= w || y >= h) continue;
              std::memcpy(dst + 4 * ((size_t)y * w + x), blk + 4 * (py * 4 + px), 4);
            }
          }
        }
      }
      break;
    }
    case Format::RGBA8888:
    case Format::BGRA8888:
    case Format::BGRX8888:
    case Format::RGB888:
    case Format::BGR888: {
      const Format f = info.highFormat;
      const int bpp = (f == Format::RGB888 || f == Format::BGR888) ? 3 : 4;
      const bool bgr = f == Format::BGRA8888 || f == Format::BGRX8888 ||
                       f == Format::BGR888;
      const bool noAlpha = f == Format::BGRX8888 || f == Format::RGB888 || f == Format::BGR888;
      for (size_t i = 0; i < (size_t)w * h; i++) {
        const uint8_t* s = src + i * bpp;
        uint8_t* d = dst + 4 * i;
        d[0] = bgr ? s[2] : s[0];
        d[1] = s[1];
        d[2] = bgr ? s[0] : s[2];
        d[3] = noAlpha ? 255 : s[3];
        if (d[3] != 255) out.hasTransparency = true;
      }
      break;
    }
    case Format::UV88: {
      // two signed bytes per texel (normal / distortion maps): kept as raw bytes
      // in R and G; B = 0, A = 255
      for (size_t i = 0; i < (size_t)w * h; i++) {
        uint8_t* d = dst + 4 * i;
        d[0] = src[2 * i];
        d[1] = src[2 * i + 1];
        d[2] = 0;
        d[3] = 255;
      }
      break;
    }
    default:
      return fail("format not decoded yet");
  }
  return true;
}

bool DecodeHighResMipFloat(const uint8_t* data, size_t size, const Info& info, int level, int frame,
                           int face, std::vector<float>& rgba, int& w, int& h, std::string* err) {
  w = MipDim(info.width, level);
  h = MipDim(info.height, level);
  const size_t n = (size_t)w * (size_t)h;
  if (info.highFormat == Format::RGBA16161616F || info.highFormat == Format::RGBA16161616) {
    size_t off = 0, bytes = 0;
    if (!HighResSliceOffset(info, level, frame, face, 0, off, bytes) || off + bytes > size || bytes < n * 8) {
      if (err) *err = "16-bit slice out of range";
      return false;
    }
    rgba.resize(n * 4);
    const uint8_t* src = data + off;
    const bool half = info.highFormat == Format::RGBA16161616F;
    for (size_t i = 0; i < n * 4; i++) {
      const uint16_t v = io::u16at(src + i * 2);
      rgba[i] = half ? HalfToFloat(v) : (float)v / 65535.f;
    }
    return true;
  }
  ImageRgba img;
  if (!DecodeHighResMip(data, size, info, level, frame, face, img, err)) return false;
  rgba.resize(n * 4);
  for (size_t i = 0; i < n * 4 && i < img.pixels.size(); i++) rgba[i] = img.pixels[i] / 255.f;
  return true;
}

}  // namespace xs::vtf
