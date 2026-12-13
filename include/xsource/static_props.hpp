// xsource: static props of a Source BSP (the 'sprp' game lump). The lump holds a
// dictionary of model names, a leaf list, and one record per prop whose size
// depends on the lump version (v4..v11); the record size is taken from the lump
// itself, so every version reads its common fields the same way.
// Format from the public BSP documentation; checked against the SDK headers.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xsource/math.hpp"

namespace xs {

struct StaticProp {
  std::string model;    // e.g. "models/props_c17/oildrum001.mdl"
  Vec3 origin;
  Vec3 angles;          // pitch, yaw, roll in degrees
  int skin = 0;
  int solid = 0;        // 0 not solid, 2 bounding box, 6 the model's physics
  uint8_t flags = 0;
  float fadeMinDist = 0.f, fadeMaxDist = 0.f;
  Vec3 lightingOrigin;
  float scale = 1.f;    // v11 only (uniform scale); 1 elsewhere
};

// Reads the static props of a Source BSP file. Returns false with *err when the
// map has no prop lump or the lump is malformed; *version receives its version.
bool LoadStaticProps(const std::vector<uint8_t>& bsp, std::vector<StaticProp>& out,
                     int* version = nullptr, std::string* err = nullptr);

constexpr uint8_t kStaticPropUseLightingOrigin = 0x2;  // the lightingOrigin field is set

// The baked vertex lighting of one static prop (sp_N.vhv in the map's PAKFILE,
// N = the prop's index): for each LOD 0 mesh, one colour per hardware vertex as
// four bytes B, G, R, A. False for a file of another layout.
bool ReadPropVertexLighting(const std::vector<uint8_t>& vhv,
                            std::vector<std::vector<uint32_t>>& lod0Meshes, std::string* err = nullptr);

// The rotation of Source angles (pitch, yaw, roll): the columns are the forward,
// left and up axes, so world = m * local + origin.
void AngleMatrix(const Vec3& angles, float m[3][3]);

}  // namespace xs
