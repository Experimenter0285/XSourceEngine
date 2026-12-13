// xsource: material resolver test (P4 stage 5). Without Valve content the test
// only checks the error paths; with XS_HL2_DIR it resolves real BSP material
// names and sweeps every VMT in hl2_misc.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "xsource/source_materials.hpp"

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
  // empty resolver: everything is not found, nothing crashes
  {
    xs::source::MaterialResolver r;
    xs::ImageRgba img;
    std::string err;
    CHECK(!r.LoadTexture("BRICK/BRICKWALL031D", img, &err), "no archives: texture missing");
    CHECK(err.find("not found") != std::string::npos, "missing file message");
    CHECK(!r.OpenGame("does_not_exist_game", &err), "missing game folder rejected");
  }

  if (const char* hl2 = std::getenv("XS_HL2_DIR")) {
    const std::string dir = hl2;
    xs::source::MaterialResolver r;
    std::string err;
    CHECK(r.OpenGame(dir, &err), "HL2 game folder opens via gameinfo.txt");

    // names exactly as xs_mapinfo lists them for d1_town_01
    const char* names[] = {"BRICK/BRICKWALL031D", "WOOD/WOODFLOOR005A",
                           "CONCRETE/CONCRETEWALL032D", "STONE/STONEWALL004A",
                           "PLASTER/PLASTERWALL029D", "METAL/METALWALL026A"};
    for (const char* n : names) {
      xs::ImageRgba img;
      if (!r.LoadTexture(n, img, &err)) {
        std::printf("FAIL resolve %s: %s\n", n, err.c_str());
        g_fail++;
      } else {
        std::printf("resolved %-28s %dx%d alpha=%s\n", n, img.w, img.h,
                    img.hasTransparency ? "yes" : "no");
        CHECK(img.w > 0 && img.h > 0, "resolved texture has size");
      }
    }

    // EyeRefract has no $basetexture; its $iris is the visible albedo
    {
      xs::ImageRgba img;
      if (!r.LoadTexture("models/vortigaunt/uplefteyeball", img, &err)) {
        std::printf("FAIL eye iris: %s\n", err.c_str());
        g_fail++;
      } else {
        CHECK(img.w > 0 && img.h > 0, "EyeRefract resolves its $iris VTF");
      }
    }

    // sweep: every VMT in misc that names a $basetexture must resolve to pixels
    xs::vpk::Archive misc;
    if (misc.Open(dir + "/hl2_misc_dir.vpk", &err)) {
      int withBase = 0, ok = 0, noBase = 0, patches = 0, runtime = 0, missing = 0,
          decodeErrors = 0;
      for (const std::string& p : misc.List()) {
        if (p.size() < 13 || p.compare(0, 10, "materials/") != 0) continue;
        if (p.compare(p.size() - 4, 4, ".vmt") != 0) continue;
        const std::string name = p.substr(10, p.size() - 14);  // strip "materials/" + ".vmt"
        xs::vmt::Material m;
        if (!r.LoadMaterial(name, m, &err)) continue;  // counted in the VMT sweep test
        // count patch shaders from the raw file: LoadMaterial returns them merged
        std::vector<uint8_t> raw;
        xs::vmt::Material rawM;
        if (misc.Read(p, raw, &err)) {
          std::string text(raw.begin(), raw.end());
          if (xs::vmt::Parse(text, rawM, &err) && rawM.isPatch) patches++;
        }
        if (m.Get("$basetexture").empty()) {
          noBase++;
          continue;
        }
        withBase++;
        xs::ImageRgba img;
        if (r.LoadTexture(name, img, &err)) {
          ok++;
        } else if (err.find("not found") != std::string::npos &&
                   m.Get("$basetexture").find("_rt_") != std::string::npos) {
          // render targets (_rt_*) are created at run time; they never ship
          runtime++;
        } else if (err.find("not found") != std::string::npos) {
          // dangling reference shipped by Valve: the VTF is absent from the install
          missing++;
        } else {
          // the file exists but does not parse or decode: a real bug
          if (decodeErrors++ < 5) std::printf("  decode error %s: %s\n", name.c_str(), err.c_str());
        }
      }
      std::printf("materials with $basetexture: %d resolved %d, runtime _rt_ %d, "
                  "missing in install %d, without: %d, patches: %d\n",
                  withBase, ok, runtime, missing, noBase, patches);
      CHECK(withBase > 1000, "corpus has thousands of textured materials");
      CHECK(decodeErrors == 0, "no texture that exists in the install fails to decode");
    } else {
      std::printf("FAIL open misc archive\n");
      g_fail++;
    }
  } else {
    std::printf("note: real material resolution skipped (set XS_HL2_DIR)\n");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
