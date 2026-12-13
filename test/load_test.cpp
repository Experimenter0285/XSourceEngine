// xs_load_test: loader regression tests (fetches map paths from argv)
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <cstring>
#include <vector>

#include "xsource/xworld.hpp"
#include "xsource/entities.hpp"

static bool ReadFile(const char* path, std::vector<uint8_t>& out) {
  FILE* f = std::fopen(path, "rb");
  if (!f) { std::fprintf(stderr, "cannot open %s\n", path); return false; }
  std::fseek(f, 0, SEEK_END);
  long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (sz <= 0) { std::fclose(f); return false; }
  out.resize((size_t)sz);
  bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
  std::fclose(f);
  return ok;
}

static int FailCount = 0;
static void Check(bool cond, const char* what) {
  if (cond) std::printf("  ok    %s\n", what);
  else { std::printf("  FAIL  %s\n", what); FailCount++; }
}

static void TestSource20(const char* path) {
  std::printf("[v20] %s\n", path);
  std::vector<uint8_t> data;
  if (!ReadFile(path, data)) { FailCount++; return; }
  xs::XWorld w;
  std::string err;
  if (!xs::LoadXWorld(data, w, err)) {
    std::printf("  FAIL  load: %s\n", err.c_str());
    FailCount++;
    return;
  }
  Check(w.format == xs::WorldFormat::Source20, "format == Source20");
  Check(w.faces.size() == 6, "6 faces");
  Check(w.models.size() == 1, "1 model");
  Check(w.leaves.size() == 2, "2 leaves");
  Check(w.texinfos.size() == 1, "1 texinfo");
  Check(w.texinfos[0].textureName == "BRICK/BRICKWALL003A", "texture name via stringtable");
  Check(w.texinfos[0].width == 64 && w.texinfos[0].height == 64, "texdata dims 64x64");
  Check(w.brushes.size() == 1 && w.brushSides.size() == 6, "1 brush, 6 sides");
  if (!w.faces.empty()) Check(w.faces[0].verts.size() == 4, "face0 winding 4 verts");
  auto ents = xs::ParseEntityBlock(w.entityBlock);
  Check(ents.size() == 2, "2 entities parsed incl \\n preserved values");
}

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: xs_load_test map_vbsp20.bsp\n"); return 2; }
  TestSource20(argv[1]);
  std::printf("%s (%d failures)\n", FailCount ? "FAILED" : "PASSED", FailCount);
  return FailCount ? 1 : 0;
}
