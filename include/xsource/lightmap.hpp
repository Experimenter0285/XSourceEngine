// xsource: lightmap atlas for Source BSP world faces (P4 lightmaps).
// Decodes each face's style-0 lightmap to RGB8, packs the luxel blocks into
// square RGBA pages and returns per-vertex atlas coordinates. Formats:
//   Source BSP v17+: LDR lump, RGBExp32 (4 bytes: r, g, b, signed exponent).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/pixels.hpp"
#include "xsource/xworld.hpp"

namespace xs::lightmap {

struct FaceSlot {
  int page = -1;          // -1: face has no lightmap (renders at full brightness)
  int x = 0, y = 0;       // placement in the page, luxels
  int w = 0, h = 0;       // luxel block size
  int minLuxelS = 0, minLuxelT = 0;  // luxel origin of the face's block
  // SURF_BUMPLIGHT faces: four lightmaps side by side (the flat one, then the
  // three bump basis directions), as Source lays them in its lightmap pages
  bool bumped = false;
};

struct Atlas {
  static constexpr int kPageSize = 1024;
  std::vector<ImageRgba> pages;   // RGBA8, kPageSize x kPageSize, white default
  // the HDR lighting's pages (BuildAtlas with hdr on a map that has it):
  // RGBA16F texels of the same encoding as `pages` (0.5 * L^(1/2.2), the
  // shader doubles it) but not clamped at 1. Source keeps its integer-HDR
  // lightmaps in RGBA16161616 up to 16 (cmatlightmaps.cpp, colorspace.cpp
  // LinearFloatToCorrectedShort: value * 4096), while the 8-bit LDR page stops
  // at L = 2^2.2 (overbright 2); the bright sunlit luxels need the headroom.
  std::vector<std::vector<uint16_t>> halfPages;
  std::vector<FaceSlot> faces;    // parallel to XWorld::faces
};

// packs all lit faces; returns false only if the world has no usable lighting data
// hdr: the map's HDR lighting (lump 53 via LUMP_FACES_HDR) when it has one
bool BuildAtlas(const XWorld& world, Atlas& out, std::string* err = nullptr, bool hdr = false);

// atlas UV in [0,1] of a world-space point on a face; false if the face has no slot
bool AtlasUV(const XWorld& world, const Atlas& atlas, int faceIndex, const Vec3& p,
             float& u, float& v);

// atlas uv for luxel coordinates of a face (0.5 is the first luxel's centre):
// displacements give their points luxel coordinates directly
bool AtlasUVLuxel(const Atlas& atlas, int faceIndex, float luxS, float luxT, float& u, float& v);

// the atlas u step from a bumped face's flat lightmap to its first bump one
// (0 for a face without bump lightmaps)
float BumpOffsetU(const Atlas& atlas, int faceIndex);

}  // namespace xs::lightmap
