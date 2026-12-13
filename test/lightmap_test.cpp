// xsource: lightmap atlas tests on a synthetic Source-style world (no game data).
#include <cstdio>
#include <string>

#include "xsource/lightmap.hpp"
#include "xsource/xworld.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)
}  // namespace

int main() {
  using namespace xs;
  XWorld w;
  w.format = WorldFormat::Source21;

  // one 32x32-unit square in the XY plane; lmvecs: one luxel per 16 units
  TexInfo ti;
  ti.texvecs[0][0] = 1.f;
  ti.texvecs[1][1] = 1.f;
  ti.lmvecs[0][0] = 1.f / 16.f;
  ti.lmvecs[1][1] = 1.f / 16.f;
  ti.width = ti.height = 32;
  w.texinfos.push_back(ti);
  w.vertices = {Vec3(0, 0, 0), Vec3(32, 0, 0), Vec3(32, 32, 0), Vec3(0, 32, 0)};

  Face lit;
  lit.verts = {0, 1, 2, 3};
  lit.texinfo = 0;
  lit.styles[0] = 0;
  lit.lightofs = 0;
  lit.ldrLightSize[0] = 2;  // 2 + 1 = 3 luxels per side
  lit.ldrLightSize[1] = 2;
  Face unlit = lit;
  unlit.styles[0] = 255;  // no lighting
  unlit.lightofs = -1;
  unlit.ldrLightSize[0] = unlit.ldrLightSize[1] = -1;
  w.faces = {lit, unlit};

  // 3 x 3 luxels, RGBExp32 (r, g, b, signed exponent). Exponent -5: a byte of 200 is
  // linear 200 * 2^-5 / 255 = 0.0245; the texel is 255 * 0.5 * 0.0245^(1/2.2) = 23.7 -> 24.
  w.raw.lightingLDR.clear();
  for (int i = 0; i < 9; i++) {
    w.raw.lightingLDR.push_back(200);
    w.raw.lightingLDR.push_back(200);
    w.raw.lightingLDR.push_back(200);
    w.raw.lightingLDR.push_back((uint8_t)(int8_t)-5);
  }

  lightmap::Atlas atlas;
  std::string err;
  CHECK(lightmap::BuildAtlas(w, atlas, &err), "atlas builds");
  CHECK(atlas.pages.size() == 1, "one page for a small world");
  CHECK(atlas.faces.size() == 2, "one slot per face");
  CHECK(atlas.faces[0].page == 0 && atlas.faces[0].w == 3 && atlas.faces[0].h == 3,
        "lit face gets a 3x3 luxel block");
  CHECK(atlas.faces[1].page == -1, "unlit face has no page");

  // lit luxel: RGBExp32 decoded (see Texel in lightmap.cpp)
  const ImageRgba& pg = atlas.pages[0];
  const int x = atlas.faces[0].x, y = atlas.faces[0].y;
  const uint8_t* px = pg.pixels.data() + 4 * ((size_t)y * lightmap::Atlas::kPageSize + x);
  CHECK(px[0] == 24 && px[1] == 24 && px[2] == 24 && px[3] == 255,
        "RGBExp32 texel decodes to the expected value");

  // untouched page area keeps neutral 128
  const uint8_t* far = pg.pixels.data() + 4 * ((size_t)1000 * lightmap::Atlas::kPageSize + 1000);
  CHECK(far[0] == 128 && far[3] == 255, "default page texel is neutral grey");

  float u = -1.f, v = -1.f;
  CHECK(lightmap::AtlasUV(w, atlas, 0, Vec3(0, 0, 0), u, v), "uv for a lit corner");
  CHECK(u > 0.f && u < 1.f && v > 0.f && v < 1.f, "uv lies inside the page");
  CHECK(!lightmap::AtlasUV(w, atlas, 1, Vec3(0, 0, 0), u, v), "no uv for unlit face");
  CHECK(!lightmap::AtlasUV(w, atlas, 7, Vec3(0, 0, 0), u, v), "out-of-range face rejected");

  // no lighting lump at all -> reported, not a crash
  XWorld dark = w;
  dark.raw.lightingLDR.clear();
  lightmap::Atlas none;
  CHECK(!lightmap::BuildAtlas(dark, none, &err), "world without lighting reports failure");

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
