// xsource: compressed BSP / PAKFILE streams (LZMA and raw DEFLATE).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <string>
#include <vector>

#include "xsource/compression.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

const unsigned char kSourceLzma[] = {
    0x4c, 0x5a, 0x4d, 0x41, 0x39, 0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x00, 0x5d, 0x00,
    0x00, 0x80, 0x00, 0x00, 0x3d, 0x82, 0x80, 0x45, 0x22, 0x10, 0xf1, 0x74, 0xdb, 0xd4,
    0xfb, 0x9b, 0xd4, 0x80, 0x80, 0xa9, 0xa8, 0x39, 0xf6, 0x32, 0x12, 0xb9, 0xb0, 0x99,
    0x24, 0x1d, 0xa9, 0xb9, 0x68, 0x4a, 0x8d, 0x67, 0x8b, 0x31, 0x10, 0x90, 0xbc, 0x0c,
    0xca, 0xe1, 0x4b, 0x79, 0x46, 0xb4, 0xc5, 0xb1, 0x6c, 0x4a, 0xaa, 0xba, 0x32, 0x5f,
    0xa4, 0xb2, 0xd9, 0xae, 0xd3, 0x7f, 0xf9, 0x01, 0x1d, 0x00};

const char kExpected[] =
    "{\n\"classname\" \"worldspawn\"\n\"message\" \"compressed test\"\n}\n";

}  // namespace

int main() {
  std::vector<uint8_t> out;
  std::string err;
  CHECK(xs::compress::LzmaSource(kSourceLzma, sizeof kSourceLzma, out, &err),
        "Source LZMA header decodes");
  CHECK(std::string(out.begin(), out.end()) == kExpected, "LZMA payload bytes");
  CHECK(out.size() == sizeof kExpected - 1, "LZMA actual size");

  // raw DEFLATE of "abc" (the ZIP method 8 payload)
  const unsigned char deflateAbc[] = {0x4b, 0x4c, 0x4a, 0x06, 0x00};
  CHECK(xs::compress::InflateRaw(deflateAbc, sizeof deflateAbc, 3, out, &err),
        "raw DEFLATE decodes");
  CHECK(std::string(out.begin(), out.end()) == "abc", "DEFLATE payload bytes");

  const unsigned char junk[] = {1, 2, 3, 4};
  CHECK(!xs::compress::LzmaSource(junk, sizeof junk, out, &err), "junk LZMA rejected");
  CHECK(!xs::compress::InflateRaw(junk, sizeof junk, 8, out, &err), "junk DEFLATE rejected");

  if (g_fail) std::printf("%d compression checks failed\n", g_fail);
  else std::printf("compression tests passed\n");
  return g_fail ? 1 : 0;
}
