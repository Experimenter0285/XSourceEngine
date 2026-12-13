// xs_mapinfo: inspect a Source BSP (VBSP v17-21)
// Usage: xs_mapinfo map.bsp [--entities] [--textures] [--export-obj out.obj]
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "xsource/xworld.hpp"
#include "xsource/entities.hpp"
#include "xsource/trace.hpp"

static int ReadMapFile(const char* path, std::vector<uint8_t>& out) {
  FILE* f = std::fopen(path, "rb");
  if (!f) { std::fprintf(stderr, "cannot open '%s'\n", path); return 2; }
  std::fseek(f, 0, SEEK_END);
  long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  bool ok = sz > 0;
  if (ok) { out.resize((size_t)sz); ok = std::fread(out.data(), 1, out.size(), f) == out.size(); }
  std::fclose(f);
  if (!ok) { std::fprintf(stderr, "read failed '%s'\n", path); return 2; }
  return 0;
}

static void DumpWorld(const xs::XWorld& w, bool dumpEntities, bool dumpTextures) {
  std::printf("format      : %s\n", xs::WorldFormatName(w.format));
  std::printf("mapRevision : %d\n", w.mapRevision);
  std::printf("models      : %zu\n", w.models.size());
  std::printf("faces       : %zu (fan-tris: %u)\n", w.faces.size(), w.stats.totalTriangles);
  std::printf("vertices    : %zu\n", w.vertices.size());
  std::printf("edges       : %zu\n", w.edges.size());
  std::printf("leaves      : %zu\n", w.leaves.size());
  std::printf("brushes     : %zu\n", w.brushes.size());
  std::printf("cubemaps    : %zu\n", w.cubemaps.size());
  std::printf("light       : ldr %zu bytes%s\n", w.raw.lightingLDR.size(),
              w.raw.hasHDR ? " (+HDR)" : "");
  std::printf("visibility  : %zu bytes\n", w.raw.visibility.size());
  if (!w.models.empty()) {
    const xs::BspModel& m = w.models[0];
    std::printf("world bbox  : (%.0f %.0f %.0f) .. (%.0f %.0f %.0f)\n",
                m.mins.x, m.mins.y, m.mins.z, m.maxs.x, m.maxs.y, m.maxs.z);
  }

  std::vector<xs::Entity> ents = xs::ParseEntityBlock(w.entityBlock);
  std::printf("entities    : %zu\n", ents.size());
  if (dumpEntities) {
    std::map<std::string, int> byClass;
    for (const auto& e : ents) {
      const std::string* c = e.GetClassname();
      byClass[c ? *c : "<none>"]++;
    }
    for (const auto& kv : byClass)
      std::printf("  %-32s %d\n", kv.first.c_str(), kv.second);
  }
  if (dumpTextures) {
    for (size_t i = 0; i < w.texinfos.size() && i < 64; i++)
      std::printf("  texinfo %-4zu %-48s %dx%d\n", i, w.texinfos[i].textureName.c_str(),
                  w.texinfos[i].width, w.texinfos[i].height);
    if (w.texinfos.size() > 64)
      std::printf("  ... %zu more\n", w.texinfos.size() - 64);
  }
}

static bool ExportObj(const xs::XWorld& w, const char* path) {
  FILE* f = std::fopen(path, "wb");
  if (!f) { std::fprintf(stderr, "cannot write '%s'\n", path); return false; }
  std::fprintf(f, "# xsource export: %s\n", xs::WorldFormatName(w.format));
  for (const auto& v : w.vertices)
    std::fprintf(f, "v %.4f %.4f %.4f\n", v.x, v.y, v.z);
  size_t tris = 0;
  if (!w.models.empty()) {
    const xs::BspModel& m = w.models[0];
    for (int32_t fi = m.firstFace; fi < m.firstFace + m.numFaces && fi < (int32_t)w.faces.size(); fi++) {
      const xs::Face& fc = w.faces[(size_t)fi];
      if (fc.verts.size() < 3) continue;
      std::fprintf(f, "f");
      for (uint32_t vi : fc.verts) std::fprintf(f, " %u", vi + 1);
      std::fprintf(f, "\n");
      tris += fc.verts.size() - 2;
    }
  }
  std::fclose(f);
  std::printf("obj export : %s (%zu tris)\n", path, tris);
  return true;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: %s map.bsp [--entities] [--textures] [--export-obj out.obj]\n", argv[0]);
    return 1;
  }
  bool wantEntities = false, wantTextures = false;
  const char* objPath = nullptr;
  for (int i = 2; i < argc; i++) {
    if (!std::strcmp(argv[i], "--entities")) wantEntities = true;
    else if (!std::strcmp(argv[i], "--textures")) wantTextures = true;
    else if (!std::strcmp(argv[i], "--export-obj") && i + 1 < argc) objPath = argv[++i];
  }

  std::vector<uint8_t> data;
  int rc = ReadMapFile(argv[1], data);
  if (rc) return rc;

  xs::XWorld world;
  std::string error;
  if (!xs::LoadXWorld(data, world, error)) {
    std::fprintf(stderr, "load failed: %s\n", error.c_str());
    return 3;
  }

  DumpWorld(world, wantEntities, wantTextures);

  if (objPath && !ExportObj(world, objPath)) return 4;

  // seed trace self-check: ray from above the map centre downward
  if (!world.models.empty()) {
    const xs::BspModel& m = world.models[0];
    xs::Vec3 o((m.mins.x + m.maxs.x) * 0.5f, (m.mins.y + m.maxs.y) * 0.5f, m.maxs.z + 64.f);
    xs::Vec3 d(0.f, 0.f, -1.f);
    xs::RayHit hit;
    if (xs::RayHitsWorld(world, o, d, hit))
      std::printf("seed ray   : hit face %u at t=%.2f\n", hit.faceIndex, hit.distance);
    else
      std::printf("seed ray   : no hit\n");
  }
  return 0;
}
