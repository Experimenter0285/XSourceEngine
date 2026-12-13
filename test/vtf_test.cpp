// xsource: VTF header and mip-layout tests (P4 stage 1). Synthetic blobs only;
// no Valve content is committed to the repository.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "xsource/vtf.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

// bounds-checked writes: a bad offset throws instead of corrupting memory
void Put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  for (int i = 0; i < 4; i++) b.at(at + i) = (uint8_t)(v >> (8 * i));
}
void Put16(std::vector<uint8_t>& b, size_t at, uint16_t v) {
  b.at(at) = (uint8_t)v;
  b.at(at + 1) = (uint8_t)(v >> 8);
}

// VTF header: 64 bytes for 7.0/7.1, 80 bytes for 7.2+ (depth at offset 63).
// The buffer is always 80 bytes; tests trim it to the size they need.
std::vector<uint8_t> MakeHeader(uint32_t minor, int w, int h, uint32_t flags, int mips,
                                xs::vtf::Format hi, xs::vtf::Format lo, int lw, int lh) {
  std::vector<uint8_t> b(80, 0);
  std::memcpy(b.data(), "VTF\0", 4);
  Put32(b, 4, 7);
  Put32(b, 8, minor);
  Put32(b, 12, minor >= 2 ? 80 : 64);
  Put16(b, 16, (uint16_t)w);
  Put16(b, 18, (uint16_t)h);
  Put32(b, 20, flags);
  Put16(b, 24, 1);  // frames
  Put32(b, 52, (uint32_t)hi);
  b[56] = (uint8_t)mips;
  Put32(b, 57, (uint32_t)lo);  // unaligned field: lowResImageFormat
  b[61] = (uint8_t)lw;
  b[62] = (uint8_t)lh;
  Put16(b, 63, 1);  // depth
  return b;
}

}  // namespace

int main() {
  using namespace xs::vtf;

  // --- format sizes -----------------------------------------------------
  CHECK(MipBytes(Format::RGBA8888, 4, 4) == 64, "RGBA8888 4x4 = 64 bytes");
  CHECK(MipBytes(Format::DXT1, 4, 4) == 8, "DXT1 4x4 = one block = 8 bytes");
  CHECK(MipBytes(Format::DXT5, 4, 4) == 16, "DXT5 4x4 = 16 bytes");
  CHECK(MipBytes(Format::DXT1, 1, 1) == 8, "DXT1 1x1 rounds up to one block");
  CHECK(MipBytes(Format::DXT1, 8, 8) == 32, "DXT1 8x8 = four blocks");
  CHECK(MipBytes(Format::BGR888, 3, 2) == 18, "BGR888 3x2 = 18 bytes");
  CHECK(MipBytes(Format::None, 4, 4) == 0, "None has no size");
  CHECK(MipDim(8, 3) == 1 && MipDim(8, 4) == 1, "mip dimension clamps at 1");

  // --- valid header, DXT1 8x8 with 2 mips, no low-res -------------------
  {
    auto b = MakeHeader(1, 8, 8, 0, 2, Format::DXT1, Format::None, 0, 0);
    b.resize(64 + 32 + 8, 0);  // 8x8 DXT1 (32) + 4x4 DXT1 (8)
    Info info;
    std::string err;
    CHECK(ParseHeader(b.data(), b.size(), info, &err), "valid 2-mip DXT1 parses");
    CHECK(info.totalSize == 64 + 32 + 8, "total size = header + both mips");
    size_t off = 0, n = 0;
    CHECK(HighResSliceOffset(info, 0, 0, 0, 0, off, n), "level 0 slice");
    CHECK(off == 64 + 8 && n == 32, "level 0 (largest) stored after smallest mip");
    CHECK(HighResSliceOffset(info, 1, 0, 0, 0, off, n), "level 1 slice");
    CHECK(off == 64 && n == 8, "level 1 (smallest) stored first");
    CHECK(!HighResSliceOffset(info, 2, 0, 0, 0, off, n), "level past mipCount rejected");
  }

  // --- truncated file rejected ------------------------------------------
  {
    auto b = MakeHeader(1, 8, 8, 0, 2, Format::DXT1, Format::None, 0, 0);
    b.resize(64 + 32 + 8 - 1, 0);
    Info info;
    std::string err;
    CHECK(!ParseHeader(b.data(), b.size(), info, &err), "truncated blob rejected");
    CHECK(err.find("truncated") != std::string::npos, "truncation error message");
  }

  // --- low-res image sits between header and high-res mips -------------
  {
    auto b = MakeHeader(1, 8, 8, 0, 1, Format::DXT1, Format::DXT1, 4, 4);
    b.resize(64 + 8 + 32, 0);  // low-res 4x4 DXT1 (8) + high 8x8 (32)
    Info info;
    CHECK(ParseHeader(b.data(), b.size(), info), "header with low-res parses");
    CHECK(info.lowOffset == 64 && info.lowBytes == 8, "low-res offset and size");
    CHECK(info.highBase == 72, "high-res starts after low-res");
  }

  // --- environment map: six faces per mip -------------------------------
  {
    auto b = MakeHeader(1, 8, 8, kFlagEnvMap, 1, Format::DXT1, Format::None, 0, 0);
    b.resize(64 + 6 * 32, 0);
    Info info;
    CHECK(ParseHeader(b.data(), b.size(), info), "envmap parses");
    CHECK(info.faces == 6, "envmap has 6 faces");
    size_t off = 0, n = 0;
    CHECK(HighResSliceOffset(info, 0, 0, 5, 0, off, n) && off == 64 + 5 * 32 && n == 32,
          "face 5 offset");
    CHECK(!HighResSliceOffset(info, 0, 0, 6, 0, off, n), "face 6 rejected");
  }

  // --- rejects: signature, version, format, zero size -------------------
  {
    Info info;
    auto bad = MakeHeader(1, 8, 8, 0, 1, Format::DXT1, Format::None, 0, 0);
    bad.resize(64 + 32, 0);
    bad[0] = 'X';
    CHECK(!ParseHeader(bad.data(), bad.size(), info), "bad signature rejected");

    auto old = MakeHeader(1, 8, 8, 0, 1, Format::DXT1, Format::None, 0, 0);
    old.resize(64 + 32, 0);
    Put32(old, 4, 6);
    CHECK(!ParseHeader(old.data(), old.size(), info), "version 6 rejected");

    auto unk = MakeHeader(1, 8, 8, 0, 1, (Format)99, Format::None, 0, 0);
    unk.resize(64 + 32, 0);
    CHECK(!ParseHeader(unk.data(), unk.size(), info), "unknown high-res format rejected");

    auto zero = MakeHeader(1, 0, 8, 0, 1, Format::DXT1, Format::None, 0, 0);
    zero.resize(64 + 32, 0);
    CHECK(!ParseHeader(zero.data(), zero.size(), info), "zero width rejected");
  }

  // --- 7.2 header: 80 bytes, depth field read, 64-byte claim rejected -------
  {
    auto b72 = MakeHeader(2, 8, 8, 0, 1, Format::DXT1, Format::None, 0, 0);
    b72.resize(80 + 32, 0);
    Info info;
    std::string err;
    CHECK(ParseHeader(b72.data(), b72.size(), info, &err), "7.2 header parses");
    CHECK(info.headerSize == 80 && info.depth == 1, "7.2 header size and depth");
    CHECK(info.totalSize == 80 + 32, "7.2 layout starts after the 80-byte header");

    auto bad = MakeHeader(2, 8, 8, 0, 1, Format::DXT1, Format::None, 0, 0);
    Put32(bad, 12, 64);  // 7.2 claiming a 64-byte header
    bad.resize(80 + 32, 0);
    CHECK(!ParseHeader(bad.data(), bad.size(), info, &err), "7.2 with 64-byte header rejected");

    auto shortBlob = MakeHeader(2, 8, 8, 0, 1, Format::DXT1, Format::None, 0, 0);
    shortBlob.resize(72, 0);  // too short to contain a 7.2 header
    CHECK(!ParseHeader(shortBlob.data(), shortBlob.size(), info, &err),
          "7.2 blob shorter than 80 bytes rejected");
  }

  // --- block decoders on blocks with known answers ------------------------
  {
    uint8_t rgba[64];
    bool transparent = false;

    // DXT1 4-colour mode: c0 white, c1 black; index 0 white, 1 black, 2 = 170, 3 = 85
    uint8_t blk[8] = {0xFF, 0xFF, 0x00, 0x00, 0, 0, 0, 0};
    uint8_t idx1[4] = {0x55, 0x55, 0x55, 0x55};
    std::memcpy(blk + 4, idx1, 4);
    DecodeDxt1Block(blk, rgba, transparent);
    CHECK(rgba[0] == 0 && rgba[1] == 0 && rgba[2] == 0, "DXT1 index 1 = black");
    CHECK(!transparent, "DXT1 four-colour block is opaque");
    uint8_t idx2[4] = {0xAA, 0xAA, 0xAA, 0xAA};
    std::memcpy(blk + 4, idx2, 4);
    DecodeDxt1Block(blk, rgba, transparent);
    CHECK(rgba[0] == 170 && rgba[1] == 170 && rgba[2] == 170, "DXT1 index 2 = 2/3 white");
    CHECK(rgba[3] == 255, "DXT1 four-colour alpha is opaque");

    // DXT1 3-colour mode (c0 <= c1): index 3 is transparent black
    uint8_t blk3[8] = {0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};  // all index 3
    DecodeDxt1Block(blk3, rgba, transparent);
    CHECK(transparent, "DXT1 3-colour block reports transparency");
    CHECK(rgba[3] == 0 && rgba[0] == 0, "DXT1 index 3 is transparent black");

    // DXT5 alpha: a0=255, a1=0, all indices 1 -> alpha 0; index 0 -> 255
    uint8_t d5[16] = {255, 0};
    uint64_t bits = 0;
    for (int i = 0; i < 16; i++) bits |= (uint64_t)1 << (3 * i);  // index 1
    for (int b = 0; b < 6; b++) d5[2 + b] = (uint8_t)(bits >> (8 * b));
    std::memset(d5 + 8, 0, 8);  // colour: all index 0 (white is c0=0 -> black)
    DecodeDxt5Block(d5, rgba);
    CHECK(rgba[3] == 0, "DXT5 alpha index 1 = a1 = 0");
    bits = 0;  // all index 0 -> a0
    for (int b = 0; b < 6; b++) d5[2 + b] = 0;
    DecodeDxt5Block(d5, rgba);
    CHECK(rgba[3] == 255, "DXT5 alpha index 0 = a0 = 255");

    // DXT3 explicit alpha: byte 0x0F -> pixel0 nibble 15 (255), pixel1 nibble 0 (0)
    uint8_t d3[16];
    std::memset(d3, 0x0F, 8);
    std::memset(d3 + 8, 0, 8);
    DecodeDxt3Block(d3, rgba);
    CHECK(rgba[3] == 255 && rgba[7] == 0, "DXT3 explicit 4-bit alpha");

    // end-to-end: 4x4 DXT1 VTF slice through the header + decoder
    auto blob = MakeHeader(1, 4, 4, 0, 1, Format::DXT1, Format::None, 0, 0);
    blob.resize(64 + 8, 0);
    std::memcpy(blob.data() + 64, blk, 8);  // reuse the 4-colour block above (idx 2)
    Info info;
    CHECK(ParseHeader(blob.data(), blob.size(), info), "4x4 DXT1 VTF parses");
    xs::ImageRgba img;
    std::string err;
    CHECK(DecodeHighResMip(blob.data(), blob.size(), info, 0, 0, 0, img, &err),
          "DecodeHighResMip on DXT1 slice");
    CHECK(img.w == 4 && img.h == 4 && img.pixels.size() == 64, "decoded RGBA size");
    CHECK(img.pixels[0] == 170 && img.pixels[15 * 4] == 170, "decoded pixels from block");
  }

  // --- uncompressed BGRA8888 swizzle ---------------------------------------
  {
    auto blob = MakeHeader(1, 2, 2, 0, 1, Format::BGRA8888, Format::None, 0, 0);
    blob.resize(64 + 16, 0);
    blob[64] = 10;  blob[65] = 20;  blob[66] = 30;  blob[67] = 40;  // B G R A
    Info info;
    CHECK(ParseHeader(blob.data(), blob.size(), info), "BGRA8888 VTF parses");
    xs::ImageRgba img;
    CHECK(DecodeHighResMip(blob.data(), blob.size(), info, 0, 0, 0, img),
          "BGRA8888 decodes");
    CHECK(img.pixels[0] == 30 && img.pixels[1] == 20 && img.pixels[2] == 10 &&
              img.pixels[3] == 40,
          "BGRA -> RGBA swizzle");
    CHECK(img.hasTransparency, "alpha < 255 flags transparency");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
