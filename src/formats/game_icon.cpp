// xsource: the game's window icon decoder (see game_icon.hpp).
// The .ico layout, the BITMAPINFOHEADER fields and the 1-bit AND mask are
// documented public formats; the code is written from scratch.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/game_icon.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xs {

namespace {

void Fail(std::string* err, const char* msg) {
  if (err) *err = msg;
}

uint16_t U16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t U32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
int32_t I32(const uint8_t* p) { return (int32_t)U32(p); }

// A DIB inside an .ico: the BITMAPINFOHEADER height counts the XOR image plus
// the 1-bit AND mask, so it is twice the icon height. A standalone BMP counts
// the height once (`heightDiv` = 1).
struct Dib {
  int w = 0, h = 0;
  int bpp = 0;
  bool topDown = false;
  size_t palette = 0;       // first RGBQUAD
  size_t paletteCount = 0;  // RGBQUAD entries
  size_t pixels = 0;        // first XOR scan line
};

bool ReadDib(const uint8_t* d, size_t n, size_t at, int heightDiv, Dib& out) {
  if (at > n || n - at < 40) return false;
  const uint32_t headerSize = U32(d + at);
  if (headerSize < 40 || n - at < headerSize) return false;
  const int32_t bw = I32(d + at + 4);
  const int32_t bh = I32(d + at + 8);
  const uint16_t planes = U16(d + at + 12);
  const uint16_t bpp = U16(d + at + 14);
  const uint32_t compression = U32(d + at + 16);
  if (planes != 1 || compression != 0 || bw <= 0 || bh == 0) return false;
  // a window icon never needs to be bigger than this; refuse a hostile header
  // before it can size an allocation
  if (bw > 1024 || (bh < 0 ? -bh : bh) > 2048) return false;
  int h = bh < 0 ? -bh : bh;
  if (h % heightDiv != 0) return false;
  h /= heightDiv;
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return false;
  const uint32_t used = U32(d + at + 32);
  size_t paletteCount = 0;
  if (bpp <= 8) {
    paletteCount = used ? used : ((size_t)1 << bpp);
    if (paletteCount > 256) paletteCount = 256;
  }
  out.w = bw;
  out.h = h;
  out.bpp = bpp;
  out.topDown = bh < 0;
  out.palette = at + headerSize;
  out.paletteCount = paletteCount;
  out.pixels = out.palette + paletteCount * 4;
  return out.pixels <= n && paletteCount * 4 <= n - out.palette;
}

// The XOR image, then the 1-bit AND mask whose set bits are transparent.
// `maskAt` = 0 when the format has no mask (a standalone BMP).
bool DecodeDib(const uint8_t* d, size_t n, const Dib& dib, size_t maskAt, ImageRgba& out,
               std::string* err) {
  const size_t rowBytes = ((size_t)dib.w * dib.bpp + 31) / 32 * 4;
  if (dib.pixels > n || rowBytes > n - dib.pixels ||
      rowBytes * (size_t)dib.h > n - dib.pixels) {
    Fail(err, "icon: pixel data cut short");
    return false;
  }
  ImageRgba img;
  img.w = dib.w;
  img.h = dib.h;
  img.pixels.assign((size_t)dib.w * (size_t)dib.h * 4, 255);
  bool anyAlpha = false;
  for (int y = 0; y < dib.h; y++) {
    const int src = dib.topDown ? y : dib.h - 1 - y;
    const uint8_t* row = d + dib.pixels + (size_t)src * rowBytes;
    uint8_t* dst = img.pixels.data() + (size_t)y * (size_t)dib.w * 4;
    for (int x = 0; x < dib.w; x++) {
      uint8_t r = 0, g = 0, b = 0, a = 255;
      switch (dib.bpp) {
        case 32:
          b = row[x * 4 + 0];
          g = row[x * 4 + 1];
          r = row[x * 4 + 2];
          a = row[x * 4 + 3];
          if (a) anyAlpha = true;
          break;
        case 24:
          b = row[x * 3 + 0];
          g = row[x * 3 + 1];
          r = row[x * 3 + 2];
          break;
        default: {
          const int bit = x * dib.bpp;
          int index = 0;
          if (dib.bpp == 8) index = row[bit >> 3];
          else if (dib.bpp == 4) index = (row[bit >> 3] >> ((bit & 7) ? 0 : 4)) & 0xf;
          else index = (row[bit >> 3] >> (7 - (bit & 7))) & 1;
          if ((size_t)index < dib.paletteCount) {
            const uint8_t* c = d + dib.palette + (size_t)index * 4;
            b = c[0];
            g = c[1];
            r = c[2];
          }
          break;
        }
      }
      dst[x * 4 + 0] = r;
      dst[x * 4 + 1] = g;
      dst[x * 4 + 2] = b;
      dst[x * 4 + 3] = a;
    }
  }
  // A 32-bpp icon with real alpha ignores the mask (shipped masks are often all
  // zero); without alpha the AND mask is the only transparency information.
  if (maskAt && !(dib.bpp == 32 && anyAlpha)) {
    const size_t maskRow = (((size_t)dib.w + 31) / 32) * 4;
    if (maskAt > n || maskRow > n - maskAt || maskRow * (size_t)dib.h > n - maskAt) {
      Fail(err, "icon: transparency mask cut short");
      return false;
    }
    for (int y = 0; y < dib.h; y++) {
      const int src = dib.topDown ? y : dib.h - 1 - y;
      const uint8_t* row = d + maskAt + (size_t)src * maskRow;
      uint8_t* dst = img.pixels.data() + (size_t)y * (size_t)dib.w * 4;
      for (int x = 0; x < dib.w; x++)
        if (row[x >> 3] & (0x80 >> (x & 7))) dst[x * 4 + 3] = 0;
    }
  }
  for (size_t k = 3; k < img.pixels.size(); k += 4)
    if (img.pixels[k] != 255) {
      img.hasTransparency = true;
      break;
    }
  out = std::move(img);
  return true;
}

bool PngSignature(const uint8_t* p, size_t n) {
  static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  return n >= 8 && std::equal(kSig, kSig + 8, p);
}

}  // namespace

bool DecodeIco(const uint8_t* bytes, size_t size, int wantSize, ImageRgba& out,
               std::string* err) {
  if (!bytes || size < 6) {
    Fail(err, "ico: file too short");
    return false;
  }
  if (U16(bytes) != 0 || U16(bytes + 2) != 1) {
    Fail(err, "ico: bad directory header");
    return false;
  }
  const int count = U16(bytes + 4);
  if (count <= 0 || count > 512) {
    Fail(err, "ico: no entries");
    return false;
  }
  struct Candidate {
    size_t off = 0, end = 0;
    int w = 0, h = 0, bpp = 0;
    long long score = 0;
  };
  std::vector<Candidate> candidates;
  for (int i = 0; i < count; i++) {
    const size_t entry = 6 + (size_t)i * 16;
    if (entry + 16 > size) break;
    Candidate c;
    c.w = bytes[entry] ? bytes[entry] : 256;      // 0 means 256 in the entry
    c.h = bytes[entry + 1] ? bytes[entry + 1] : 256;
    c.bpp = U16(bytes + entry + 6);
    const size_t sz = U32(bytes + entry + 8);
    c.off = U32(bytes + entry + 12);
    if (c.off > size || sz > size - c.off || sz < 40) continue;
    c.end = c.off + sz;
    if (PngSignature(bytes + c.off, c.end - c.off)) continue;  // no PNG decoder here
    if (c.w <= 0 || c.h <= 0) continue;
    if (wantSize > 0) {
      const int dw = c.w > wantSize ? c.w - wantSize : wantSize - c.w;
      const int dh = c.h > wantSize ? c.h - wantSize : wantSize - c.h;
      c.score = -(long long)(dw + dh) * 1000000 + (long long)c.bpp * 1000 + (long long)c.w * c.h;
    } else {
      // the biggest image, then the most colour depth (true alpha wins)
      c.score = (long long)c.w * c.h * 256 + c.bpp;
    }
    candidates.push_back(c);
  }
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
  std::string why = "ico: no decodable image";
  for (const Candidate& c : candidates) {
    Dib dib;
    if (!ReadDib(bytes, c.end, c.off, 2, dib)) continue;
    const size_t rowBytes = ((size_t)dib.w * dib.bpp + 31) / 32 * 4;
    const size_t maskAt = dib.pixels + rowBytes * (size_t)dib.h;
    if (DecodeDib(bytes, c.end, dib, maskAt, out, err)) return true;
    why = err && !err->empty() ? *err : why;
  }
  Fail(err, why.c_str());
  return false;
}

bool DecodeBmp(const uint8_t* bytes, size_t size, ImageRgba& out, std::string* err) {
  if (!bytes || size < 14 + 40) {
    Fail(err, "bmp: file too short");
    return false;
  }
  if (bytes[0] != 'B' || bytes[1] != 'M') {
    Fail(err, "bmp: bad signature");
    return false;
  }
  Dib dib;
  if (!ReadDib(bytes, size, 14, 1, dib)) {
    Fail(err, "bmp: unsupported bitmap header");
    return false;
  }
  const size_t pixels = U32(bytes + 10);
  if (pixels < dib.palette || pixels > size) {
    Fail(err, "bmp: bad pixel offset");
    return false;
  }
  dib.pixels = pixels;
  return DecodeDib(bytes, size, dib, 0, out, err);
}

bool DecodeGameIcon(const uint8_t* bytes, size_t size, ImageRgba& out, std::string* err) {
  if (!bytes) return false;
  if (size >= 2 && bytes[0] == 'B' && bytes[1] == 'M') return DecodeBmp(bytes, size, out, err);
  return DecodeIco(bytes, size, 0, out, err);
}

}  // namespace xs
