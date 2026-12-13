// xsource: unified loader dispatch (world +
// format name helpers). Written from scratch. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/compression.hpp"
#include "xsource/io.hpp"
#include "xsource/xworld.hpp"

#include <cstdio>
#include <cstdlib>

#include "xsource/entities.hpp"

namespace xs {

bool ExtractSourcePakLump(const std::vector<uint8_t>& file, std::vector<uint8_t>& pak) {
  pak.clear();
  // VBSP: ident(4) version(4) then 64 lumps of {offset, length, version, fourcc}
  constexpr size_t kLumpDirOffset = 8, kLumpStride = 16, kPakfileLump = 40;
  if (file.size() < kLumpDirOffset + 64 * kLumpStride) return false;
  const uint8_t* e = file.data() + kLumpDirOffset + kPakfileLump * kLumpStride;
  const uint32_t off = io::u32at(e), len = io::u32at(e + 4);
  const int32_t uncompressed = io::s32at(e + 12);
  if (len == 0 || (uint64_t)off + len > file.size()) return false;
  if (uncompressed > 0) {
    std::string err;
    return compress::LzmaSource(file.data() + off, len, pak, &err);
  }
  pak.assign(file.begin() + off, file.begin() + off + len);
  return true;
}

const char* WorldFormatName(WorldFormat f) {
  switch (f) {
    case WorldFormat::Source17: return "Source BSP v17";
    case WorldFormat::Source18: return "Source BSP v18";
    case WorldFormat::Source19: return "Source BSP v19";
    case WorldFormat::Source20: return "Source BSP v20";
    case WorldFormat::Source21: return "Source BSP v21";
    case WorldFormat::Unknown: break;
  }
  return "Unknown";
}

bool LoadXWorld(const std::vector<uint8_t>& fileData, XWorld& out, std::string& error) {
  if (fileData.size() < 8) {
    error = "file too small";
    return false;
  }
  uint32_t firstDword = io::u32at(fileData.data());

  // Source headers start with 'VBSP'. Other BSP families (GoldSrc v29/v30) are not
  // supported: the engine is a Source engine.
  if (firstDword == 0x50534256)
    return LoadBspSource(fileData, out, error);

  error = "not a Source BSP (VBSP): GoldSrc and other BSP formats are not supported";
  return false;
}

void AssignBrushModels(XWorld& w) {
  if (w.nodes.empty() || w.leafBrushes.empty()) return;  // no tree: all world
  for (Brush& b : w.brushes) b.model = -1;
  for (size_t m = 0; m < w.models.size(); m++) {
    std::vector<int32_t> stack = {w.models[m].headnode};
    size_t guard = 0;
    while (!stack.empty() && guard++ < w.nodes.size() * 2 + 16) {
      const int32_t node = stack.back();
      stack.pop_back();
      if (node >= 0) {
        if ((size_t)node >= w.nodes.size()) continue;
        stack.push_back(w.nodes[(size_t)node].children[0]);
        stack.push_back(w.nodes[(size_t)node].children[1]);
        continue;
      }
      const int32_t leaf = -1 - node;
      if (leaf < 0 || (size_t)leaf >= w.leaves.size()) continue;
      const Leaf& l = w.leaves[(size_t)leaf];
      for (uint32_t k = 0; k < l.numLeafBrushes; k++) {
        const size_t lb = (size_t)l.firstLeafBrush + k;
        if (lb >= w.leafBrushes.size()) break;
        const size_t bi = w.leafBrushes[lb];
        if (bi < w.brushes.size() && w.brushes[bi].model < 0) w.brushes[bi].model = (int32_t)m;
      }
    }
  }
}

bool BrushEntityIsSolid(const std::string& c, int spawnflags, int solidity, bool startDisabled) {
  // facts from the Source SDK (classes and spawn flags; code ours)
  if (c.rfind("trigger_", 0) == 0) return false;
  if (c == "func_brush") {
    if (solidity == 1) return false;  // never solid
    if (solidity == 2) return true;   // always solid
    return !startDisabled;            // toggle: solid while enabled
  }
  if (c == "func_door" || c == "func_door_rotating") return !(spawnflags & 8);  // passable
  if (c == "func_rotating") return !(spawnflags & 64);                         // not solid
  if (c == "func_rot_button" || c == "momentary_rot_button") return !(spawnflags & 1);
  if (c == "func_wall_toggle") return !(spawnflags & 1);                       // starts invisible
  static const char* const kSolid[] = {
      "func_wall", "func_breakable", "func_breakable_surf", "func_physbox",
      "func_physbox_multiplayer", "func_button", "func_movelinear", "func_tracktrain",
      "func_train", "func_tanktrain", "func_plat", "func_platrot", "func_conveyor", "func_lod",
      "func_pushable", "func_guntarget", "func_reflective_glass", "func_monitor",
      "func_water_analog", "func_door_rotating"};
  for (const char* k : kSolid)
    if (c == k) return c != "func_water_analog";
  return false;  // func_illusionary, func_clip_vphysics, func_smokevolume, areaportals, ...
}

void SetupBrushEntities(XWorld& w) {
  w.modelSolid.assign(w.models.size(), 0);
  w.modelOffset.assign(w.models.size(), Vec3(0.f, 0.f, 0.f));
  if (!w.modelSolid.empty()) w.modelSolid[0] = 1;
  for (const Entity& e : ParseEntityBlock(w.entityBlock)) {
    const std::string* cls = e.GetClassname();
    const std::string* mdl = e.Get("model");
    if (!cls || !mdl || mdl->size() < 2 || (*mdl)[0] != '*') continue;
    const int mi = std::atoi(mdl->c_str() + 1);
    if (mi <= 0 || (size_t)mi >= w.models.size()) continue;
    if (const std::string* o = e.Get("origin")) {
      Vec3 v;
      if (std::sscanf(o->c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3) w.modelOffset[(size_t)mi] = v;
    }
    auto num = [&](const char* k) {
      const std::string* v = e.Get(k);
      return v ? std::atoi(v->c_str()) : 0;
    };
    w.modelSolid[(size_t)mi] =
        BrushEntityIsSolid(*cls, num("spawnflags"), num("Solidity"), num("StartDisabled") != 0) ? 1 : 0;
  }
}

bool BoxTouchesModel(const XWorld& w, int model, const Vec3& origin, const Vec3& mins,
                     const Vec3& maxs) {
  for (const Brush& b : w.brushes) {
    if (b.model != model || b.numSides == 0) continue;
    bool inside = true;
    for (uint32_t s = 0; s < b.numSides && inside; s++) {
      const size_t si = (size_t)b.firstSide + s;
      if (si >= w.brushSides.size()) { inside = false; break; }
      const Plane& pl = w.planes[w.brushSides[si].planeIndex];
      const Vec3& n = pl.normal;
      // the box corner furthest into the brush along -n
      const Vec3 c(origin.x + (n.x > 0.f ? mins.x : maxs.x), origin.y + (n.y > 0.f ? mins.y : maxs.y),
                   origin.z + (n.z > 0.f ? mins.z : maxs.z));
      if (n.Dot(c) - pl.dist > 0.f) inside = false;
    }
    if (inside) return true;
  }
  return false;
}

int FindLeaf(const XWorld& w, const Vec3& p) {
  if (w.models.empty() || w.nodes.empty()) return -1;
  int node = w.models[0].headnode;
  for (int guard = 0; node >= 0 && guard < 4096; guard++) {
    if ((size_t)node >= w.nodes.size()) return -1;
    const BspNode& nd = w.nodes[(size_t)node];
    if (nd.plane < 0 || (size_t)nd.plane >= w.planes.size()) return -1;
    const Plane& pl = w.planes[(size_t)nd.plane];
    node = nd.children[pl.normal.Dot(p) - pl.dist >= 0.f ? 0 : 1];
  }
  const int leaf = -1 - node;
  return leaf >= 0 && (size_t)leaf < w.leaves.size() ? leaf : -1;
}

bool AmbientCubeAt(const XWorld& w, const Vec3& p, Vec3 cube[6]) {
  const int leaf = FindLeaf(w, p);
  if (leaf < 0 || (size_t)leaf >= w.leafAmbientCount.size()) return false;
  const uint32_t first = w.leafAmbientFirst[(size_t)leaf], count = w.leafAmbientCount[(size_t)leaf];
  float best = 1e30f;
  const AmbientSample* pick = nullptr;
  for (uint32_t k = 0; k < count; k++) {
    if (first + k >= w.ambientSamples.size()) break;
    const AmbientSample& a = w.ambientSamples[first + k];
    const Vec3 d = a.pos - p;
    const float dd = d.Dot(d);
    if (dd < best) {
      best = dd;
      pick = &a;
    }
  }
  if (!pick) return false;
  for (int k = 0; k < 6; k++) cube[k] = pick->cube[k];
  return true;
}

Vec3 AmbientLight(const Vec3 cube[6], const Vec3& n) {
  const Vec3 sq(n.x * n.x, n.y * n.y, n.z * n.z);
  return cube[n.x >= 0.f ? 0 : 1] * sq.x + cube[n.y >= 0.f ? 2 : 3] * sq.y + cube[n.z >= 0.f ? 4 : 5] * sq.z;
}

} // namespace xs
