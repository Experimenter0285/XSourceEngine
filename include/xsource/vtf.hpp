// xsource: VTF (Valve Texture Format) header and mip layout - P4 stage 1.
// Written from the public VTF format description (VDC wiki semantics), not
// from SDK code. Versions 7.0-7.5 headers; image data layout: header,
// resources (7.3+), low-res image, then high-res mips smallest first.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "xsource/pixels.hpp"

namespace xs::vtf {

// vtf ImageFormat enum values (file encoding); None = -1
enum class Format : int32_t {
  None = -1,
  RGBA8888 = 0, ABGR8888 = 1, RGB888 = 2, BGR888 = 3, RGB565 = 4, I8 = 5, IA88 = 6,
  P8 = 7, A8 = 8, RGB888_BLUESCREEN = 9, BGR888_BLUESCREEN = 10, ARGB8888 = 11,
  BGRA8888 = 12, DXT1 = 13, DXT3 = 14, DXT5 = 15, BGRX8888 = 16, BGR565 = 17,
  BGRX5551 = 18, BGRA4444 = 19, DXT1_ONEBITALPHA = 20, BGRA5551 = 21, UV88 = 22,
  UVWQ8888 = 23, RGBA16161616F = 24, RGBA16161616 = 25, UVLX8888 = 26,
};

// texture flags (header offset 20)
constexpr uint32_t kFlagNoMip = 0x0100;
constexpr uint32_t kFlagNormal = 0x0080;
constexpr uint32_t kFlagEnvMap = 0x4000;
constexpr uint32_t kFlagOneBitAlpha = 0x1000;
constexpr uint32_t kFlagEightBitAlpha = 0x2000;

// bytes per pixel (linear formats) or per 4x4 block (DXT); 0 = unsupported
int BytesPerUnit(Format f);
bool IsBlockCompressed(Format f);

struct Info {
  uint32_t versionMajor = 0, versionMinor = 0;
  uint32_t headerSize = 0;
  int width = 0, height = 0, depth = 1;
  uint32_t flags = 0;
  int frames = 1, firstFrame = 0;
  float bumpScale = 1.f;
  Format highFormat = Format::None;
  int mipCount = 0;
  Format lowFormat = Format::None;
  int lowWidth = 0, lowHeight = 0;
  uint32_t numResources = 0;  // 7.3+
  int faces = 1;              // environment maps: 6, or 7 with a sphere-map face
  // computed layout (byte offsets into the file)
  size_t lowOffset = 0, lowBytes = 0;
  size_t highBase = 0;        // first byte of the high-res data
  size_t totalSize = 0;       // header + all image data
};

// byte size of one mip level of one slice for `f` (w, h >= 1)
size_t MipBytes(Format f, int w, int h);

// dimension of mip `level` (0 = largest), never below 1
int MipDim(int dim, int level);

// parses and validates the header and computes the layout; the blob must
// contain at least info.totalSize bytes. On failure returns false, *err set.
bool ParseHeader(const uint8_t* data, size_t size, Info& out, std::string* err = nullptr);

// byte offset/size of one slice inside the high-res data. Storage order is
// smallest mip first; inside a mip: frame, then face, then depth slice.
bool HighResSliceOffset(const Info& info, int level, int frame, int face, int slice,
                        size_t& offset, size_t& bytes);

// decodes one 2D slice (depth 0) of the high-res data to RGBA8.
// Supported: DXT1, DXT1_ONEBITALPHA, DXT3, DXT5, RGBA8888, BGRA8888, BGRX8888,
// RGB888, BGR888. Other formats return false with *err set.
bool DecodeHighResMip(const uint8_t* data, size_t size, const Info& info, int level,
                      int frame, int face, ImageRgba& out, std::string* err = nullptr);

// decodes one 2D slice to linear floats (rgba, w*h*4): RGBA16161616F as is,
// RGBA16161616 as value/65535 (Source's integer HDR textures: the shader
// multiplies them by 16), every format DecodeHighResMip knows as value/255
bool DecodeHighResMipFloat(const uint8_t* data, size_t size, const Info& info, int level, int frame,
                           int face, std::vector<float>& rgba, int& w, int& h, std::string* err = nullptr);

// standalone block decoders (4x4 blocks, row-major, clipped to w x h)
void DecodeDxt1Block(const uint8_t* block, uint8_t rgba[16 * 4], bool& anyTransparent);
void DecodeDxt3Block(const uint8_t* block, uint8_t rgba[16 * 4]);
void DecodeDxt5Block(const uint8_t* block, uint8_t rgba[16 * 4]);

}  // namespace xs::vtf
