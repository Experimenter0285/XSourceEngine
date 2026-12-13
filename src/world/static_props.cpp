// xsource: static props of a Source BSP (see static_props.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/static_props.hpp"

#include <cmath>
#include <cstring>

namespace xs {

namespace {

constexpr int kLumpGameLump = 35;
constexpr uint32_t kSprp = ('s' << 24) | ('p' << 16) | ('r' << 8) | 'p';
constexpr size_t kNameLength = 128;
constexpr size_t kMinRecord = 56;  // the v4 record; later versions only append fields

uint32_t U32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}
uint16_t U16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return v;
}
float F32(const uint8_t* p) {
  float v;
  std::memcpy(&v, p, 4);
  return v;
}
Vec3 V3(const uint8_t* p) { return Vec3(F32(p), F32(p + 4), F32(p + 8)); }

bool Fail(std::string* err, const char* msg) {
  if (err) *err = msg;
  return false;
}

}  // namespace

bool LoadStaticProps(const std::vector<uint8_t>& bsp, std::vector<StaticProp>& out, int* version,
                     std::string* err) {
  out.clear();
  if (bsp.size() < 8 + 64 * 16 || std::memcmp(bsp.data(), "VBSP", 4) != 0)
    return Fail(err, "not a Source BSP");
  const uint8_t* lump = bsp.data() + 8 + kLumpGameLump * 16;
  const uint32_t glOff = U32(lump), glLen = U32(lump + 4);
  if (glLen < 4 || (uint64_t)glOff + glLen > bsp.size()) return Fail(err, "no game lump");

  // the game lump directory: count, then {id, flags, version, file offset, length}
  const uint8_t* gl = bsp.data() + glOff;
  const uint32_t count = U32(gl);
  if (4 + (uint64_t)count * 16 > glLen) return Fail(err, "bad game lump directory");
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t* e = gl + 4 + i * 16;
    if (U32(e) != kSprp) continue;
    const uint16_t flags = U16(e + 4);
    const uint16_t ver = U16(e + 6);
    const uint32_t off = U32(e + 8), len = U32(e + 12);
    if (version) *version = ver;
    if (flags & 1) return Fail(err, "compressed static prop lump (not supported)");
    if ((uint64_t)off + len > bsp.size() || len < 12) return Fail(err, "bad static prop lump");
    const uint8_t* p = bsp.data() + off;
    const uint8_t* end = p + len;

    // model names
    const uint32_t dictCount = U32(p);
    p += 4;
    if ((uint64_t)dictCount * kNameLength > (uint64_t)(end - p)) return Fail(err, "bad prop dictionary");
    std::vector<std::string> dict(dictCount);
    for (uint32_t d = 0; d < dictCount; d++) {
      const char* s = reinterpret_cast<const char*>(p + d * kNameLength);
      dict[d].assign(s, strnlen(s, kNameLength));
    }
    p += (size_t)dictCount * kNameLength;
    // leaves (which BSP leaves each prop touches; not needed to draw)
    if (end - p < 4) return Fail(err, "bad prop leaf list");
    const uint32_t leafCount = U32(p);
    p += 4;
    if ((uint64_t)leafCount * 2 > (uint64_t)(end - p)) return Fail(err, "bad prop leaf list");
    p += (size_t)leafCount * 2;
    // the props: the record size is what is left divided by the count
    if (end - p < 4) return Fail(err, "bad prop count");
    const uint32_t propCount = U32(p);
    p += 4;
    if (propCount == 0) return true;
    const size_t stride = (size_t)(end - p) / propCount;
    if (stride < kMinRecord) return Fail(err, "static prop records are too small");
    out.reserve(propCount);
    for (uint32_t k = 0; k < propCount; k++) {
      const uint8_t* r = p + (size_t)k * stride;
      StaticProp sp;
      sp.origin = V3(r);
      sp.angles = V3(r + 12);
      const uint16_t type = U16(r + 24);
      sp.solid = r[30];
      sp.flags = r[31];
      sp.skin = (int)U32(r + 32);
      sp.fadeMinDist = F32(r + 36);
      sp.fadeMaxDist = F32(r + 40);
      sp.lightingOrigin = V3(r + 44);
      if (ver >= 11 && stride >= 80) sp.scale = F32(r + 76);
      if (type < dict.size()) sp.model = dict[type];
      out.push_back(sp);
    }
    return true;
  }
  return Fail(err, "the map has no static props");
}

bool ReadPropVertexLighting(const std::vector<uint8_t>& f, std::vector<std::vector<uint32_t>>& lod0,
                            std::string* err) {
  lod0.clear();
  // header: version, checksum, flags, vertex size, vertex count, mesh count, 4 unused
  if (f.size() < 40) return Fail(err, "vhv: too small");
  const uint32_t version = U32(f.data()), vsize = U32(f.data() + 12), meshes = U32(f.data() + 20);
  if (version != 2 || vsize != 4) return Fail(err, "vhv: unsupported layout");
  if (40 + (uint64_t)meshes * 28 > f.size()) return Fail(err, "vhv: bad mesh table");
  for (uint32_t m = 0; m < meshes; m++) {
    // mesh: lod, vertex count, data offset, 4 unused
    const uint8_t* h = f.data() + 40 + m * 28;
    const uint32_t lod = U32(h), count = U32(h + 4), offset = U32(h + 8);
    if ((uint64_t)offset + (uint64_t)count * 4 > f.size()) return Fail(err, "vhv: bad mesh data");
    if (lod != 0) continue;
    std::vector<uint32_t> c(count);
    std::memcpy(c.data(), f.data() + offset, (size_t)count * 4);
    lod0.push_back(std::move(c));
  }
  return true;
}

void AngleMatrix(const Vec3& a, float m[3][3]) {
  const float d = 3.14159265358979f / 180.f;
  const float sp = std::sin(a.x * d), cp = std::cos(a.x * d);
  const float sy = std::sin(a.y * d), cy = std::cos(a.y * d);
  const float sr = std::sin(a.z * d), cr = std::cos(a.z * d);
  // forward
  m[0][0] = cp * cy;
  m[1][0] = cp * sy;
  m[2][0] = -sp;
  // left
  m[0][1] = sr * sp * cy - cr * sy;
  m[1][1] = sr * sp * sy + cr * cy;
  m[2][1] = sr * cp;
  // up
  m[0][2] = cr * sp * cy + sr * sy;
  m[1][2] = cr * sp * sy - sr * cy;
  m[2][2] = cr * cp;
}

}  // namespace xs
