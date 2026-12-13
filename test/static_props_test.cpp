// Static prop lump reader and the Source angle rotation, on a synthetic map.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "xsource/static_props.hpp"
#include "xsource/studio_model.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
template <class T> void Put(std::vector<uint8_t>& b, size_t at, T v) { std::memcpy(b.data() + at, &v, sizeof v); }
template <class T> void Push(std::vector<uint8_t>& b, T v) {
  const size_t at = b.size();
  b.resize(at + sizeof v);
  std::memcpy(b.data() + at, &v, sizeof v);
}
}  // namespace

int main() {
  // the prop lump (v6: 64-byte records): two model names, one leaf, two props
  std::vector<uint8_t> sprp;
  Push<int32_t>(sprp, 2);
  for (const char* name : {"models/props_c17/oildrum001.mdl", "models/props_junk/wood_crate001a.mdl"}) {
    char buf[128] = {};
    std::strncpy(buf, name, sizeof buf - 1);
    sprp.insert(sprp.end(), buf, buf + 128);
  }
  Push<int32_t>(sprp, 1);
  Push<uint16_t>(sprp, 7);
  Push<int32_t>(sprp, 2);
  for (int k = 0; k < 2; k++) {
    std::vector<uint8_t> r(64, 0);
    Put<float>(r, 0, 100.f + k); Put<float>(r, 4, 200.f); Put<float>(r, 8, -50.f);  // origin
    Put<float>(r, 12, 0.f); Put<float>(r, 16, 90.f * k); Put<float>(r, 20, 0.f);   // angles
    Put<uint16_t>(r, 24, (uint16_t)k);                                              // model
    r[30] = k ? 6 : 2;                                                              // solid
    Put<int32_t>(r, 32, k);                                                         // skin
    Put<float>(r, 36, 500.f); Put<float>(r, 40, 900.f);                             // fade
    sprp.insert(sprp.end(), r.begin(), r.end());
  }

  // the map: header, a game lump directory with one 'sprp' entry, then the prop lump
  std::vector<uint8_t> bsp(8 + 64 * 16 + 4, 0);
  std::memcpy(bsp.data(), "VBSP", 4);
  Put<int32_t>(bsp, 4, 20);
  const uint32_t glOff = (uint32_t)bsp.size();
  const uint32_t sprpOff = glOff + 4 + 16;
  Push<int32_t>(bsp, 1);
  Push<uint32_t>(bsp, ('s' << 24) | ('p' << 16) | ('r' << 8) | 'p');
  Push<uint16_t>(bsp, 0);      // flags
  Push<uint16_t>(bsp, 6);      // version
  Push<uint32_t>(bsp, sprpOff);
  Push<uint32_t>(bsp, (uint32_t)sprp.size());
  bsp.insert(bsp.end(), sprp.begin(), sprp.end());
  Put<uint32_t>(bsp, 8 + 35 * 16, glOff);
  Put<uint32_t>(bsp, 8 + 35 * 16 + 4, (uint32_t)(4 + 16 + sprp.size()));

  std::vector<xs::StaticProp> props;
  int version = 0;
  std::string err;
  Check(xs::LoadStaticProps(bsp, props, &version, &err), "the prop lump is read");
  Check(version == 6 && props.size() == 2, "version 6, two props");
  if (props.size() == 2) {
    Check(props[0].model == "models/props_c17/oildrum001.mdl" &&
              props[1].model == "models/props_junk/wood_crate001a.mdl", "model names from the dictionary");
    Check(props[1].origin.x == 101.f && props[1].origin.z == -50.f, "origin");
    Check(props[1].angles.y == 90.f, "angles");
    Check(props[0].solid == 2 && props[1].solid == 6 && props[1].skin == 1, "solid and skin");
    Check(props[0].fadeMinDist == 500.f && props[0].fadeMaxDist == 900.f, "fade distances");
  }
  std::vector<uint8_t> notMap(64, 0);
  Check(!xs::LoadStaticProps(notMap, props, nullptr, &err), "a non-map is refused");

  // rotation: yaw 90 turns forward (x) to y; pitch 90 points forward down (Source)
  float m[3][3];
  xs::AngleMatrix(xs::Vec3(0, 90, 0), m);
  Check(std::fabs(m[0][0]) < 1e-5f && std::fabs(m[1][0] - 1.f) < 1e-5f, "yaw 90: forward is +y");
  xs::AngleMatrix(xs::Vec3(90, 0, 0), m);
  Check(std::fabs(m[2][0] + 1.f) < 1e-5f, "pitch 90: forward is down");
  xs::AngleMatrix(xs::Vec3(0, 0, 90), m);
  Check(std::fabs(m[2][1] - 1.f) < 1e-5f, "roll 90: left turns up");

  // a view-model hand material whose model names only its own $cdmaterials
  {
    xs::StudioModel m;
    m.materialDirs = {"models/weapons/v_physcannon"};
    m.materials = {"v_hand_sheet"};
    const std::vector<std::string> c = xs::StudioMaterialCandidates(m, 0, 0);
    bool found = false;
    for (const std::string& x : c) found |= x == "models/weapons/v_hand/v_hand_sheet";
    Check(found, "the shared view-model hand folder is a material candidate");
  }

  std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
