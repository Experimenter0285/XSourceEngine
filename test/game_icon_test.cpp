// xsource: the game icon decoder tests (synthetic .ico / .bmp blobs only; no
// Valve content is committed to the repository).
#include <cstdio>
#include <cstring>
#include <vector>

#include "xsource/game_icon.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

void Put16(std::vector<uint8_t>& b, size_t at, uint16_t v) {
  b.at(at) = (uint8_t)v;
  b.at(at + 1) = (uint8_t)(v >> 8);
}
void Put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  for (int i = 0; i < 4; i++) b.at(at + i) = (uint8_t)(v >> (8 * i));
}

void PutBgra(std::vector<uint8_t>& d, uint32_t argb) {
  d.push_back((uint8_t)(argb & 255));          // B
  d.push_back((uint8_t)((argb >> 8) & 255));   // G
  d.push_back((uint8_t)((argb >> 16) & 255));  // R
  d.push_back((uint8_t)((argb >> 24) & 255));  // A
}

struct Entry {
  int w = 0, h = 0, bpp = 0;
  std::vector<uint8_t> dib;
};

std::vector<uint8_t> WrapIco(const std::vector<Entry>& entries) {
  const size_t dirSize = 6 + entries.size() * 16;
  std::vector<uint8_t> b(dirSize, 0);
  Put16(b, 0, 0);
  Put16(b, 2, 1);
  Put16(b, 4, (uint16_t)entries.size());
  size_t at = dirSize;
  for (size_t i = 0; i < entries.size(); i++) {
    const Entry& e = entries[i];
    const size_t de = 6 + i * 16;
    b[de] = (uint8_t)(e.w == 256 ? 0 : e.w);
    b[de + 1] = (uint8_t)(e.h == 256 ? 0 : e.h);
    Put16(b, de + 4, 1);  // planes
    Put16(b, de + 6, (uint16_t)e.bpp);
    Put32(b, de + 8, (uint32_t)e.dib.size());
    Put32(b, de + 12, (uint32_t)at);
    b.insert(b.end(), e.dib.begin(), e.dib.end());
    at += e.dib.size();
  }
  return b;
}

// A 32-bpp DIB entry; `topDown` holds 0xAARRGGBB pixels, row 0 first.
std::vector<uint8_t> Dib32(int w, int h, const std::vector<uint32_t>& topDown) {
  std::vector<uint8_t> d(40, 0);
  const size_t maskRow = ((size_t)w + 31) / 32 * 4;
  Put32(d, 0, 40);
  Put32(d, 4, (uint32_t)w);
  Put32(d, 8, (uint32_t)(2 * h));  // XOR image + AND mask
  Put16(d, 12, 1);
  Put16(d, 14, 32);
  Put32(d, 20, (uint32_t)((size_t)w * 4 * h + maskRow * h));
  for (int y = h - 1; y >= 0; y--)
    for (int x = 0; x < w; x++) PutBgra(d, topDown[(size_t)y * w + x]);
  d.insert(d.end(), maskRow * h, 0);
  return d;
}

// An 8-bpp DIB entry with a two-colour palette (red, green); indices row 0 first.
std::vector<uint8_t> Dib8(int w, int h, const std::vector<uint8_t>& topDown) {
  std::vector<uint8_t> d(40, 0);
  const size_t rowBytes = ((size_t)w * 8 + 31) / 32 * 4;
  const size_t maskRow = ((size_t)w + 31) / 32 * 4;
  Put32(d, 0, 40);
  Put32(d, 4, (uint32_t)w);
  Put32(d, 8, (uint32_t)(2 * h));
  Put16(d, 12, 1);
  Put16(d, 14, 8);
  Put32(d, 20, (uint32_t)(rowBytes * h + maskRow * h));
  Put32(d, 32, 2);  // biClrUsed
  PutBgra(d, 0xffff0000);  // index 0: red
  PutBgra(d, 0xff00ff00);  // index 1: green
  for (int y = h - 1; y >= 0; y--) {
    std::vector<uint8_t> row(rowBytes, 0);
    for (int x = 0; x < w; x++) row[(size_t)x] = topDown[(size_t)y * w + x];
    d.insert(d.end(), row.begin(), row.end());
  }
  d.insert(d.end(), maskRow * h, 0);
  return d;
}

void TestIco32() {
  const std::vector<uint32_t> px = {0xffff0000, 0x8000ff00,  // top: red, half green
                                    0xff0000ff, 0x00000000}; // bottom: blue, transparent
  auto ico = WrapIco({{2, 2, 32, Dib32(2, 2, px)}});
  xs::ImageRgba img;
  CHECK(xs::DecodeGameIcon(ico.data(), ico.size(), img), "32-bpp ico decodes");
  CHECK(img.w == 2 && img.h == 2, "32-bpp size");
  CHECK(img.pixels[0] == 255 && img.pixels[1] == 0 && img.pixels[2] == 0 && img.pixels[3] == 255,
        "top-left red opaque");
  CHECK(img.pixels[4] == 0 && img.pixels[5] == 255 && img.pixels[6] == 0 && img.pixels[7] == 128,
        "top-right green, alpha kept");
  CHECK(img.pixels[8] == 0 && img.pixels[9] == 0 && img.pixels[10] == 255, "bottom-left blue");
  CHECK(img.pixels[15] == 0, "bottom-right transparent");
  CHECK(img.hasTransparency, "transparency flagged");
}

void TestIcoPalette() {
  const std::vector<uint8_t> px = {0, 1, 1, 0};  // top: red, green; bottom: green, red
  auto ico = WrapIco({{2, 2, 8, Dib8(2, 2, px)}});
  xs::ImageRgba img;
  CHECK(xs::DecodeIco(ico.data(), ico.size(), 0, img), "8-bpp palette ico decodes");
  CHECK(img.w == 2 && img.h == 2, "8-bpp size");
  CHECK(img.pixels[0] == 255 && img.pixels[1] == 0 && img.pixels[2] == 0, "palette index 0 is red");
  CHECK(img.pixels[4] == 0 && img.pixels[5] == 255 && img.pixels[6] == 0, "palette index 1 is green");
  CHECK(img.pixels[8] == 0 && img.pixels[9] == 255 && img.pixels[10] == 0, "bottom row is bottom-up");
}

void TestIcoPicksLargest() {
  const std::vector<uint32_t> big = {0xff112233, 0xff445566, 0xff778899, 0xffaabbcc};
  auto ico = WrapIco({{1, 1, 8, Dib8(1, 1, {1})}, {2, 2, 32, Dib32(2, 2, big)}});
  xs::ImageRgba img;
  CHECK(xs::DecodeIco(ico.data(), ico.size(), 0, img), "multi-entry ico decodes");
  CHECK(img.w == 2 && img.h == 2, "the largest entry is chosen");
  CHECK(img.pixels[0] == 0x11 && img.pixels[1] == 0x22 && img.pixels[2] == 0x33, "its pixels survive");
}

void TestBmp32() {
  const std::vector<uint32_t> px = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
  std::vector<uint8_t> dib;
  {
    // the same DIB body as the ico entry, but the height is stored once
    std::vector<uint8_t> d(40, 0);
    Put32(d, 0, 40);
    Put32(d, 4, 2);
    Put32(d, 8, 2);
    Put16(d, 12, 1);
    Put16(d, 14, 32);
    Put32(d, 20, 16);
    for (int y = 1; y >= 0; y--)
      for (int x = 0; x < 2; x++) PutBgra(d, px[(size_t)y * 2 + x]);
    dib = d;
  }
  std::vector<uint8_t> b(14, 0);
  b[0] = 'B';
  b[1] = 'M';
  Put32(b, 2, (uint32_t)(14 + dib.size()));
  Put32(b, 10, 54);
  b.insert(b.end(), dib.begin(), dib.end());
  xs::ImageRgba img;
  CHECK(xs::DecodeGameIcon(b.data(), b.size(), img), "32-bpp bmp decodes");
  CHECK(img.w == 2 && img.h == 2, "bmp size");
  CHECK(img.pixels[0] == 255 && img.pixels[1] == 0 && img.pixels[2] == 0, "bmp top row first");
  CHECK(img.pixels[8] == 0 && img.pixels[9] == 0 && img.pixels[10] == 255, "bmp rows bottom-up");
}

void TestBadInput() {
  xs::ImageRgba img;
  const uint8_t junk[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  CHECK(!xs::DecodeGameIcon(junk, sizeof junk, img), "garbage is rejected");
  auto ico = WrapIco({{2, 2, 32, Dib32(2, 2, {0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff})}});
  CHECK(!xs::DecodeIco(ico.data(), ico.size() / 2, 0, img), "a cut file is rejected");
}

}  // namespace

int main() {
  TestIco32();
  TestIcoPalette();
  TestIcoPicksLargest();
  TestBmp32();
  TestBadInput();
  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
