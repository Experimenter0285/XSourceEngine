// xs_demo: P2 demo client - SDL2 window + OpenGL renderer + free-fly camera
// Usage: xs_demo <map.bsp> [content dirs...]
//   Source maps:  the game folder (e.g. ".../Half-Life 2/hl2") supplies materials
//   through its gameinfo.txt search paths; TOOLS/* faces are not drawn (as in-game).
// Fly: W/S forward+back (world-plane), A/D strafe, mouse look,
//      Space up, LCtrl down, LShift sprint, ESC quit.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <algorithm>

#include "game_menu.hpp"
#include "language.hpp"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#include <process.h>
#include <windows.h>
// windows.h defines CreateWindow/CreateWindowA as macros; platform.hpp has its
// own xs::platform::CreateWindow and the macro would rewrite the call.
#undef CreateWindow
#undef CreateWindowA
#undef CreateWindowW
#undef near
#undef far
#else
#include <unistd.h>
#endif
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <array>
#include <chrono>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "xsource/build_config.hpp"
#include "xsource/area_portals.hpp"
#include "xsource/entities.hpp"
#include "xsource/entity_io.hpp"
#include <memory>
#include "play_mode.hpp"
#include "console.hpp"
#include "cvars.hpp"
#include "settings.hpp"
#include "menu_art.hpp"
#include "audio.hpp"
#include "sound_world.hpp"
#include "material_system.hpp"
#include "phys_props.hpp"
#include "weapons.hpp"
#include "npc_weapons.hpp"
#include "npc_visual.hpp"
#include "nav_mesh.hpp"
#include "savegame.hpp"
#include "entity_save.hpp"
#include "player_save.hpp"
#include "physics_save.hpp"
#include "subtitles.hpp"
#include "scene.hpp"
#include "facial.hpp"
#include "effects.hpp"
#include "hdr_post.hpp"
#include "ui_canvas.hpp"
#include "ui_scenes.hpp"
#include "vgui_dialog.hpp"
#include "text_render.hpp"
#include "xsource/lightmap.hpp"
#include "xsource/fs.hpp"
#include "xsource/game_icon.hpp"
#include "xsource/memory_stats.hpp"
#include "xsource/pixels.hpp"
#include "xsource/platform.hpp"
#include "xsource/hud_animation.hpp"
#include "xsource/vtf.hpp"
#include "xsource/platform_ui.hpp"
#include "xsource/rhi.hpp"
#include "xsource/source_materials.hpp"
#include "xsource/static_props.hpp"
#include "xsource/prop_collision.hpp"
#include "xsource/studio_model.hpp"
#include "xsource/sysinfo.hpp"
#include "xsource/threads.hpp"
#include "xsource/xworld.hpp"
#include "xsource/vprof.hpp"
#include "xsource/world_vis.hpp"
#include "xsource/brush_entities.hpp"

namespace {

struct Group {
  uint32_t mesh = 0;
  uint32_t tex = 0;
  uint32_t lightmap = 0;  // atlas page, 0 = none (full brightness)
  bool blend = false;
  int blendMode = 0;        // the material: 0 opaque/alpha tested, 1 $translucent, 2 $additive
  float alpha = 1.f, alphaRef = 0.5f;
  xs::Vec3 centre;          // for the back-to-front order of the blended ones
  xs::Vec3 bbMin, bbMax;    // world AABB for the flashlight light-frustum cull
  bool staticProp = false;  // static prop geometry (r_drawstaticprops)
  bool cull = true;         // back faces culled (Source: all but $nocull materials)
  bool world = false;       // a world surface (WorldMeshLayout, DrawWorldMesh)
  xs::rhi::WorldMaterial wm;  // its material's textures and switches
  bool rtMonitor = false;   // the UnlitTwoTexture screen over the _rt_camera feed
  // the world faces in the mesh: {face, first index, index count} triples in
  // index order (the per-frame visibility draws only the visible ones' runs)
  std::vector<uint32_t> faceSpans;
  uint32_t indexCount = 0;
};

// split path by slashes into dir + basename
void SplitDirBase(const std::string& p, std::string& dir, std::string& base) {
  size_t slash = p.find_last_of("/\\");
  if (slash == std::string::npos) { dir = "."; base = p; return; }
  dir = slash == 0 ? "/" : p.substr(0, slash);
  base = p.substr(slash + 1);
}

// PPM capture of the current frame (CI/verification hook: XS_SCREENSHOT=
// path.ppm). The renderer's CaptureFrame is backend-aware (Vulkan reads the
// swapchain); the GL readback stays the fallback.
void CaptureScreenPpm(xs::rhi::IRenderer* renderer, const char* path, int w, int h) {
  if (!path || !*path || w <= 0 || h <= 0) return;
  if (!renderer) return;
  std::vector<uint8_t> rgb;
  int cw = 0, ch = 0;
  if (!renderer->CaptureFrame(rgb, cw, ch, w, h)) {
    std::fprintf(stderr, "[demo] capture: the backend returned no frame\n");
    return;
  }
  FILE* f = std::fopen(path, "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%d %d\n255\n", cw, ch);
  std::fwrite(rgb.data(), 1, rgb.size(), f);
  std::fclose(f);
  std::printf("[demo] screenshot saved: %s\n", path);
}

bool IsSourceWorld(const xs::XWorld& w) {
  return (int)w.format >= (int)xs::WorldFormat::Source17;
}

// engine-only materials are never drawn in game (nodraw, skybox markers, ...)
bool IsToolMaterial(const std::string& name) {
  std::string n = name;
  std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return n.rfind("tools/", 0) == 0;
}

struct DemoApp {
  xs::XWorld world;
  xs::io::AreaPortalState areaPortals;  // run-time areaportal state + area bits
  std::string mapName;  // the BSP's name: the env_cubemap textures live in materials/maps/<name>/
  xs::rhi::IRenderer* rend = nullptr;
  std::vector<Group> groups;
  size_t cullSpans_ = 0;  // the face spans the world pass culls (Build 0023 threshold)
  std::map<std::string, uint32_t> textureCache_;
  uint32_t rtDefaultTex_ = 0;  // _rt_* names: the empty feed until the camera pass runs
  uint32_t windowBlackTex_ = 0;  // the func_areaportalwindow brush: toolsblack 1x1
  std::vector<std::string> searchRoots;
  std::unique_ptr<xs::source::MaterialResolver> sourceMaterials;  // Source maps only

  // a material drawn by the Water shader (no $basetexture of its own)
  bool IsWaterMaterial(const std::string& name) {
    xs::vmt::Material m;
    if (!sourceMaterials || !sourceMaterials->LoadMaterial(name, m)) return false;
    std::string sh = m.shader;
    for (char& c : sh) c = (char)std::tolower((unsigned char)c);
    return sh == "water";
  }

  // whether a material is drawn from both sides: $nocull (fences, foliage) and
  // water (seen from below too); every other surface culls its back faces
  std::map<std::string, bool> noCullCache_;
  bool IsNoCullMaterial(const std::string& name) {
    auto it = noCullCache_.find(name);
    if (it != noCullCache_.end()) return it->second;
    bool two = false;
    xs::vmt::Material m;
    if (sourceMaterials && !name.empty() && sourceMaterials->LoadMaterial(name, m)) {
      std::string sh = m.shader;
      for (char& c : sh) c = (char)std::tolower((unsigned char)c);
      two = m.Get("$nocull") == "1" || sh == "water";
    }
    noCullCache_[name] = two;
    return two;
  }

  // a VTF by its texture path (a material's $bumpmap / $basetexture2 /
  // $envmapmask value), decoded and uploaded once; `post` may change the image
  // first (a mask made from an alpha channel); 0 when missing
  uint32_t GetVtfTexture(const std::string& texPath, const std::string& cacheTag = "",
                         const std::function<void(xs::ImageRgba&)>& post = {}) {
    if (texPath.empty() || !sourceMaterials) return 0;
    const std::string key = "vtf:" + cacheTag + ":" + texPath;
    if (auto it = textureCache_.find(key); it != textureCache_.end()) return it->second;
    uint32_t h = 0;
    if (auto pit = preparedVtfs_.find(key); pit != preparedVtfs_.end()) {
      // Build 0023: the image and its mip chain came from the pool
      if (pit->second.kind == 1) h = rend->CreateTexture(pit->second.img);
      preparedVtfs_.erase(pit);
    } else {
      xs::ImageRgba img;
      if (DecodeVtf(texPath, 0, img)) {
        img.mipmaps = true;
        if (post) post(img);
        h = rend->CreateTexture(img);
      }
    }
    textureCache_[key] = h;
    return h;
  }
  bool DecodeVtf(const std::string& texPath, int face, xs::ImageRgba& out) {
    std::string n = texPath;
    for (char& c : n) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    if (n.rfind("materials/", 0) != 0) n = "materials/" + n;
    if (n.size() < 4 || n.compare(n.size() - 4, 4, ".vtf") != 0) n += ".vtf";
    std::vector<uint8_t> data;
    if (!sourceMaterials->Files().ReadFile(n, data)) return false;
    xs::vtf::Info info;
    std::string err;
    if (!xs::vtf::ParseHeader(data.data(), data.size(), info, &err)) return false;
    if (face >= info.faces) return false;
    return xs::vtf::DecodeHighResMip(data.data(), data.size(), info, 0, 0, face, out, &err);
  }
  // an environment map (the six faces of a cubemap VTF, +X -X +Y -Y +Z -Z in
  // the cube conventions the shaders sample with world vectors) flattened
  // into an octahedral 2D map; "env_cubemap" takes the map's nearest
  // env_cubemap sample (materials/maps/<map>/c<x>_<y>_<z>.vtf)
  uint32_t GetEnvMap(std::string name, const xs::Vec3& nearPoint) {
    std::string low = name;
    for (char& c : low) c = (char)std::tolower((unsigned char)c);
    if (low == "env_cubemap") {
      if (world.cubemaps.empty()) return 0;
      size_t best = 0;
      for (size_t i = 1; i < world.cubemaps.size(); i++)
        if ((world.cubemaps[i].origin - nearPoint).Length() < (world.cubemaps[best].origin - nearPoint).Length()) best = i;
      const xs::Vec3& o = world.cubemaps[best].origin;
      char b[256];
      std::snprintf(b, sizeof b, "maps/%s/c%d_%d_%d", mapName.c_str(), (int)o.x, (int)o.y, (int)o.z);
      name = b;
    }
    const std::string key = "env:" + name;
    if (auto it = textureCache_.find(key); it != textureCache_.end()) return it->second;
    xs::ImageRgba faces[6];
    bool ok = true;
    for (int f = 0; f < 6 && ok; f++) ok = DecodeVtf(name, f, faces[f]) && faces[f].w > 0;
    uint32_t h = 0;
    if (ok) {
      constexpr int N = 128;
      xs::ImageRgba oct;
      oct.w = oct.h = N;
      oct.pixels.resize((size_t)N * N * 4);
      for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
          float px = (x + 0.5f) / N * 2.f - 1.f, py = (y + 0.5f) / N * 2.f - 1.f;
          xs::Vec3 d(px, py, 1.f - std::fabs(px) - std::fabs(py));
          if (d.z < 0.f) {
            const float ox = (1.f - std::fabs(py)) * (px >= 0.f ? 1.f : -1.f);
            const float oy = (1.f - std::fabs(px)) * (py >= 0.f ? 1.f : -1.f);
            d.x = ox;
            d.y = oy;
          }
          // the cube face and its (s, t) (the GL/D3D cube conventions)
          const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
          int f;
          float sc, tc, ma;
          if (ax >= ay && ax >= az) { ma = ax; f = d.x > 0 ? 0 : 1; sc = d.x > 0 ? -d.z : d.z; tc = -d.y; }
          else if (ay >= az) { ma = ay; f = d.y > 0 ? 2 : 3; sc = d.x; tc = d.y > 0 ? d.z : -d.z; }
          else { ma = az; f = d.z > 0 ? 4 : 5; sc = d.z > 0 ? d.x : -d.x; tc = -d.y; }
          const xs::ImageRgba& fi = faces[f];
          const int sx = std::clamp((int)((sc / ma * 0.5f + 0.5f) * fi.w), 0, fi.w - 1);
          const int sy = std::clamp((int)((tc / ma * 0.5f + 0.5f) * fi.h), 0, fi.h - 1);
          const uint8_t* sp = &fi.pixels[((size_t)sy * fi.w + sx) * 4];
          uint8_t* dp = &oct.pixels[((size_t)y * N + x) * 4];
          dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = 255;
        }
      h = rend->CreateTexture(oct);
    } else {
      static int reported = 0;
      if (reported++ < 3) std::printf("[demo] envmap %s: no cubemap faces\n", name.c_str());
    }
    textureCache_[key] = h;
    return h;
  }

  // the material system's description of a material (material_system.hpp), cached
  std::map<std::string, xs::demo::MaterialInfo> materialInfo_;
  const xs::demo::MaterialInfo& MaterialOf(const std::string& name) {
    auto it = materialInfo_.find(name);
    if (it != materialInfo_.end()) return it->second;
    xs::demo::MaterialInfo mi;
    xs::vmt::Material m;
    if (sourceMaterials && sourceMaterials->LoadMaterial(name, m)) mi = xs::demo::DescribeMaterial(m);
    return materialInfo_.emplace(name, std::move(mi)).first->second;
  }
  // a group's draw state from its material
  void ApplyMaterial(Group& g, const std::string& name) {
    const xs::demo::MaterialInfo& mi = MaterialOf(name);
    g.blendMode = mi.additive ? 2 : mi.translucent ? 1 : 0;
    g.alpha = mi.alpha;
    g.alphaRef = mi.alphatest ? mi.alphaRef : 0.5f;
    if (mi.alpha < 1.f && g.blendMode == 0) g.blendMode = 1;  // $alpha < 1 blends
    if (mi.unlit && !g.staticProp) g.lightmap = 0;              // UnlitGeneric: the texture as is
  }
  // the world surface's material textures (LightmappedGeneric / WorldVertexTransition)
  // the Water material (water_ps2x_helper, сверено, код свой): $normalmap is
  // the normal the shader reads (the $bumpmap of water is a dudv map of the
  // distortion, not used here); $scroll1/$scroll2 move the two extra samples,
  // $refractamount bends the refraction, $reflectamount/$reflecttint scale the
  // reflection of $envmap, $fogcolor tints the refraction
  void ApplyWater(Group& g, const xs::vmt::Material& m) {
    xs::rhi::WorldMaterial& wm = g.wm;
    wm.water = true;
    wm.base = g.tex;
    const std::string nm = m.Get("$normalmap");
    wm.bump = GetVtfTexture(nm.empty() ? std::string("dev/water_normal") : nm);
    wm.hasBump = wm.bump != 0;
    auto vec = [&](const char* k, float a, float b, float& x, float& y) {
      const std::string v = m.Get(k);
      if (v.empty()) { x = a; y = b; return; }
      const xs::Vec3 c = xs::demo::detail::ParseColour(v);
      x = c.x; y = c.y;
    };
    vec("$scroll1", 0.02f, 0.02f, wm.scroll[0], wm.scroll[1]);
    vec("$scroll2", -0.1f, 0.1f, wm.scroll[2], wm.scroll[3]);
    // the rates: the shader gets the offsets of this frame (drawGroup multiplies by time)
    auto num = [&](const char* k, float def) {
      const std::string v = m.Get(k);
      return v.empty() ? def : (float)std::atof(v.c_str());
    };
    wm.refractAmount = num("$refractamount", 0.4f);
    wm.reflectAmount = num("$reflectamount", 1.f);
    if (const std::string f = m.Get("$fogcolor"); !f.empty()) {
      const xs::Vec3 c = xs::demo::detail::ParseColour(f);
      wm.fogColor[0] = c.x; wm.fogColor[1] = c.y; wm.fogColor[2] = c.z;
    }
    if (const std::string t = m.Get("$reflecttint"); !t.empty()) {
      const xs::Vec3 c = xs::demo::detail::ParseColour(t);
      wm.envTint[0] = c.x; wm.envTint[1] = c.y; wm.envTint[2] = c.z;
    }
    const std::string env = m.Get("$envmap");
    if (!env.empty()) {
      wm.env = GetEnvMap(env, g.centre);
      wm.hasEnv = wm.env != 0;
    }
  }

  void ApplyWorldMaterial(Group& g, const std::string& name, bool bumpedFaces, bool tangents = true) {
    xs::vmt::Material m;
    if (!sourceMaterials || !sourceMaterials->LoadMaterial(name, m)) return;
    const xs::demo::MaterialInfo& mi = MaterialOf(name);
    // Water: the Water shader (refraction of the frame, the reflection cube,
    // two scrolled normal maps, the fog colour), see ApplyWater
    if (mi.family == xs::demo::MaterialInfo::Family::Water) {
      ApplyWater(g, m);
      return;
    }
    xs::rhi::WorldMaterial& wm = g.wm;
    wm.base = g.tex;
    wm.lightmap = g.lightmap;
    if (mi.family == xs::demo::MaterialInfo::Family::WorldTransition && !mi.base2.empty()) {
      wm.base2 = GetVtfTexture(mi.base2);
      wm.hasBase2 = wm.base2 != 0;
    }
    auto fval = [&](const char* k, float def) {
      const std::string v = m.Get(k);
      return v.empty() ? def : (float)std::atof(v.c_str());
    };
    auto on = [&](const char* k) {
      const std::string v = m.Get(k);
      return !v.empty() && v != "0";
    };
    // $detail: the detail texture at $detailscale of the base's coordinates,
    // combined by $detailblendmode (TextureCombine's modes) with $detailblendfactor
    if (const std::string d = m.Get("$detail"); !d.empty()) {
      wm.detail = GetVtfTexture(d);
      wm.detailScale = fval("$detailscale", 4.f);
      wm.detailFactor = fval("$detailblendfactor", 1.f);
      wm.detailMode = wm.detail ? (int)fval("$detailblendmode", 0.f) : -1;
    }
    // $selfillum: lerp(lit, $selfillumtint * albedo, the mask), the mask being
    // $selfillummask, else the base texture's alpha
    if (on("$selfillum")) {
      wm.selfIllum = true;
      if (const std::string sm = m.Get("$selfillummask"); !sm.empty()) {
        wm.selfIllumMask = GetVtfTexture(sm);
      } else {
        wm.selfIllumMask = GetVtfTexture(mi.base, "selfalpha", [](xs::ImageRgba& img) {
          for (size_t k = 0; k + 3 < img.pixels.size(); k += 4)
            img.pixels[k] = img.pixels[k + 1] = img.pixels[k + 2] = img.pixels[k + 3];
        });
      }
      if (const std::string t = m.Get("$selfillumtint"); !t.empty()) {
        const xs::Vec3 c = xs::demo::detail::ParseColour(t);
        wm.selfIllumTint[0] = c.x; wm.selfIllumTint[1] = c.y; wm.selfIllumTint[2] = c.z;
      }
    }
    const std::string bump = m.Get("$bumpmap");
    if (tangents && !bump.empty() && m.Get("$ssbump") != "1") {  // (ssbump maps are not tangent normals)
      wm.bump = GetVtfTexture(bump);
      wm.hasBump = wm.bump != 0;
      wm.bumpLightmaps = wm.hasBump && bumpedFaces && g.lightmap != 0;
      if (wm.hasBase2)
        if (const std::string b2 = m.Get("$bumpmap2"); !b2.empty()) wm.bump2 = GetVtfTexture(b2);
    }
    // Source's phong: a specular lobe driven by the flashlight (the direct
    // light the world has here). $phongexponent is the gloss; $phongboost and
    // $phongtint scale it; $basemapalphaphongmask turns base alpha into the mask.
    if (on("$phong")) {
      wm.hasPhong = true;
      wm.phongExponent = std::max(1.f, fval("$phongexponent", 8.f));
      wm.phongBoost = std::max(0.f, fval("$phongboost", 1.f));
      wm.phongBaseAlphaMask = on("$basemapalphaphongmask");
      if (const std::string t = m.Get("$phongtint"); !t.empty()) {
        const xs::Vec3 c = xs::demo::detail::ParseColour(t);
        wm.phongTint[0] = c.x; wm.phongTint[1] = c.y; wm.phongTint[2] = c.z;
      }
    }
    const std::string env = m.Get("$envmap");
    // UnlitTwoTexture has no envmap path on Source's dx9 (unlittwotexture_dx9
    // / unlittwotexture_ps2x.fxc: base * base2 * modulation, no cube sample):
    // the Combine shield walls carry $envmap env_cubemap, but Source does not
    // render it there, and the full-strength reflection washed the scene out
    if (!env.empty() && mi.shader.rfind("unlittwotexture", 0) != 0) {
      wm.env = GetEnvMap(env, g.centre);
      wm.hasEnv = wm.env != 0;
      if (const std::string t = m.Get("$envmaptint"); !t.empty()) {
        const xs::Vec3 c = xs::demo::detail::ParseColour(t);
        wm.envTint[0] = c.x; wm.envTint[1] = c.y; wm.envTint[2] = c.z;
      }
      if (const std::string c = m.Get("$envmapcontrast"); !c.empty()) wm.envContrast = (float)std::atof(c.c_str());
      if (const std::string c = m.Get("$envmapsaturation"); !c.empty())
        wm.envSaturation = (float)std::atof(c.c_str());
      auto flag = [&](const char* k) { const std::string v = m.Get(k); return !v.empty() && v != "0"; };
      if (flag("$normalmapalphaenvmapmask") && wm.hasBump) {
        wm.maskFromBumpAlpha = true;
      } else if (flag("$basealphaenvmapmask")) {
        // the base texture's alpha, reversed (specularFactor *= 1 - alpha)
        wm.mask = GetVtfTexture(mi.base, "invalpha", [](xs::ImageRgba& img) {
          for (size_t k = 0; k + 3 < img.pixels.size(); k += 4)
            img.pixels[k] = img.pixels[k + 1] = img.pixels[k + 2] = (uint8_t)(255 - img.pixels[k + 3]);
        });
      } else if (const std::string mk = m.Get("$envmapmask"); !mk.empty()) {
        wm.mask = GetVtfTexture(mk);
      }
    }
    // The UnlitTwoTexture screen over the render target camera's feed
    // (func_monitor): the base texture is the engine's "_rt_camera" and
    // $texture2 is the screen's own overlay (HL2's dev_combinemonitor_*:
    // dev_combinescanline over "_rt_camera", a TextureScroll proxy rides it)
    if (mi.family == xs::demo::MaterialInfo::Family::Unlit) {
      if (xs::demo::detail::Lower(mi.base).rfind("_rt_", 0) == 0) g.rtMonitor = true;
      if (const std::string t2 = m.Get("$texture2"); !t2.empty()) {
        wm.overlay = GetSourceTexture(t2);
        wm.hasOverlay = wm.overlay != 0;
      }
    }
  }

  // Source material -> $basetexture -> GL texture (cached per name)
  // the "_rt_*" materials are the engine's render targets (CRenderTargets:
  // _rt_camera of func_monitor etc.): no texture file exists, so the missing
  // texture is a persistent 256x256 dark frame until a camera pass fills it
  uint32_t RtFallbackTexture() {
    if (!rtDefaultTex_) {
      xs::ImageRgba rt;
      rt.w = 256;
      rt.h = 256;
      rt.pixels.assign(256 * 256 * 4, 0);
      rtDefaultTex_ = rend->CreateTexture(rt);
    }
    return rtDefaultTex_;
  }

  // Build 0023 (xsource_mcore): the parallel map load. The CPU half of
  // GetSourceTexture (the $basetexture read, the VTF decode, the alpha/$color
  // processing) runs ahead of time on the worker pool; the renderer's
  // CreateTexture stays on the main thread. The decoded images wait here until
  // their group is uploaded, a small window at a time (a whole map's decoded
  // RGBA at once would be hundreds of megabytes).
  struct PreparedTexture {
    xs::ImageRgba img;
    std::string err;
    uint8_t kind = 0;  // 0: missing, 1: an image, 2: the flat water colour
  };
  std::map<std::string, PreparedTexture> preparedTextures_;
  std::map<std::string, PreparedTexture> preparedVtfs_;  // "vtf:<tag>:<path>" keys

  // a VTF by path with the small post passes GetVtfTexture applies: 1 makes a
  // mask of the alpha channel ($selfillum without $selfillummask), 2 the
  // reversed alpha ($basealphaenvmapmask)
  PreparedTexture DecodeVtfCpu(const std::string& path, int post) {
    PreparedTexture p;
    if (!DecodeVtf(path, 0, p.img)) return p;
    p.kind = 1;
    p.img.mipmaps = true;
    if (post == 1) {
      for (size_t k = 0; k + 3 < p.img.pixels.size(); k += 4)
        p.img.pixels[k] = p.img.pixels[k + 1] = p.img.pixels[k + 2] = p.img.pixels[k + 3];
    } else if (post == 2) {
      for (size_t k = 0; k + 3 < p.img.pixels.size(); k += 4)
        p.img.pixels[k] = p.img.pixels[k + 1] = p.img.pixels[k + 2] = (uint8_t)(255 - p.img.pixels[k + 3]);
    }
    xs::BuildMipChain(p.img, p.img.mipChain);
    return p;
  }

  // the CPU half of GetSourceTexture. Safe on a worker: it only reads the
  // material files and the material-info cache, which PrefetchTextures fills
  // before the first job runs.
  PreparedTexture DecodeTextureCpu(const std::string& name) {
    PreparedTexture p;
    if (sourceMaterials && sourceMaterials->LoadTexture(name, p.img, &p.err)) {
      p.kind = 1;
      p.img.mipmaps = true;  // world and model materials sample a mip chain
      // the base texture's alpha cuts texels out only for $alphatest /
      // $translucent materials; elsewhere Source keeps it for the envmap or
      // specular mask, so it must not punch holes
      const xs::demo::MaterialInfo& mi = MaterialOf(name);
      const bool keepAlpha = mi.alphatest || mi.translucent || mi.additive;
      if (!keepAlpha) {
        for (size_t k = 3; k < p.img.pixels.size(); k += 4) p.img.pixels[k] = 255;
        p.img.hasTransparency = false;
      }
      // $color / $color2: the material's tint, baked into its texels
      if (mi.color.x != 1.f || mi.color.y != 1.f || mi.color.z != 1.f)
        for (size_t k = 0; k + 3 < p.img.pixels.size(); k += 4) {
          p.img.pixels[k] = (uint8_t)std::clamp(p.img.pixels[k] * mi.color.x, 0.f, 255.f);
          p.img.pixels[k + 1] = (uint8_t)std::clamp(p.img.pixels[k + 1] * mi.color.y, 0.f, 255.f);
          p.img.pixels[k + 2] = (uint8_t)std::clamp(p.img.pixels[k + 2] * mi.color.z, 0.f, 255.f);
        }
      // the mip chain belongs to the workers too: CreateTexture then only copies
      // the levels to the GPU (the chain is built from the final, tinted image)
      xs::BuildMipChain(p.img, p.img.mipChain);
      return p;
    }
    // water has no $basetexture: a flat dark colour instead of the checker
    if (MaterialOf(name).family == xs::demo::MaterialInfo::Family::Water) {
      p.kind = 2;
      return p;
    }
    // a texture-only name ($texture2 of UnlitTwoTexture etc.): a .vtf, no .vmt
    if (DecodeVtf(name, 0, p.img)) {
      p.kind = 1;
      p.img.mipmaps = true;
      xs::BuildMipChain(p.img, p.img.mipChain);
      return p;
    }
    return p;
  }

  // decodes the CPU side of `names` on the pool; a name already uploaded or
  // prepared is skipped, and so is an engine render target (no file exists)
  void PrefetchTextures(const std::vector<std::string>& names) {
    if (!sourceMaterials || names.empty()) return;
    std::vector<std::string> todo;
    std::set<std::string> seen;
    for (const std::string& name : names) {
      if (name.empty()) continue;
      if (textureCache_.count("src:" + name) || preparedTextures_.count(name)) continue;
      if (xs::demo::detail::Lower(name).rfind("_rt_", 0) == 0) continue;
      if (xs::demo::detail::Lower(MaterialOf(name).base).rfind("_rt_", 0) == 0) continue;
      if (!seen.insert(name).second) continue;
      todo.push_back(name);
    }
    if (todo.empty()) return;
    // the secondary textures the world shader asks for (bump, detail, masks):
    // the same CPU decode, so their VTF reads and mip chains run on the pool
    // too; the names and their keys are the ones GetVtfTexture will look up
    struct VtfReq {
      std::string path, tag;
      int post = 0;
    };
    std::vector<VtfReq> vtfs;
    std::set<std::string> vtfSeen;
    auto wantVtf = [&](const std::string& path, const std::string& tag, int post) {
      if (path.empty()) return;
      const std::string key = "vtf:" + tag + ":" + path;
      if (textureCache_.count(key) || preparedVtfs_.count(key)) return;
      if (!vtfSeen.insert(key).second) return;
      vtfs.push_back({path, tag, post});
    };
    for (const std::string& name : todo) {
      xs::vmt::Material m;
      if (!sourceMaterials->LoadMaterial(name, m)) continue;
      const xs::demo::MaterialInfo& mi = MaterialOf(name);
      wantVtf(mi.base2, "", 0);
      wantVtf(m.Get("$detail"), "", 0);
      if (m.Get("$ssbump") != "1") wantVtf(m.Get("$bumpmap"), "", 0);
      if (!mi.base2.empty()) wantVtf(m.Get("$bumpmap2"), "", 0);
      if (const std::string sm = m.Get("$selfillummask"); !sm.empty()) {
        wantVtf(sm, "", 0);
      } else if (const std::string si = m.Get("$selfillum"); !si.empty() && si != "0") {
        wantVtf(mi.base, "selfalpha", 1);
      }
      if (const std::string a = m.Get("$basealphaenvmapmask"); !a.empty() && a != "0" && !m.Get("$envmap").empty())
        wantVtf(mi.base, "invalpha", 2);
      else
        wantVtf(m.Get("$envmapmask"), "", 0);
    }
    std::vector<PreparedTexture> decoded(todo.size()), decodedV(vtfs.size());
    xs::threads::ParallelFor(todo.size(), [&](size_t i) { decoded[i] = DecodeTextureCpu(todo[i]); });
    xs::threads::ParallelFor(vtfs.size(), [&](size_t i) { decodedV[i] = DecodeVtfCpu(vtfs[i].path, vtfs[i].post); });
    for (size_t i = 0; i < todo.size(); i++) preparedTextures_[todo[i]] = std::move(decoded[i]);
    for (size_t i = 0; i < vtfs.size(); i++)
      preparedVtfs_["vtf:" + vtfs[i].tag + ":" + vtfs[i].path] = std::move(decodedV[i]);
  }

  uint32_t GetSourceTexture(const std::string& name) {
    if (name.empty() || !sourceMaterials) return 0;
    if (xs::demo::detail::Lower(name).rfind("_rt_", 0) == 0) return RtFallbackTexture();
    // a material whose $basetexture is an RT name (func_monitor's screen: its
    // surface's texture name is dev_combinemonitor_*, the vmt's base is
    // "_rt_camera"): the base is the engine's render target, not a file
    if (xs::demo::detail::Lower(MaterialOf(name).base).rfind("_rt_", 0) == 0) return RtFallbackTexture();
    const std::string key = "src:" + name;
    auto it = textureCache_.find(key);
    if (it != textureCache_.end()) return it->second;
    uint32_t h = 0;
    // a prefetched image waits in preparedTextures_ (Build 0023); otherwise the
    // CPU half runs here, exactly as the prefetch would have done it
    PreparedTexture p;
    if (auto pit = preparedTextures_.find(name); pit != preparedTextures_.end()) {
      p = std::move(pit->second);
      preparedTextures_.erase(pit);
    } else {
      p = DecodeTextureCpu(name);
    }
    if (p.kind == 1) {
      h = rend->CreateTexture(p.img);
    } else if (p.kind == 2) {
      // water has no $basetexture (its shader draws reflection and refraction,
      // which the engine does not have yet): a flat dark water colour instead of
      // the missing-texture checker
      xs::ImageRgba water;
      water.w = water.h = 1;
      water.pixels = {38, 58, 66, 255};
      h = rend->CreateTexture(water);
    } else {
      static int reported = 0;
      if (reported++ < 5)
        std::printf("[demo] texture %s (shader %s): %s\n", name.c_str(), MaterialOf(name).shader.c_str(), p.err.c_str());
    }
    textureCache_[key] = h;
    return h;
  }


  // static props of the map (the 'sprp' game lump), read with the map file
  std::vector<xs::StaticProp> staticProps;

  // Static props: each prop's model is placed in the world (rotation from its
  // angles, then its origin) and batched by texture into lit meshes like the
  // world's. Lighting is a shade from the normal for now (the map's baked prop
  // lighting is not read yet); props are drawn but do not collide yet.
  void BuildStaticProps() {
    if (!sourceMaterials || staticProps.empty()) return;
    struct Batch {
      std::vector<xs::Vec3> nrm;  // world normal per vertex (triangle orientation)
      std::vector<float> vtx;
      std::vector<uint32_t> idx;
    };
    std::map<std::string, std::unique_ptr<xs::StudioModel>> models;  // null: failed
    int failed = 0;
    // Build 0023: the prop build runs in three phases. The models load and the
    // material candidates resolve here first (both create GPU textures: the
    // renderer stays on this thread); then the pool transforms and lights every
    // prop into its own batches, which this thread merges in map order.
    for (const xs::StaticProp& sp : staticProps) {
      if (models.count(sp.model)) continue;
      auto m = std::make_unique<xs::StudioModel>();
      std::string err;
      if (!xs::LoadStudioModel(sourceMaterials->Files(), sp.model, *m, &err)) {
        if (failed++ < 5) std::printf("[demo] prop model: %s\n", err.c_str());
        m.reset();
      }
      models.emplace(sp.model, std::move(m));
    }
    std::map<std::string, std::string> materialOf;  // model|ref|skin -> material
    // Build 0023: the candidates' base textures decode on the pool before the
    // serial resolve (GetSourceTexture then only uploads the prepared image)
    {
      std::vector<std::string> candidates;
      for (const xs::StaticProp& sp : staticProps) {
        auto it = models.find(sp.model);
        if (it == models.end() || !it->second) continue;
        for (const xs::StudioMesh& mesh : it->second->meshes)
          for (const std::string& c : xs::StudioMaterialCandidates(*it->second, mesh.material, sp.skin))
            candidates.push_back(c);
      }
      PrefetchTextures(candidates);
    }
    for (const xs::StaticProp& sp : staticProps) {
      auto it = models.find(sp.model);
      if (it == models.end() || !it->second) continue;
      const xs::StudioModel& m = *it->second;
      for (const xs::StudioMesh& mesh : m.meshes) {
        const std::string key = sp.model + "|" + std::to_string(mesh.material) + "|" + std::to_string(sp.skin);
        if (materialOf.count(key)) continue;
        std::string chosen;
        for (const std::string& c : xs::StudioMaterialCandidates(m, mesh.material, sp.skin))
          if (GetSourceTexture(c)) {
            chosen = c;
            break;
          }
        materialOf.emplace(key, chosen);
      }
    }
    struct PropResult {
      std::map<std::string, Batch> byMaterial;  // texture material -> geometry
      bool placed = false;
      int baked = 0, cube = 0;
    };
    std::vector<PropResult> results(staticProps.size());
    const xs::Vec3 light = xs::Vec3(0.4f, 0.3f, 0.86f) * (1.f / xs::Vec3(0.4f, 0.3f, 0.86f).Length());
    // linear light (1 = full) to the vertex colour the way Source shows light:
    // gamma 2.2, up to twice full (overbright), the same as the world's lightmaps
    auto toColour = [](float v) { return std::min(std::pow(std::max(v, 0.f), 1.f / 2.2f), 2.f); };
    xs::threads::ParallelFor(staticProps.size(), [&](size_t pi) {
      const xs::StaticProp& sp = staticProps[pi];
      PropResult& res = results[pi];
      auto it = models.find(sp.model);
      if (it == models.end() || !it->second) return;
      const xs::StudioModel& m = *it->second;
      float r[3][3];
      xs::AngleMatrix(sp.angles, r);
      // the prop's light: the map's baked vertex colours (sp_N.vhv in its PAKFILE)
      // when they fit the model, else the ambient cube at the prop's lighting point
      std::vector<xs::Vec3> baked;  // per model vertex; x < 0: none
      {
        std::vector<uint8_t> vhv;
        std::vector<std::vector<uint32_t>> lod0;
        if (sourceMaterials->Files().ReadFile("sp_" + std::to_string(pi) + ".vhv", vhv) &&
            xs::ReadPropVertexLighting(vhv, lod0) && (int)lod0.size() == m.lod0MeshCount) {
          baked.assign(m.positions.size(), xs::Vec3(-1.f, -1.f, -1.f));
          for (const xs::StudioMesh& mesh : m.meshes) {
            if (mesh.hwSeq < 0 || (size_t)mesh.hwSeq >= lod0.size()) continue;
            const std::vector<uint32_t>& cols = lod0[(size_t)mesh.hwSeq];
            if (cols.size() != mesh.hwVerts.size()) continue;
            for (size_t k = 0; k < cols.size(); k++) {
              const uint32_t c = cols[k];  // bytes B, G, R, A
              baked[mesh.hwVerts[k]] = xs::Vec3(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f,
                                                (c & 255) / 255.f);
            }
          }
          res.baked++;
        }
      }
      xs::Vec3 cube[6];
      bool haveCube = false;
      if (baked.empty()) {
        // Source: the lighting origin when the prop names one, else the model's
        // illumination point placed with the prop
        const xs::Vec3 ip = m.illumPosition * sp.scale;
        const xs::Vec3 at = (sp.flags & xs::kStaticPropUseLightingOrigin)
                                ? sp.lightingOrigin
                                : xs::Vec3(r[0][0] * ip.x + r[0][1] * ip.y + r[0][2] * ip.z + sp.origin.x,
                                           r[1][0] * ip.x + r[1][1] * ip.y + r[1][2] * ip.z + sp.origin.y,
                                           r[2][0] * ip.x + r[2][1] * ip.y + r[2][2] * ip.z + sp.origin.z);
        haveCube = xs::AmbientCubeAt(world, at, cube);
        if (haveCube) res.cube++;
      }
      std::vector<int64_t> remap(m.positions.size(), -1);
      for (const xs::StudioMesh& mesh : m.meshes) {
        // the first candidate material that has a texture (resolved above)
        const std::string key = sp.model + "|" + std::to_string(mesh.material) + "|" + std::to_string(sp.skin);
        const auto mo = materialOf.find(key);
        Batch& b = res.byMaterial[mo == materialOf.end() ? std::string() : mo->second];
        const size_t firstIdx = b.idx.size();
        std::fill(remap.begin(), remap.end(), -1);
        for (uint32_t vi : mesh.indices) {
          if (remap[vi] < 0) {
            remap[vi] = (int64_t)(b.vtx.size() / 21);
            const xs::Vec3& p = m.positions[vi];
            const xs::Vec3& n = m.normals[vi];
            const float s = sp.scale;
            const xs::Vec3 wp(r[0][0] * p.x * s + r[0][1] * p.y * s + r[0][2] * p.z * s + sp.origin.x,
                              r[1][0] * p.x * s + r[1][1] * p.y * s + r[1][2] * p.z * s + sp.origin.y,
                              r[2][0] * p.x * s + r[2][1] * p.y * s + r[2][2] * p.z * s + sp.origin.z);
            const xs::Vec3 wn(r[0][0] * n.x + r[0][1] * n.y + r[0][2] * n.z,
                              r[1][0] * n.x + r[1][1] * n.y + r[1][2] * n.z,
                              r[2][0] * n.x + r[2][1] * n.y + r[2][2] * n.z);
            xs::Vec3 col;
            if (!baked.empty() && baked[vi].x >= 0.f) {
              const xs::Vec3& L = baked[vi];
              col = xs::Vec3(toColour(L.x), toColour(L.y), toColour(L.z));
            } else if (haveCube) {
              const xs::Vec3 L = xs::AmbientLight(cube, wn);
              col = xs::Vec3(toColour(L.x), toColour(L.y), toColour(L.z));
            } else {  // no light data: a shade from the normal
              const float shade = 0.45f + 0.55f * std::max(0.f, wn.Dot(light));
              col = xs::Vec3(shade, shade, shade);
            }
            // the world layout (WorldMeshLayout): the normal, no tangents (props have
            // no normal maps), no bump lightmaps, no blend
            const float vtx[21] = {wp.x, wp.y, wp.z, m.uvs[vi * 2], m.uvs[vi * 2 + 1],
                                   col.x, col.y, col.z, 0.f, 0.f,
                                   wn.x, wn.y, wn.z, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
            b.vtx.insert(b.vtx.end(), vtx, vtx + 21);
            b.nrm.push_back(wn);
          }
          b.idx.push_back((uint32_t)remap[vi]);
        }
        // the triangles wound like the BSP faces (clockwise seen from the front,
        // the side the vertex normals face), so back-face culling keeps the outside
        for (size_t t = firstIdx; t + 2 < b.idx.size(); t += 3) {
          auto P = [&](uint32_t i) { return xs::Vec3(b.vtx[i * 21], b.vtx[i * 21 + 1], b.vtx[i * 21 + 2]); };
          const xs::Vec3 a = P(b.idx[t]), c1 = P(b.idx[t + 1]), c2 = P(b.idx[t + 2]);
          const xs::Vec3 n = b.nrm[b.idx[t]] + b.nrm[b.idx[t + 1]] + b.nrm[b.idx[t + 2]];
          if ((c1 - a).Cross(c2 - a).Dot(n) > 0.f) std::swap(b.idx[t + 1], b.idx[t + 2]);
        }
      }
      res.placed = true;
    });
    // merge the per-prop batches in prop order: the indices shift by the
    // destination's vertex count (the winding was fixed per prop above)
    std::map<std::string, Batch> batches;  // texture material -> geometry
    int placed = 0, bakedProps = 0, cubeProps = 0;
    for (PropResult& r : results) {
      placed += r.placed ? 1 : 0;
      bakedProps += r.baked;
      cubeProps += r.cube;
      for (auto& [name, b] : r.byMaterial) {
        Batch& dst = batches[name];
        const uint32_t base = (uint32_t)(dst.vtx.size() / 21);
        dst.vtx.insert(dst.vtx.end(), b.vtx.begin(), b.vtx.end());
        dst.nrm.insert(dst.nrm.end(), b.nrm.begin(), b.nrm.end());
        dst.idx.reserve(dst.idx.size() + b.idx.size());
        for (uint32_t ix : b.idx) dst.idx.push_back(ix + base);
      }
    }
    size_t tris = 0;
    // Build 0023: the batches' secondary textures (bump, detail, masks) decode
    // on the pool before the serial upload of the groups
    {
      std::vector<std::string> names;
      names.reserve(batches.size());
      for (const auto& kv : batches) names.push_back(kv.first);
      PrefetchTextures(names);
    }
    for (auto& [name, b] : batches) {
      if (b.idx.empty()) continue;
      Group g;
      g.tex = name.empty() ? 0 : GetSourceTexture(name);
      g.lightmap = 0;  // full brightness: the vertex shade lights the prop
      g.staticProp = true;
      g.cull = !IsNoCullMaterial(name);
      ApplyMaterial(g, name);
      {
        xs::Vec3 c(0, 0, 0);
        const size_t nv = b.vtx.size() / 21;
        g.bbMin = xs::Vec3(1e30f, 1e30f, 1e30f);
        g.bbMax = xs::Vec3(-1e30f, -1e30f, -1e30f);
        for (size_t k = 0; k < nv; k++) {
          const xs::Vec3 p(b.vtx[k * 21], b.vtx[k * 21 + 1], b.vtx[k * 21 + 2]);
          c = c + p;
          g.bbMin.x = std::min(g.bbMin.x, p.x); g.bbMin.y = std::min(g.bbMin.y, p.y); g.bbMin.z = std::min(g.bbMin.z, p.z);
          g.bbMax.x = std::max(g.bbMax.x, p.x); g.bbMax.y = std::max(g.bbMax.y, p.y); g.bbMax.z = std::max(g.bbMax.z, p.z);
        }
        g.centre = nv ? c * (1.f / (float)nv) : c;
      }
      ApplyWorldMaterial(g, name, false, false);
      g.world = true;
      g.mesh = rend->CreateWorldMesh(b.vtx.data(), b.vtx.size() * 4, b.idx.data(), b.idx.size());
      tris += b.idx.size() / 3;
      groups.push_back(g);
    }
    std::printf("[demo] static props: %d of %zu placed, %zu models (%d failed), %zu batches, %zu tris\n",
                placed, staticProps.size(), models.size(), failed, batches.size(), tris);
    std::printf("[demo] static prop light: %d baked (sp_N.vhv), %d ambient cube, %d shade only\n",
                bakedProps, cubeProps, placed - bakedProps - cubeProps);
    preparedTextures_.clear();
    preparedVtfs_.clear();
  }

  // the solid static props join the world's collision (their .phy convex pieces,
  // or the turned model box) as brushes, so the player's trace stops at them
  void AddPropCollision() {
    if (!sourceMaterials || staticProps.empty()) return;
    xs::PropCollisionStats st;
    xs::AddStaticPropCollision(world, staticProps, sourceMaterials->Files(), &st);
    std::printf("[demo] prop collision: %d props (%d convex pieces, %d boxes), %d not solid, %d failed\n",
                st.props, st.pieces, st.boxes, st.notSolid, st.failed);
  }

  // the physics props (vphysics shim over Box3D): built once the static props'
  // collision is in the brush list, because the physics world is made of it
  xs::demo::PhysProps physProps;
  // character studio meshes for the NPC agents (posed, flexed, CPU-skinned)
  xs::demo::NpcVisual npcVisual;
  xs::demo::Effects effects;  // decals and particles (cleared with each map)
  std::unique_ptr<xs::io::EntityWorld> ioWorld;
  void BuildPhysProps() {
    effects.ClearScene();
    // the hold's trace: the map's solid brushes (the player's collision)
    physProps.SetTrace([this](const xs::Vec3& a, const xs::Vec3& b, xs::Vec3* n) {
      // MASK_SOLID as the props collide (solid, window, grate): no player clips
      const auto tr = xs::collision::TraceBoxBrushes(world, xs::Vec3(0.f, 0.f, 0.f), xs::Vec3(0.f, 0.f, 0.f), a, b,
                                                     0x1 | 0x2 | 0x8);
      if (n) *n = tr.planeNormal;
      return tr.startSolid ? 1.f : tr.fraction;  // a start inside solid is no crossing
    });
    if (!sourceMaterials) { physProps.Clear(rend); return; }
    // the props' world materials: the same resolver as the world's (envmaps by
    // the nearest env_cubemap to the prop's place, detail, selfillum, water-free)
    physProps.SetWorldMaterial([this](const std::string& n, const xs::Vec3& at) {
      Group tmp;
      tmp.tex = GetSourceTexture(n);
      tmp.lightmap = 0;
      tmp.centre = at;
      ApplyWorldMaterial(tmp, n, false, false);
      return tmp.wm;
    });
    // the map's props: a point_template's template entities are not part of the
    // map (they are spawned later by an env_entity_maker), so they are left out
    std::vector<xs::Entity> propEnts = xs::ParseEntityBlock(world.entityBlock);
    if (ioWorld && ioWorld->Count() == propEnts.size() + 1) {  // id 0 is the player
      std::vector<xs::Entity> kept;
      kept.reserve(propEnts.size());
      for (size_t i = 0; i < propEnts.size(); i++) {
        const xs::io::Entity* e = ioWorld->Get((int)i + 1);
        if (e && e->Removed()) continue;
        kept.push_back(std::move(propEnts[i]));
      }
      propEnts.swap(kept);
    }
    physProps.Build(rend, sourceMaterials->Files(), world, propEnts,
                    [this](const std::string& n) { return GetSourceTexture(n); },
                    [this](const std::string& n) { return IsNoCullMaterial(n); });

    // when a template instance is created (point_template.CreateInstance or
    // env_entity_maker.SpawnEntity), add its prop_physics to the physics world
    // the created entity ids and their names come from the I/O world; we map
    // them to the entity's classname, model, origin, angles and targetname
    ioWorld->SetSpawnCallback([&](int id) {
      const xs::io::Entity* e = ioWorld->Get(id);
      if (!e || e->Removed() || e->IsTemplateEntity()) return;
      const std::string cls = e->ClassName();
      const std::string mdl = e->Key("model");
      if (mdl.empty() || cls.rfind("prop_physics", 0) != 0) return;
      xs::Vec3 org, ang;
      const std::string o = e->Key("origin");
      const std::string a = e->Key("angles");
      if (!o.empty()) std::sscanf(o.c_str(), "%f %f %f", &org.x, &org.y, &org.z);
      if (!a.empty()) std::sscanf(a.c_str(), "%f %f %f", &ang.x, &ang.y, &ang.z);
      const int flags = e->KeyInt("spawnflags");
      const int skin = e->KeyInt("skin");
      const float massScale = e->Key("massScale").empty() ? 0.f : (float)std::atof(e->Key("massScale").c_str());
      int propIdx = physProps.AddNamedProp(rend, sourceMaterials->Files(), mdl, org, ang, e->Name(),
                                           flags, skin, massScale);
      if (propIdx >= 0) {
        // the entity remembers its physics body id for ApplyVelocity
        if (auto* be = dynamic_cast<xs::io::Entity*>(ioWorld->Get(id)))
          be->SetUserData(reinterpret_cast<void*>(propIdx + 1));
      }
    });
    // the post-spawn velocity from env_entity_maker (PostSpawnSpeed)
    ioWorld->SetApplyVelocityCallback([&](int id, const void* bodyId, const xs::Vec3& v) {
      if (id < 0) return;
      const xs::io::Entity* e = ioWorld->Get(id);
      if (!e) return;
      const void* userData = e->UserData();
      if (!userData) return;
      physProps.SetPropVelocity((int)reinterpret_cast<uintptr_t>(userData) - 1, bodyId, v);
    });
  }

  // the world's PVS + frustum visibility of the faces (Source's R_MarkLeaves)
  xs::vis::WorldVis worldVis;
  // the brush entities' models ("*N", index = model number): their draw groups
  // in the model's own frame (the entity's origin and angles place them)
  struct BrushModelDraw {
    std::vector<Group> groups;
  };
  std::vector<BrushModelDraw> brushModels;

  // The render target cameras (Source's point_camera) and the monitors that
  // fan them (func_monitor): the feed texture is the screen material's
  // $basetexture "_rt_camera" (CMonitorScreen draws it as a regular material
  // bound to the camera's RT). The angles/fov/resolution come from the
  // point_camera's keys; the texture handle is the offscreen pass result.
  struct RtCameraView {
    std::string name;
    xs::Vec3 pos;
    xs::Vec3 fwd, up;  // its axes (angles fixed at spawn)
    float fov = 90.f;
    int resolution = 256;
    uint32_t tex = 0;  // this frame's feed (0: no pass yet)
  };
  std::vector<RtCameraView> rtCameras;

  // lightmap atlas pages on the GPU (index = atlas page)
  xs::lightmap::Atlas atlas;
  std::vector<uint32_t> lightmapTex;

  // 3D skybox (sky_camera): the sky geometry is recursion_area geometry compiled
  // into the map at 1/scale, at the sky_camera origin; it is drawn again around
  // the camera, at "scale" times the size (Source semantics)
  bool has3dSky = false;
  float skyOrigin[3] = {0.f, 0.f, 0.f};
  float skyScale = 16.f;
  int skyArea = -1;             // the BSP area of the 3D skybox instance
  bool leafSkyFlags = false;    // the map's leaves carry SKY/SKY2D flags
  std::vector<Group> skyGroups;

  // 2D skybox: the sky cube around the eye (Source R_DrawSkyBox, gl_warp.cpp).
  // The six materials are skybox/<skyname>{rt,bk,lf,ft,up,dn}; the face
  // orientations/UVs follow the engine's st_to_vec table so the horizon lines
  // up with the far world.
  std::string skyName;
  uint32_t skyTex[6] = {0, 0, 0, 0, 0, 0};
  uint32_t skyMesh[6] = {0, 0, 0, 0, 0, 0};
  bool skyHdr = false;  // the six faces are the HDR textures (drawn with the tone map scale)

  // the world's range fog (env_fog_controller, the first one of the map): the
  // fog distances are eye-space distances; with fogblend the two colors are
  // blended per frame by the view direction (t = 0.5*dot(fwd, fogdir) + 0.5).
  // farz (the controller's far-plane override) is parsed but not applied yet.
  struct Fog {
    bool on = false;
    float start = 0.f, end = 0.f, maxDensity = 1.f;
    float color1[3] = {0.72f, 0.8f, 0.8f}, color2[3] = {0.72f, 0.8f, 0.8f};
    bool blend = false;
    float dir[3] = {1.f, 0.f, 0.f};
    float farz = 0.f;
  } fog;

  void ParseFogController() {
    fog = Fog{};
    for (const xs::Entity& e : xs::ParseEntityBlock(world.entityBlock)) {
      const std::string* cls = e.GetClassname();
      if (!cls || *cls != "env_fog_controller") continue;
      const auto num = [&](const char* k, float def) {
        if (const std::string* v = e.Get(k)) return (float)std::atof(v->c_str());
        return def;
      };
      // the colors are "R G B" in 0..255 (the shader's gamma space)
      const auto col = [&](const char* k, float out[3]) {
        if (const std::string* v = e.Get(k)) {
          float r, g, b;
          if (std::sscanf(v->c_str(), "%f %f %f", &r, &g, &b) == 3) {
            out[0] = r / 255.f;
            out[1] = g / 255.f;
            out[2] = b / 255.f;
          }
        }
      };
      fog.start = num("fogstart", 0.f);
      fog.end = num("fogend", 2000.f);
      fog.maxDensity = num("fogmaxdensity", 1.f);
      col("fogcolor", fog.color1);
      col("fogcolor2", fog.color2);
      fog.blend = num("fogblend", 0.f) > 0.f;
      if (const std::string* d = e.Get("fogdir"))
        std::sscanf(d->c_str(), "%f %f %f", &fog.dir[0], &fog.dir[1], &fog.dir[2]);
      fog.farz = num("farz", 0.f);
      fog.on = true;
      break;  // the first controller of the map is the world's fog
    }
    if (fog.on)
      std::printf("[demo] fog: start %g, end %g, maxdensity %g, color %g %g %g%s\n", fog.start,
                  fog.end, fog.maxDensity, fog.color1[0], fog.color1[1], fog.color1[2],
                  fog.blend ? ", fogblend" : "");
  }

  // the "sky" material's HDR texture (sky_hdr_dx9.cpp): $hdrcompressedtexture
  // holds RGBS (rgb * a * 8, linear: sky_hdr_compressed_rgbs_ps2x), else
  // $hdrbasetexture is a 16-bit texture (the integer RGBA16161616 one x 16).
  // The light goes to the gamma-2.2 RGBA16F texels our shaders work in, times
  // $color. 0: the material has no HDR texture (the LDR $basetexture is used).
  uint32_t LoadHdrSkyTexture(const std::string& mat) {
    xs::vmt::Material m;
    if (!sourceMaterials->LoadMaterial(mat, m)) return 0;
    float tint[3] = {1.f, 1.f, 1.f};
    {
      const std::string c = m.Get("$color");
      if (!c.empty()) {
        float r = 1, g = 1, b = 1;
        if (std::sscanf(c.c_str(), " [ %f %f %f", &r, &g, &b) == 3 || std::sscanf(c.c_str(), " { %f %f %f", &r, &g, &b) == 3) {
          if (c.find('{') != std::string::npos) { r /= 255.f; g /= 255.f; b /= 255.f; }
          tint[0] = r; tint[1] = g; tint[2] = b;
        }
      }
    }
    for (int pass = 0; pass < 2; pass++) {
      const std::string name = m.Get(pass == 0 ? "$hdrcompressedtexture" : "$hdrbasetexture");
      if (name.empty()) continue;
      std::string n = name;
      for (char& ch : n) ch = ch == '\\' ? '/' : (char)std::tolower((unsigned char)ch);
      std::vector<uint8_t> data;
      if (!sourceMaterials->Files().ReadFile("materials/" + n + ".vtf", data)) continue;
      xs::vtf::Info info;
      if (!xs::vtf::ParseHeader(data.data(), data.size(), info)) continue;
      std::vector<float> px;
      int w = 0, h = 0;
      if (!xs::vtf::DecodeHighResMipFloat(data.data(), data.size(), info, 0, 0, 0, px, w, h)) continue;
      const bool rgbs = pass == 0;
      const float k = rgbs ? 8.f : (info.highFormat == xs::vtf::Format::RGBA16161616 ? 16.f : 1.f);
      std::vector<uint16_t> half((size_t)w * h * 4);
      for (size_t i = 0; i < (size_t)w * h; i++) {
        const float s = rgbs ? px[i * 4 + 3] * k : k;
        for (int c = 0; c < 3; c++)
          half[i * 4 + (size_t)c] = xs::FloatToHalf(std::pow(std::max(px[i * 4 + (size_t)c] * s * tint[c], 0.f), 1.f / 2.2f));
        half[i * 4 + 3] = xs::FloatToHalf(1.f);
      }
      if (const uint32_t t = rend->CreateTextureHalf(w, h, half.data())) return t;
    }
    return 0;
  }

  // parses the sky_camera entity of the loaded world into the fields above.
  // VBSP points the whole 3D skybox instance to the BSP *area* that contains
  // the sky_camera leaf (vbsp.cpp Compute3DSkyboxAreas: Is3DSkyboxArea), so
  // the sky face set at runtime = the faces of the leaves of that one area.
  void ParseSkyCamera() {
    has3dSky = false;
    skyScale = 16.f;
    skyArea = -1;
    for (const xs::Entity& e : xs::ParseEntityBlock(world.entityBlock)) {
      const std::string* cls = e.GetClassname();
      if (!cls || *cls != "sky_camera") continue;
      if (const std::string* o = e.Get("origin"))
        std::sscanf(o->c_str(), "%f %f %f", &skyOrigin[0], &skyOrigin[1], &skyOrigin[2]);
      if (const std::string* s = e.Get("scale")) {
        const float v = (float)std::atof(s->c_str());
        if (v > 0.f) skyScale = v;
      }
      has3dSky = true;
      break;
    }
    if (has3dSky) {
      // PointInLeaf over the leaf boxes: the leaf that the sky_camera sits in
      for (const xs::Leaf& l : world.leaves) {
        if (l.area < 0) continue;
        const bool inside =
            skyOrigin[0] >= l.mins.x - 1.f && skyOrigin[0] <= l.maxs.x + 1.f &&
            skyOrigin[1] >= l.mins.y - 1.f && skyOrigin[1] <= l.maxs.y + 1.f &&
            skyOrigin[2] >= l.mins.z - 1.f && skyOrigin[2] <= l.maxs.z + 1.f;
        if (inside) { skyArea = l.area; break; }
      }
      std::printf("[demo] 3d skybox: origin %g %g %g, scale %g, area %d\n", skyOrigin[0],
                  skyOrigin[1], skyOrigin[2], skyScale, skyArea);
    }
  }

  // parses the 2D skybox name from the worldspawn entity (Source: sv_skyname)
  void ParseSkyName() {
    skyName.clear();
    for (const xs::Entity& e : xs::ParseEntityBlock(world.entityBlock)) {
      const std::string* cls = e.GetClassname();
      if (!cls || *cls != "worldspawn") continue;
      if (const std::string* s = e.Get("skyname")) {
        skyName = *s;
        std::printf("[demo] 2d skybox: %s\n", skyName.c_str());
      }
      break;
    }
  }

  // builds the six sky cube textures + plain meshes (verts match R_DrawSkyBox /
  // MakeSkyVec: the st_to_vec mapping, s,t clamped to 1/512 .. 511/512 and
  // flipped in t; width keeps the cube inside the far plane)
  void BuildSkyBox() {
    if (skyName.empty() || !sourceMaterials) return;
    static const char* suffix[6] = {"rt", "bk", "lf", "ft", "up", "dn"};
    // st_to_vec: encoded axes, value = axis+1, negative = mirrored (gl_warp.cpp)
    static const int stToVec[6][3] = {
        {3, -1, 2},
        {-3, 1, 2},
        {1, 3, 2},
        {-1, -3, 2},
        {-2, -1, 3},  // straight up
        {2, -1, -3}   // straight down
    };
    const float width = 16384.f * 0.57735026f;  // zFar(=32768)/sqrt(3)
    // the face's texture: skytexorder {0,2,1,3,4,5} (face 1 shows "lf", face 2 "bk")
    static const int texOrder[6] = {0, 2, 1, 3, 4, 5};
    for (int i = 0; i < 6; i++) {
      std::string merr;
      xs::ImageRgba img;
      const std::string mat = "skybox/" + skyName + suffix[texOrder[i]];
      // HDR on (mat_hdr_level 2 at the load, the map lit for HDR): the sky
      // shader's HDR texture; else the LDR $basetexture (its fallback)
      const uint32_t hdrTex = hdrLighting && !world.raw.lightingHDR.empty() ? LoadHdrSkyTexture(mat) : 0;
      if (hdrTex) {
        skyTex[i] = hdrTex;
        skyHdr = true;
      } else {
        if (!sourceMaterials->LoadTexture(mat, img, &merr)) {
          std::printf("[demo] sky %s: %s\n", mat.c_str(), merr.c_str());
          return;
        }
        skyTex[i] = rend->CreateTexture(img);
        skyHdr = false;
      }
      // $basetexturetransform (the HL2 sides: "center 0 0 scale 1 2 ...": the
      // sky image covers the upper half, below the horizon its last row
      // repeats, the sky textures being clamped): uv' = R(S(uv - c)) + c + t
      float cx = 0, cy = 0, sx = 1, sy = 1, rot = 0, tx = 0, ty = 0;
      {
        xs::vmt::Material m;
        if (sourceMaterials->LoadMaterial(mat, m)) {
          const std::string tr = m.Get("$basetexturetransform");
          if (!tr.empty() && std::sscanf(tr.c_str(), " center %f %f scale %f %f rotate %f translate %f %f",
                                         &cx, &cy, &sx, &sy, &rot, &tx, &ty) != 7) {
            cx = cy = rot = tx = ty = 0.f;
            sx = sy = 1.f;
          }
        }
      }
      const float ca = std::cos(rot * 3.14159265f / 180.f), sa = std::sin(rot * 3.14159265f / 180.f);
      // a grid over the face, so the clamp of the transformed coordinates holds
      // the edge texels along the whole clamped part (the GPU samples with repeat)
      constexpr int kN = 16;
      std::vector<float> vtx;
      std::vector<uint32_t> idx;
      for (int gy = 0; gy <= kN; gy++)
        for (int gx = 0; gx <= kN; gx++) {
          float s = -1.f + 2.f * (float)gx / kN, t = -1.f + 2.f * (float)gy / kN;
          const float b[3] = {s * width, t * width, width};
          float v[3];
          for (int j = 0; j < 3; j++) {
            const int kk = stToVec[i][j];
            v[j] = kk < 0 ? -b[-kk - 1] : b[kk - 1];
          }
          s = (s + 1.f) * 0.5f;
          t = 1.f - (t + 1.f) * 0.5f;
          const float us = (s - cx) * sx, vs = (t - cy) * sy;
          float u2 = ca * us - sa * vs + cx + tx, v2 = sa * us + ca * vs + cy + ty;
          u2 = std::clamp(u2, 1.f / 512, 511.f / 512);
          v2 = std::clamp(v2, 1.f / 512, 511.f / 512);
          const float o[9] = {v[0], v[1], v[2], u2, v2, 1.f, 1.f, 1.f, 1.f};
          vtx.insert(vtx.end(), o, o + 9);
        }
      for (int gy = 0; gy < kN; gy++)
        for (int gx = 0; gx < kN; gx++) {
          const uint32_t a = (uint32_t)(gy * (kN + 1) + gx);
          const uint32_t q[6] = {a, a + kN + 1, a + kN + 2, a, a + kN + 2, a + 1};
          idx.insert(idx.end(), q, q + 6);
        }
      skyMesh[i] = rend->CreateMesh(vtx.data(), vtx.size() * 4, idx.data(), idx.size());
    }
    std::printf("[demo] 2d skybox: 6 face meshes built (%s textures)\n", skyHdr ? "HDR" : "LDR");
  }

  bool hdrWanted = true;    // mat_hdr_level 2 (the frame keeps it current)
  bool hdrLighting = true;  // what the loaded lightmaps are (a change needs a map load, as in Source)
  void BuildLightmaps(xs::rhi::IRenderer* r) {
    std::string err;
    hdrLighting = hdrWanted;
    if (!xs::lightmap::BuildAtlas(world, atlas, &err, hdrLighting)) {
      std::printf("[demo] lightmaps: %s (drawn unlit)\n", err.c_str());
      return;
    }
    // the HDR lighting goes up as RGBA16F (no clamp at 2^2.2, as Source's
    // 16-bit integer-HDR lightmaps); the RGBA8 page when the backend has none
    int halfPages = 0;
    for (size_t i = 0; i < atlas.pages.size(); i++) {
      uint32_t t = 0;
      if (i < atlas.halfPages.size())
        t = r->CreateTextureHalf(xs::lightmap::Atlas::kPageSize, xs::lightmap::Atlas::kPageSize,
                                 atlas.halfPages[i].data());
      if (t) halfPages++;
      else t = r->CreateTexture(atlas.pages[i]);
      lightmapTex.push_back(t);
    }
    // the texels live on the GPU now (the atlas keeps the face slots)
    for (auto& pg : atlas.pages) std::vector<uint8_t>().swap(pg.pixels);
    std::vector<std::vector<uint16_t>>().swap(atlas.halfPages);
    int lit = 0;
    for (const auto& f : atlas.faces) lit += f.page >= 0 ? 1 : 0;
    std::printf("[demo] lightmaps (%s): %zu pages (%d RGBA16F), %d of %zu faces lit\n",
                hdrLighting && !world.raw.lightingHDR.empty() ? "HDR" : "LDR", atlas.pages.size(), halfPages,
                lit, atlas.faces.size());
  }

  // vertex: pos3 uv2 col3 lm2 (LitMeshLayout, 10 floats)
  void BuildMeshes() {
    const xs::XWorld& w = world;
    if (w.models.empty()) return;
    // The func_areaportalwindow target brushes are usually toolsblack surfaces:
    // Source draws that black pane with an alpha which depends on the viewer's
    // distance, so XSource must keep those faces (all other tool faces stay
    // excluded) and give them a plain black material.
    std::set<int> windowModels;
    {
      const std::vector<xs::Entity> ents = xs::ParseEntityBlock(w.entityBlock);
      std::map<std::string, int> modelByName;
      for (const xs::Entity& e : ents) {
        const std::string* n = e.Get("targetname"), *m = e.Get("model");
        if (n && m && m->size() > 1 && (*m)[0] == '*') modelByName[*n] = std::atoi(m->c_str() + 1);
      }
      for (const xs::Entity& e : ents) {
        const std::string* c = e.Get("classname"), *t = e.Get("target");
        if (!c || *c != "func_areaportalwindow" || !t) continue;
        auto it = modelByName.find(*t);
        if (it != modelByName.end()) windowModels.insert(it->second);
      }
    }
    if (!windowModels.empty() && !windowBlackTex_) {
      xs::ImageRgba black;
      black.w = black.h = 1;
      black.pixels = {0, 0, 0, 255};
      windowBlackTex_ = rend->CreateTexture(black);
    }

    // one draw per (material, lightmap page, bump): the texinfo only decides the
    // UVs and the tangent basis, which are baked into the vertices, so faces of
    // different texinfos with the same material batch together (the BSP gives
    // nearly every face its own texinfo; keying on it made 2133 tiny draw calls)
    struct Pending {
      std::vector<float> vtx;
      std::vector<uint32_t> idx;
      std::string textureName;
      int32_t texinfo = -1;
      int page = -1;
      bool bumped = false;  // SURF_BUMPLIGHT faces: four lightmaps side by side
      bool toolWindow = false;
      std::vector<uint32_t> faceSpans;  // {face, first index, index count}
    };
    std::map<std::tuple<std::string, int, bool>, size_t> byKey;
    // the world vertex (WorldMeshLayout, 21 floats): the lit part, then the
    // normal, the tangent basis of TangentSpaceComputeBasis (tangentS =
    // N x tVect, tangentT = tangentS x N, tangentS negated when the texture
    // is mapped backwards: N . (sVect x tVect) > 0), the bump lightmaps' atlas
    // step and the WorldVertexTransition blend
    auto WorldVert = [&](std::vector<float>& out, const xs::Vec3& pos, float s, float t, float shade, float lu,
                         float lv, const xs::Vec3& n, const xs::TexInfo& ti, float bumpStep, float blend) {
      xs::Vec3 sv(ti.texvecs[0][0], ti.texvecs[0][1], ti.texvecs[0][2]);
      xs::Vec3 tv(ti.texvecs[1][0], ti.texvecs[1][1], ti.texvecs[1][2]);
      if (sv.Length() > 1e-6f) sv = sv * (1.f / sv.Length());
      if (tv.Length() > 1e-6f) tv = tv * (1.f / tv.Length());
      xs::Vec3 ts = n.Cross(tv);
      if (ts.Length() > 1e-6f) ts = ts * (1.f / ts.Length());
      xs::Vec3 tt = ts.Cross(n);
      if (tt.Length() > 1e-6f) tt = tt * (1.f / tt.Length());
      if (n.Dot(sv.Cross(tv)) > 0.f) ts = ts * -1.f;
      const float v[21] = {pos.x, pos.y, pos.z, s, t, shade, shade, shade, lu, lv, n.x, n.y, n.z,
                           ts.x,  ts.y,  ts.z,  tt.x, tt.y, tt.z, bumpStep, blend};
      out.insert(out.end(), v, v + 21);
    };
    std::vector<Pending> pending;

    auto ShadeFor = [&](const xs::Face& f) -> float {
      const xs::Plane& pl = f.planeIndex >= 0 && f.planeIndex < (int32_t)w.planes.size()
                                ? w.planes[(size_t)f.planeIndex]
                                : xs::Plane{};
      xs::Vec3 n = f.flipped ? pl.normal.Negate() : pl.normal;
      float up = xs::Vec3(0, 0, 1).Dot(n) * 0.5f + 0.5f;
      return 0.45f + 0.5f * up;
    };

    // collects faces into their own draw groups; `ranges` lists (firstFace,
    // numFaces) spans; `want` selects the faces by index (the world pass takes
    // every face but the sky ones; the sky pass the 3D skybox area faces)
    auto collect = [&](const std::vector<std::pair<int32_t, int32_t>>& ranges,
                       const std::function<bool(size_t)>& want, bool allowTool = false) {
      byKey.clear();
      pending.clear();
      for (const auto& r : ranges) {
        for (int32_t fi = r.first; fi < r.first + r.second && fi < (int32_t)w.faces.size();
             fi++) {
          const xs::Face& f = w.faces[(size_t)fi];
          if (f.verts.size() < 3) continue;
          if (f.texinfo < 0 || f.texinfo >= (int32_t)w.texinfos.size()) continue;
          const xs::TexInfo& ti = w.texinfos[(size_t)f.texinfo];
          if (IsSourceWorld(w) && IsToolMaterial(ti.textureName) && !allowTool) continue;
          if (want && !want((size_t)fi)) continue;

        const int page = (size_t)fi < atlas.faces.size() ? atlas.faces[(size_t)fi].page : -1;
        const bool bumped = (size_t)fi < atlas.faces.size() && atlas.faces[(size_t)fi].bumped;
        const auto key = std::make_tuple(ti.textureName, page, bumped);
        size_t gi;
        auto git = byKey.find(key);
        if (git == byKey.end()) {
          Pending p;
          p.textureName = ti.textureName;
          p.texinfo = f.texinfo;
          p.page = page;
          p.bumped = bumped;
          p.toolWindow = allowTool && IsToolMaterial(ti.textureName);
          pending.push_back(std::move(p));
          gi = pending.size() - 1;
          byKey[key] = gi;
        } else {
          gi = git->second;
        }
        Pending& g = pending[gi];
        const size_t idxFirst = g.idx.size();
        auto addSpan = [&]() {
          if (g.idx.size() > idxFirst)
            g.faceSpans.insert(g.faceSpans.end(), {(uint32_t)fi, (uint32_t)idxFirst, (uint32_t)(g.idx.size() - idxFirst)});
        };

        const float shade = ShadeFor(f);
        // vertex stride = 21 floats (WorldMeshLayout); base must be in vertices!
        const size_t base = g.vtx.size() / 21;
        xs::Vec3 faceN = w.planes[(size_t)f.planeIndex].normal;
        if (f.flipped) faceN = faceN * -1.f;
        const float bumpStep = xs::lightmap::BumpOffsetU(atlas, fi);
        // a displacement is drawn as its grid (xs::BuildDispGrid), the surface the
        // player walks on, not as the flat base face. Texture coordinates come from
        // the flat points (as in Source); the lightmap spans the grid from corner to
        // corner: P0 (0.5, 0.5), P1 (0.5, V + 0.5), P2 (U + 0.5, V + 0.5), P3 (U + 0.5, 0.5)
        if (f.dispinfo >= 0) {
          xs::DispGrid grid;
          if (xs::BuildDispGrid(w, (size_t)fi, grid)) {
            const float tw = (float)(ti.width > 0 ? ti.width : 64);
            const float th = (float)(ti.height > 0 ? ti.height : 64);
            const float U = (float)f.ldrLightSize[0], V = (float)f.ldrLightSize[1];
            const float L[4][2] = {{0.5f, 0.5f}, {0.5f, V + 0.5f}, {U + 0.5f, V + 0.5f}, {U + 0.5f, 0.5f}};
            const int n = grid.n;
            const float step = 1.f / (float)(n - 1);
            // the grid's smooth normals (the surrounding cells' normals,
            // turned to the face's side) and the blend alphas
            std::vector<xs::Vec3> gn((size_t)n * n, xs::Vec3(0, 0, 0));
            for (int i = 0; i + 1 < n; i++)
              for (int j = 0; j + 1 < n; j++) {
                const size_t a0 = (size_t)i * n + j, a1 = a0 + 1, a2 = a0 + n, a3 = a0 + n + 1;
                xs::Vec3 cn = (grid.pos[a1] - grid.pos[a0]).Cross(grid.pos[a2] - grid.pos[a0]);
                if (cn.Dot(faceN) < 0.f) cn = cn * -1.f;
                for (size_t q : {a0, a1, a2, a3}) gn[q] = gn[q] + cn;
              }
            const xs::DispInfo& dinfo = w.dispInfos[(size_t)f.dispinfo];
            for (int i = 0; i < n; i++) {
              const float a = (float)i * step;
              const float e0s = L[0][0] + (L[1][0] - L[0][0]) * a, e0t = L[0][1] + (L[1][1] - L[0][1]) * a;
              const float e1s = L[3][0] + (L[2][0] - L[3][0]) * a, e1t = L[3][1] + (L[2][1] - L[3][1]) * a;
              for (int j = 0; j < n; j++) {
                const float b = (float)j * step;
                const size_t k = (size_t)i * n + j;
                const xs::Vec3& pv = grid.pos[k];
                const xs::Vec3& fp = grid.flat[k];
                const float s = (ti.texvecs[0][0] * fp.x + ti.texvecs[0][1] * fp.y +
                                 ti.texvecs[0][2] * fp.z + ti.texvecs[0][3]) / tw;
                const float t = (ti.texvecs[1][0] * fp.x + ti.texvecs[1][1] * fp.y +
                                 ti.texvecs[1][2] * fp.z + ti.texvecs[1][3]) / th;
                float lu = 0.f, lv = 0.f;
                xs::lightmap::AtlasUVLuxel(atlas, fi, e0s + (e1s - e0s) * b, e0t + (e1t - e0t) * b,
                                           lu, lv);
                xs::Vec3 nn = gn[k];
                nn = nn.Length() > 1e-6f ? nn * (1.f / nn.Length()) : faceN;
                const size_t dvi = (size_t)dinfo.vertStart + k;
                const float blend = dvi < w.dispVerts.size() ? w.dispVerts[dvi].alpha / 255.f : 0.f;
                WorldVert(g.vtx, pv, s, t, shade, lu, lv, nn, ti, bumpStep, blend);
              }
            }
            std::vector<uint32_t> tris;
            xs::DispGridTriangles(n, tris);
            // wound like the BSP faces: clockwise seen from the side the face
            // plane points to (the culling keeps that side)
            const xs::Vec3 fn = w.planes[(size_t)f.planeIndex].normal;
            for (size_t t = 0; t + 2 < tris.size(); t += 3) {
              const xs::Vec3& a = grid.pos[tris[t]];
              const xs::Vec3& b1 = grid.pos[tris[t + 1]];
              const xs::Vec3& b2 = grid.pos[tris[t + 2]];
              if ((b1 - a).Cross(b2 - a).Dot(fn) > 0.f) std::swap(tris[t + 1], tris[t + 2]);
            }
            for (uint32_t ix : tris) g.idx.push_back((uint32_t)(base + ix));
            addSpan();
            continue;
          }
        }
        for (uint32_t vi : f.verts) {
          const xs::Vec3& pv = w.vertices[vi];
          float s = ti.texvecs[0][0] * pv.x + ti.texvecs[0][1] * pv.y +
                    ti.texvecs[0][2] * pv.z + ti.texvecs[0][3];
          float t = ti.texvecs[1][0] * pv.x + ti.texvecs[1][1] * pv.y +
                    ti.texvecs[1][2] * pv.z + ti.texvecs[1][3];
          float tw = (float)(ti.width > 0 ? ti.width : 64);
          float th = (float)(ti.height > 0 ? ti.height : 64);
          s /= tw;
          t /= th;
          float lu = 0.f, lv = 0.f;
          xs::lightmap::AtlasUV(w, atlas, fi, pv, lu, lv);  // unlit: lu = lv = 0, page -1
          WorldVert(g.vtx, pv, s, t, shade, lu, lv, faceN, ti, bumpStep, 0.f);
        }
        for (size_t i = 1; i + 1 < f.verts.size(); i++) {
          g.idx.push_back((uint32_t)base);
          g.idx.push_back((uint32_t)(base + i));
          g.idx.push_back((uint32_t)(base + i + 1));
        }
        addSpan();
        }
      }
      return pending;
    };

    // uploads one collected draw group into `out`
    auto uploadOne = [&](const Pending& p, std::vector<Group>& out, int& resolved,
                         int& missing, size_t& totalVerts, size_t& totalIdx) {
        // a loaded material with no $basetexture is not drawn: WATERFOG is the
        // water's fog volume (an unlit plane with no texture) and the windows of
        // the "refract" shader need the frame's refraction, which is not drawn
        // yet; Source's own draw of those is not a checkerboard (a missing VMT
        // still gets the checker)
        if (!p.textureName.empty() && !p.toolWindow) {
          const xs::demo::MaterialInfo& mi = MaterialOf(p.textureName);
          if (!mi.shader.empty() && mi.base.empty() && mi.family != xs::demo::MaterialInfo::Family::Water) return;
        }
        totalVerts += p.vtx.size() / 21;
        totalIdx += p.idx.size();
        Group gr;
        gr.tex = p.toolWindow ? windowBlackTex_ : GetSourceTexture(p.textureName);
        gr.lightmap = (!p.toolWindow && p.page >= 0 && (size_t)p.page < lightmapTex.size())
                          ? lightmapTex[(size_t)p.page] : 0;
        gr.mesh = rend->CreateWorldMesh(p.vtx.data(), p.vtx.size() * 4, p.idx.data(), p.idx.size());
        gr.world = true;
        gr.faceSpans = p.faceSpans;
        gr.indexCount = (uint32_t)p.idx.size();
        gr.cull = p.toolWindow ? false : !IsNoCullMaterial(p.textureName);
        if (!p.toolWindow) ApplyMaterial(gr, p.textureName);
        {
          xs::Vec3 c(0, 0, 0);
          const size_t nv = p.vtx.size() / 21;
          gr.bbMin = xs::Vec3(1e30f, 1e30f, 1e30f);
          gr.bbMax = xs::Vec3(-1e30f, -1e30f, -1e30f);
          for (size_t k = 0; k < nv; k++) {
            const xs::Vec3 q(p.vtx[k * 21], p.vtx[k * 21 + 1], p.vtx[k * 21 + 2]);
            c = c + q;
            gr.bbMin.x = std::min(gr.bbMin.x, q.x); gr.bbMin.y = std::min(gr.bbMin.y, q.y); gr.bbMin.z = std::min(gr.bbMin.z, q.z);
            gr.bbMax.x = std::max(gr.bbMax.x, q.x); gr.bbMax.y = std::max(gr.bbMax.y, q.y); gr.bbMax.z = std::max(gr.bbMax.z, q.z);
          }
          gr.centre = nv ? c * (1.f / (float)nv) : c;
        }
        if (p.toolWindow) {
          gr.wm.base = windowBlackTex_;  // toolsblack: a plain black, unlit pane
        } else {
          ApplyWorldMaterial(gr, p.textureName, p.bumped);
        }
        if (std::getenv("XS_MATDIAG") && gr.wm.hasEnv && p.textureName.find(std::getenv("XS_MATDIAG")) != std::string::npos) {
          static int shown = 0;
          if (shown++ < 12) {
            xs::vmt::Material vm;
            sourceMaterials->LoadMaterial(p.textureName, vm);
            std::string params;
            for (const auto& kv : vm.params) params += " " + kv.first + "=" + kv.second;
            std::printf("[mat] %s (%s):%s\n", p.textureName.c_str(), vm.shader.c_str(), params.c_str());
          }
        }
        if (gr.tex) resolved++; else missing++;
        out.push_back(gr);
    };
    // uploads a collected list into `out`: the CPU decodes of a small window of
    // groups run on the pool first (Build 0023), then their GPU uploads run here
    auto upload = [&](const std::vector<Pending>& list, std::vector<Group>& out, int& resolved,
                      int& missing, size_t& totalVerts, size_t& totalIdx) {
      constexpr size_t kWindow = 64;  // decoded images in flight (bounded memory)
      for (size_t at = 0; at < list.size(); at += kWindow) {
        const size_t end = std::min(list.size(), at + kWindow);
        std::vector<std::string> names;
        names.reserve(end - at);
        for (size_t i = at; i < end; i++) names.push_back(list[i].textureName);
        PrefetchTextures(names);
        for (size_t i = at; i < end; i++)
          uploadOne(list[i], out, resolved, missing, totalVerts, totalIdx);
      }
    };

    // the face ranges: the world pass takes all worldspawn faces (models[0]);
    // the sky pass takes every model (the recursion area of sky_camera lives
    // in worldspawn: its geometry was compiled at 1/scale around sky_camera)
    std::vector<std::pair<int32_t, int32_t>> worldRanges;
    if (!w.models.empty())
      worldRanges.push_back({w.models[0].firstFace, w.models[0].numFaces});
    std::vector<std::pair<int32_t, int32_t>> skyRanges = worldRanges;
    for (size_t mi = 1; mi < w.models.size(); mi++)
      skyRanges.push_back({w.models[mi].firstFace, w.models[mi].numFaces});

    // the 3D skybox faces: exactly the faces of the leaves of the skybox area
    // (the area of the sky_camera leaf; VBSP puts the whole sky instance in
    // that one area). The world pass draws every face but those.
    std::vector<bool> isSkyFace;
    // the leaves' sky flags (LEAF_FLAGS_SKY 0x01 / SKY2D 0x04, set by vrad's
    // second pass): the honest per-leaf "which sky is visible" facts
    {
      int nSky3d = 0, nSky2d = 0;
      for (const xs::Leaf& l : w.leaves) {
        if (l.flags & 0x01) nSky3d++;
        if (l.flags & 0x04) nSky2d++;
      }
      leafSkyFlags = (nSky3d + nSky2d) > 0;
      std::printf("[demo] leaf sky flags: %d leaves 3D, %d leaves 2D%s\n", nSky3d, nSky2d,
                  leafSkyFlags ? "" : " (none: the 2D cube draws everywhere as before)");
    }
    if (has3dSky && skyArea >= 0) {
      isSkyFace.assign(w.faces.size(), false);
      for (const xs::Leaf& l : w.leaves) {
        if (l.area != skyArea) continue;
        for (uint32_t k = 0; k < l.faceCount; k++) {
          const uint32_t lf = l.faceStart + k;
          if (lf < w.leafFaces.size() && w.leafFaces[lf] < w.faces.size())
            isSkyFace[w.leafFaces[lf]] = true;
        }
      }
    }
    std::function<bool(size_t)> skyWant = nullptr, worldWant = nullptr;
    if (!isSkyFace.empty()) {
      const std::vector<bool>& sky = isSkyFace;
      size_t nf = 0;
      xs::Vec3 fmin(1e9f, 1e9f, 1e9f), fmax(-1e9f, -1e9f, -1e9f);
      for (size_t fi = 0; fi < sky.size(); fi++) {
        if (!sky[fi]) continue;
        nf++;
        if (fi < w.faces.size()) {
          for (uint32_t vi : w.faces[fi].verts) {
            const xs::Vec3& v = w.vertices[vi];
            fmin.x = std::min(fmin.x, v.x); fmin.y = std::min(fmin.y, v.y);
            fmin.z = std::min(fmin.z, v.z); fmax.x = std::max(fmax.x, v.x);
            fmax.y = std::max(fmax.y, v.y); fmax.z = std::max(fmax.z, v.z);
          }
        }
      }
      std::printf("[demo] skybox faces: %zu of %zu, bbox (%g %g %g)..(%g %g %g)\n", nf,
                  sky.size(), fmin.x, fmin.y, fmin.z, fmax.x, fmax.y, fmax.z);
      skyWant = [&](size_t fi) { return fi < sky.size() && sky[fi]; };
      worldWant = [&](size_t fi) { return fi >= sky.size() || !sky[fi]; };
    }

    // upload + debug dump (P2 verification)
    int resolved = 0, missing = 0;
    size_t totalVerts = 0, totalIdx = 0;
    float bboxMin[3] = {1e9f, 1e9f, 1e9f}, bboxMax[3] = {-1e9f, -1e9f, -1e9f};
    for (const auto& v3 : world.vertices) {
      const float* pflt = &v3.x;
      for (int c = 0; c < 3; c++) {
        bboxMin[c] = std::min(bboxMin[c], pflt[c]);
        bboxMax[c] = std::max(bboxMax[c], pflt[c]);
      }
    }
    auto worldPending = collect(worldRanges, worldWant);
    upload(worldPending, groups, resolved, missing, totalVerts, totalIdx);
    // the brush entities' models (doors, func_brush, buttons, ...): each its own
    // groups; tool faces (triggers, clips) never make any
    brushModels.assign(w.models.size(), BrushModelDraw{});
    size_t brushGroups = 0;
    for (size_t mi = 1; mi < w.models.size(); mi++) {
      auto brushPending = collect({{w.models[mi].firstFace, w.models[mi].numFaces}}, nullptr,
                                  windowModels.count((int)mi) != 0);
      upload(brushPending, brushModels[mi].groups, resolved,
             missing, totalVerts, totalIdx);
      for (Group& g : brushModels[mi].groups) g.faceSpans.clear();  // drawn whole (culled by the entity's bounds)
      brushGroups += brushModels[mi].groups.size();
    }
    std::printf("[demo] brush entity models: %zu with %zu draw groups\n", w.models.size() - 1, brushGroups);
    // the world's visibility: the faces the world pass draws, put in their leaves
    {
      std::vector<bool> drawn(w.faces.size(), false);
      for (const Group& g : groups)
        for (size_t k = 0; k + 2 < g.faceSpans.size(); k += 3)
          if (g.faceSpans[k] < drawn.size()) drawn[g.faceSpans[k]] = true;
      worldVis.Build(w, drawn);
      std::printf("[demo] visibility: %d clusters (PVS %s)\n", xs::vis::PvsClusterCount(w.raw.visibility),
                  w.raw.visibility.empty() ? "none: all leaves drawn" : "on");
      areaPortals.SetWorld(&world);
      areaPortals.Reset();
      worldVis.ClearAreaBits();
      std::printf("[demo] area portals: %d areas, %d portals\n", w.areaCount,
                  (int)w.areaPortals.size());
      if (std::getenv("XS_PORTALDIAG"))
        for (size_t mi = 1; mi < w.models.size(); mi++) {
          const xs::BspModel& bm = w.models[mi];
          for (int fi = bm.firstFace; fi < bm.firstFace + bm.numFaces && fi < (int)w.faces.size(); fi++) {
            const int ti = w.faces[(size_t)fi].texinfo;
            if (ti >= 0 && (size_t)ti < w.texinfos.size())
              std::printf("[demo] model %zu face %d material '%s'\n", mi, fi,
                          w.texinfos[(size_t)ti].textureName.c_str());
          }
        }
    }
    if (has3dSky) {
      auto skyPending = collect(skyRanges, skyWant);
      upload(skyPending, skyGroups, resolved, missing, totalVerts, totalIdx);
      std::printf("[demo] 3d skybox: %zu draw groups\n", skyGroups.size());
    }
    {
      int nb = 0, nbl = 0, ne = 0, n2 = 0, nd = 0, ns = 0, nw = 0;
      for (const Group& g : groups) {
        nb += g.wm.hasBump;
        nbl += g.wm.bumpLightmaps;
        ne += g.wm.hasEnv;
        n2 += g.wm.hasBase2;
        nd += g.wm.detail != 0;
        ns += g.wm.selfIllum;
        nw += g.wm.water;
      }
      std::printf("[demo] world materials: %zu groups, %d bumped (%d with bump lightmaps), %d envmapped, %d blended "
                  "(WorldVertexTransition), %d detailed, %d selfillum, %d water\n", groups.size(), nb, nbl, ne, n2,
                  nd, ns, nw);
    }
    std::printf("[demo] textures: %d resolved, %d missing (checker fallback)\n",
                resolved, missing);
    std::printf("[demo] meshes: %zu world groups, %zu verts, %zu idx\n",
                groups.size(), totalVerts, totalIdx);
    cullSpans_ = 0;
    for (const Group& g : groups) cullSpans_ += g.faceSpans.size() / 3;
    // the materials by shader: which of the map's shaders XSource draws, and
    // what they ask for that is not drawn yet
    {
      std::map<std::string, std::pair<int, bool>> byShader;
      int blendedN = 0;
      for (const auto& [n, mi] : materialInfo_) {
        auto& e = byShader[mi.shader.empty() ? "(no vmt)" : mi.shader];
        e.first++;
        e.second = mi.known;
        if (mi.translucent || mi.additive) blendedN++;
      }
      std::string line;
      for (const auto& [sh, e] : byShader)
        line += " " + sh + "=" + std::to_string(e.first) + (e.second ? "" : "(unknown)");
      std::printf("[demo] material shaders (%zu materials, %d blended):%s\n", materialInfo_.size(), blendedN,
                  line.c_str());
      // diag: the special-shader materials by name (env_fog/holo debugging)
      for (const auto& [n, mi] : materialInfo_) {
        std::string sh = mi.shader;
        for (char& c : sh) c = (char)std::tolower((unsigned char)c);
        if (sh == "unlittwotexture" || mi.shader.empty())
          std::printf("[demo]   %-60s %s%s%s\n", n.c_str(),
                      mi.shader.empty() ? "(no vmt)" : sh.c_str(), mi.translucent ? " translucent" : "",
                      mi.additive ? " additive" : "");
      }
    }
    std::printf("[demo] world verts bbox: (%g %g %g)..(%g %g %g)\n", bboxMin[0],
                bboxMin[1], bboxMin[2], bboxMax[0], bboxMax[1], bboxMax[2]);
    preparedTextures_.clear();  // an image no group consumed
    preparedVtfs_.clear();
  }

  // the GPU copies of the map: meshes, lightmap pages, cached textures.
  // In-process map change empties these and rebuilds; the renderer, window,
  // console and settings live on.
  void DestroyGpu() {
    if (!rend) return;
    for (Group& g : groups)
      if (g.mesh) rend->DestroyMesh(g.mesh);
    for (Group& g : skyGroups)
      if (g.mesh) rend->DestroyMesh(g.mesh);
    for (BrushModelDraw& bm : brushModels)
      for (Group& g : bm.groups)
        if (g.mesh) rend->DestroyMesh(g.mesh);
    brushModels.clear();
    for (uint32_t t : lightmapTex)
      if (t) rend->DestroyTexture(t);
    for (auto& [k, h] : textureCache_)
      if (h) rend->DestroyTexture(h);
    for (int i = 0; i < 6; i++) {
      if (skyMesh[i]) rend->DestroyMesh(skyMesh[i]);
      if (skyTex[i]) rend->DestroyTexture(skyTex[i]);
      skyMesh[i] = 0;
      skyTex[i] = 0;
    }
    groups.clear();
    cullSpans_ = 0;
    skyGroups.clear();
    has3dSky = false;
    skyName.clear();
    lightmapTex.clear();
    textureCache_.clear();
    preparedTextures_.clear();
    preparedVtfs_.clear();
    noCullCache_.clear();
    atlas = xs::lightmap::Atlas{};
    world = xs::XWorld{};
  }
};

} // namespace

// the config file: %APPDATA%/xsource/config.cfg on Windows, otherwise
// $XDG_CONFIG_HOME/xsource/config.cfg or ~/.config/xsource/config.cfg
static std::string ConfigFilePath() {
#ifdef _WIN32
  const char* appdata = std::getenv("APPDATA");
  const std::string base = appdata && *appdata ? std::string(appdata) : std::string(".");
  return base + "\\xsource\\config.cfg";
#else
  const char* xdg = std::getenv("XDG_CONFIG_HOME");
  const char* home = std::getenv("HOME");
  const std::string base = (xdg && *xdg) ? std::string(xdg)
                                         : std::string(home ? home : ".") + "/.config";
  return base + "/xsource/config.cfg";
#endif
}

// Replace the process with another command line. Windows has no fork/execv;
// _execv is the MinGW/MSVC equivalent (the caller already shut the window down).
static int ExecSelf(const char* exe, char* const* argv) {
#ifdef _WIN32
  return _execv(exe, argv);
#else
  return execv(exe, argv);
#endif
}

static void SleepMicros(long long us) {
  if (us <= 0) return;
#ifdef _WIN32
  Sleep((DWORD)((us + 999) / 1000));
#else
  usleep((useconds_t)us);
#endif
}

static void UnsetEnv(const char* name) {
#ifdef _WIN32
  _putenv_s(name, "");
#else
  unsetenv(name);
#endif
}

// one archived variable from the config file, read before the console starts
static std::string ReadConfigValue(const std::string& name) {
  std::ifstream in(ConfigFilePath());
  for (std::string line; std::getline(in, line);) {
    if (line.compare(0, name.size(), name) != 0 || line.size() <= name.size() ||
        line[name.size()] != ' ')
      continue;
    std::string v = line.substr(name.size() + 1);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    return v;
  }
  return std::string();
}

// one archived variable written before the console exists (the renderer
// fallback: a Vulkan path that failed at startup must not be retried forever)
static bool WriteConfigValue(const std::string& name, const std::string& value) {
  const std::string path = ConfigFilePath();
  std::vector<std::string> lines;
  bool replaced = false;
  {
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
      if (line.compare(0, name.size(), name) == 0 && line.size() > name.size() &&
          line[name.size()] == ' ') {
        lines.push_back(name + " \"" + value + "\"");
        replaced = true;
      } else {
        lines.push_back(line);
      }
    }
  }
  if (!replaced) lines.push_back(name + " \"" + value + "\"");
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  for (const std::string& line : lines) out << line << "\n";
  return (bool)out;
}

// weapon_physgun is an engine easter egg, but only for the Half-Life 2 game
// (and its episodes), never for Source SDK Base / an SDK mod: those get the
// normal SDK weapon set. The profile folder is the first test; the gameinfo
// display name catches a renamed HL2 install, while "sdk" excludes the SDK.
static bool IsHalfLife2Game(const std::string& gameDir, const std::string& gameName) {
  auto lower = [](std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
  };
  const std::string base = lower(std::filesystem::path(gameDir).filename().string());
  static const char* const kProfiles[] = {"hl2", "hl2_complete", "ep2", "episodic", "lostcoast"};
  for (const char* p : kProfiles)
    if (base == p) return true;
  const std::string title = lower(gameName);
  return title.find("half-life") != std::string::npos && title.find("sdk") == std::string::npos;
}

// Garry's Mod content for the physgun easter egg (weapon_physgun): its actual
// view model and materials live in garrysmod/*.vpk. XS_GMOD_DIR overrides the
// known Steam locations; a missing install only disables the extra content.
static std::string FindGmodContent() {
  std::vector<std::string> candidates;
  if (const char* env = std::getenv("XS_GMOD_DIR"); env && *env) candidates.emplace_back(env);
  const char* home = std::getenv("HOME");
#ifdef _WIN32
  for (const char* env : {"ProgramFiles(x86)", "ProgramFiles"}) {
    if (const char* pf = std::getenv(env); pf && *pf)
      candidates.push_back(std::string(pf) + "\\Steam\\steamapps\\common\\GarrysMod\\garrysmod");
  }
#else
  if (home && *home) {
    candidates.push_back(std::string(home) +
                         "/.local/share/Steam/steamapps/common/GarrysMod/garrysmod");
    candidates.push_back(std::string(home) +
                         "/.steam/steam/steamapps/common/GarrysMod/garrysmod");
  }
#endif
  for (const std::string& c : candidates) {
    std::error_code ec;
    if (!std::filesystem::is_directory(c, ec)) continue;
    if (std::filesystem::is_regular_file(c + "/garrysmod_dir.vpk", ec) ||
        std::filesystem::is_regular_file(c + "/gameinfo.txt", ec))
      return c;
  }
  return std::string();
}

// the renderer API names of the video page, and the backend each one creates
static xs::rhi::Api ApiFromName(const std::string& name) {
  if (name == "vulkan") return xs::rhi::Api::Vulkan12;
  return xs::rhi::Api::OpenGL2;  // GL 2.0+/GLES/WebGL share the OpenGL2 backend
}

// The window name and icon the game itself ships: Source shows gameinfo "game"
// in the title and uses resource/game.ico; xash3d reads "title"/"icon" and
// defaults to game.ico in the game's search paths (a mod may keep either in a
// VPK, so both are read through the mounted filesystem, not from disk directly).
struct GameIdentity {
  std::string title = "XSource";
  xs::ImageRgba icon;
};

// The walkable floor under an NPC, from a point trace. Map NPC origins and
// the nav mesh normally sit on the floor, but a stale brush-model origin or a
// nav area centre can leave the character hovering; CBaseNPC stays on its
// ground entity instead. Returns the feet z unchanged when there is no floor.
static float NpcFloorZ(const xs::XWorld& world, const xs::Vec3& feet) {
  const auto tr = xs::collision::TraceBoxBrushes(world, xs::Vec3(0.f, 0.f, 0.f), xs::Vec3(0.f, 0.f, 0.f),
                                                 feet + xs::Vec3(0.f, 0.f, 24.f),
                                                 feet - xs::Vec3(0.f, 0.f, 320.f), 0x1 | 0x2 | 0x8);
  if (!tr.hit || tr.startSolid || tr.planeNormal.z < 0.7f) return feet.z;
  return tr.endPos.z + 0.03125f;  // Source's 1/32 unit ground epsilon
}

// A character model that actually exists in the mounted game. The generic
// agent falls back to HL2's citizen, then to any combatant model the game has;
// a missing model otherwise leaves an empty NPC and a checkerboard.
static std::string ExistingNpcModel(const xs::source::GameFileSystem* fs, const std::string& wanted) {
  if (!fs) return wanted;
  if (!wanted.empty() && fs->Exists(wanted)) return wanted;
  static const char* const kFallbacks[] = {
      "models/humans/group01/male_01.mdl", "models/humans/group01/male_02.mdl",
      "models/humans/group01/female_01.mdl", "models/police.mdl",
      "models/combine_soldier.mdl", "models/zombie/classic.mdl"};
  for (const char* c : kFallbacks)
    if (fs->Exists(c)) {
      if (!wanted.empty()) std::printf("[npc] model %s missing, using %s\n", wanted.c_str(), c);
      return c;
    }
  return wanted;
}

static GameIdentity ReadGameIdentity(const xs::source::GameFileSystem& fs) {
  GameIdentity id;
  if (!fs.GameName().empty()) id.title = fs.GameName();
  std::vector<std::string> names;
  if (!fs.GameIconName().empty()) {
    const std::string raw = fs.GameIconName();
    names.push_back(raw);
    // xash3d appends .ico to a bare icon name; the engine here also reads the
    // BMP Source ships, so both supported extensions are tried
    const size_t dot = raw.find_last_of('.');
    const size_t slash = raw.find_last_of("/\\");
    const std::string stem = (dot == std::string::npos || (slash != std::string::npos && dot < slash))
                                 ? raw : raw.substr(0, dot);
    names.push_back(stem + ".ico");
    names.push_back(stem + ".bmp");
  }
  // Source's shipped file first, then xash3d's root game.ico and the BMP pair
  for (const char* n : {"resource/game.ico", "game.ico", "resource/game-icon.bmp",
                        "resource/game_1bpp.ico"})
    names.push_back(n);
  std::set<std::string> tried;
  for (const std::string& name : names) {
    if (name.empty() || !tried.insert(name).second) continue;
    std::vector<uint8_t> bytes;
    if (!fs.ReadFile(name, bytes)) continue;
    std::string err;
    if (xs::DecodeGameIcon(bytes.data(), bytes.size(), id.icon, &err)) break;
    std::printf("[demo] game icon %s: %s\n", name.c_str(), err.c_str());
  }
  return id;
}

#ifdef _WIN32
// The build owns main (SDL_MAIN_HANDLED; SDL2main is not linked). Keep the
// SDL_main entry too for toolchains that still carry SDL2main, and give the
// MinGW console startup a plain main in every case.
extern "C" int SDL_main(int argc, char** argv);
int main(int argc, char** argv) { return SDL_main(argc, argv); }
extern "C" int SDL_main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
  // command line: xs_demo [map.bsp] [--game <dir>] [--width N] [--height N]
  // Source-style layout: the default game is the `hl2` directory beside xs_demo.
  std::string mapPath, gameDir;
  // A restarted process passes /proc/self/exe as argv[0]; resolve it to the
  // real binary so the game/language commands still find the folders beside
  // the executable instead of looking under /proc/self.
  std::error_code exeEc;
  std::filesystem::path exePath = std::filesystem::canonical(argv[0], exeEc);
  if (exeEc) exePath = std::filesystem::absolute(argv[0], exeEc);
  const std::filesystem::path executableDir = exePath.parent_path();
  gameDir = (executableDir / "hl2").string();
  // The default is strictly the base HL2 game root. Aggregate profiles such as
  // hl2_complete must be selected explicitly with -game.

  int winW = 1280, winH = 720;
  std::string fontFile;  // --font <ttf>: text for the HUD and menus
  bool fontArg = false;  // the user's explicit --font wins over the scheme's
  std::string apiArg;    // --api <opengl|vulkan>: the renderer API for this run
  std::string languageArg;  // -language <shortname>: cl_language for this run
  std::string landmarkName;             // set when arriving through a level change
  float landmarkOffset[3] = {0, 0, 0};  // player offset from that landmark
  bool startMenu = false;               // no-map launches enable GameUI below; --menu forces it
  bool hasView = false;                 // --view yaw,pitch: the view the player left with
  float viewYaw = 0.f, viewPitch = 0.f;
  bool playMode = false;  // --play: walk on the map instead of flying
  int threadsOverride = 0;  // -threads N: the worker count of xsource_mcore
  // Source command line: "+name args" runs the console command after the
  // configs (e.g. +sv_cheats 1 +noclip); the arguments run up to the next +/-
  std::vector<std::string> startCommands;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a.size() > 1 && a[0] == '+') {
      std::string line = a.substr(1);
      while (i + 1 < argc && argv[i + 1][0] != '+' && argv[i + 1][0] != '-') line += std::string(" ") + argv[++i];
      startCommands.push_back(line);
      continue;
    }
    auto next = [&]() -> std::string { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--game" || a == "-game") {
      const std::string requestedGame = next();
      const std::filesystem::path requestedPath(requestedGame);
      if (!requestedPath.is_absolute()) {
        const std::filesystem::path besideExecutable = executableDir / requestedPath;
        // Source game names (e.g. -game lostcoast/cstrike) are relative to
        // the engine executable, not to the caller's current directory.
        if (std::filesystem::exists(besideExecutable) ||
            !std::filesystem::exists(requestedPath))
          gameDir = besideExecutable.string();
        else
          gameDir = requestedPath.string();
      } else {
        gameDir = requestedGame;
      }
    }
    else if (a == "--play") playMode = true;
    else if (a == "-threads" || a == "--threads") threadsOverride = std::atoi(next().c_str());
    else if (a == "--font") fontFile = next(), fontArg = true;
    else if (a == "--api") apiArg = next();
    else if (a == "-language" || a == "--language") languageArg = next();
    else if (a == "--menu") startMenu = true;
    else if (a == "--landmark") landmarkName = next();
    else if (a == "--view") {
      const std::string v = next();
      if (std::sscanf(v.c_str(), "%f,%f", &viewYaw, &viewPitch) == 2) hasView = true;
    } else if (a == "--landmark-offset") {
      const std::string v = next();
      std::sscanf(v.c_str(), "%f,%f,%f", &landmarkOffset[0], &landmarkOffset[1], &landmarkOffset[2]);
    }
    else if (a == "--width") winW = std::atoi(next().c_str());
    else if (a == "--height") winH = std::atoi(next().c_str());
    else if (a.size() > 1 && a[0] == '-') std::printf("[demo] ignoring unknown option %s\n", a.c_str());
    else if (mapPath.empty()) mapPath = a;
    else if (gameDir.empty()) gameDir = a;
  }
  // The default hl2 directory may use the Steam Linux depot layout. The
  // filesystem resolver finds a sibling GameInfo profile when needed while
  // keeping hl2 as the logical game/content root. Explicit -game roots must
  // still resolve through their own gameinfo.txt (or the same hl2 depot rule).
  xs::source::GameFileSystem gameProbe;
  std::string gameProbeError;
  if (!gameProbe.OpenGame(gameDir, &gameProbeError)) {
    std::fprintf(stderr, "[demo] cannot open game root %s: %s\n", gameDir.c_str(),
                 gameProbeError.c_str());
    std::printf("usage: %s [map.bsp] [-game <dir>] [--width N] [--height N] "
                "[--api opengl|vulkan]\n", argv[0]);
    return 1;
  }
  // the game profile: weapon_physgun is only part of Half-Life 2, not of the
  // Source SDK / an SDK mod (the profile folder and gameinfo title decide)
  const bool hl2Game = IsHalfLife2Game(gameDir, gameProbe.GameName());
  std::printf("[demo] game profile: %s (weapon_physgun %s)\n",
              gameProbe.GameName().empty() ? gameDir.c_str() : gameProbe.GameName().c_str(),
              hl2Game ? "enabled" : "not part of this SDK game");
  // the game's own window title and icon (gameinfo + resource/game.ico)
  GameIdentity gameIdentity = ReadGameIdentity(gameProbe);
  std::printf("[demo] game identity: \"%s\", icon %dx%d\n", gameIdentity.title.c_str(),
              gameIdentity.icon.w, gameIdentity.icon.h);
  // Source's language selection: -language overrides cl_language; the value is
  // one of the game's short names (russian, german, ...). Only languages the
  // mounted game files actually carry are offered/used.
  const std::vector<std::string> availableLanguages = xs::demo::DetectLanguages(gameProbe);
  std::string languageName = "english";
  {
    std::string requested = !languageArg.empty() ? languageArg : ReadConfigValue("cl_language");
    if (requested.empty()) {
      if (const char* env = std::getenv("LANG")) requested = env;  // Source's non-Steam fallback
    }
    if (!requested.empty()) {
      const std::string normalized = xs::demo::NormalizeLanguage(requested);
      if (std::find(availableLanguages.begin(), availableLanguages.end(), normalized) !=
          availableLanguages.end())
        languageName = normalized;
      else if (!languageArg.empty())
        std::printf("[demo] language \"%s\" is not installed; using english\n", languageArg.c_str());
    }
  }
  std::printf("[demo] language: %s (%zu available)\n", languageName.c_str(),
              availableLanguages.size());

  if (winW < 320) winW = 320;
  if (winH < 240) winH = 240;
  DemoApp app;
   // the game's HUD panel layout (scripts/HudLayout.res) and scheme colors
  xs::ui::HudScheme hudScheme;
  // the engine's own scheme (GameUI: the console, dialogs): SourceScheme.res
  xs::ui::HudScheme sourceScheme;
  // the game's HUD animation script (scripts/HudAnimations.txt), its controller
  // (parsed for the window size, positions are in screen pixels) and the
  // trackers of the game panels' OnThink logic that start its events
  std::string hudAnimText;
  xs::ui::HudAnimationController hudAnim;
  int hudAnimW = 0, hudAnimH = 0;
  float hudPrevPower = -1.f;  // SUITPOWER_INIT
  int hudPrevDevices = -1, hudPrevLow = -1;
  int hudPrevHealth = -1;  // CHudHealth's m_iHealth (INIT_HEALTH -1 before the first think)
  // CHudAmmo / CHudSecondaryAmmo / CHudWeaponSelection think state (-2: not seen yet)
  int hudPrevWeapon = -2, hudPrevAmmo = -1, hudPrevAmmo2 = -1, hudPrevSec = -1;
  bool hudPrevSelOpen = false;
  int hudPrevHighlight = -1;
  xs::demo::QuickInfo quickInfo;  // CHUDQuickInfo's fade and warnings

  // reads a map file into the engine: world, materials, file system mounts,
  // HUD layout. Called once at startup and again on an in-process map change
  // (DestroyGpu empties the old GPU copies first). The initial call fails
  // fatally; later failures are reported and keep the engine running.
  auto LoadMapData = [&](const std::string& path, bool quitOnError) -> bool {
    (void)quitOnError;
    std::vector<uint8_t> data;
    if (!xs::ReadWholeFile(path, data)) {
      // Source maps may live in a mounted VPK rather than gameDir/maps.
      // Resolve the virtual maps/<name>.bsp through the selected gameinfo.
      xs::source::GameFileSystem mounted;
      std::string ferr;
      const std::string mapName = std::filesystem::path(path).stem().string();
      if (!gameDir.empty() && mounted.OpenGame(gameDir, &ferr) &&
          !mounted.ReadFile("maps/" + mapName + ".bsp", data, &ferr)) {
        std::fprintf(stderr, "cannot open %s: %s\n", path.c_str(), ferr.c_str());
        return false;
      }
      if (data.empty()) {
        std::fprintf(stderr, "cannot open %s\n", path.c_str());
        return false;
      }
    }
    app.world = xs::XWorld{};
    app.areaPortals.SetWorld(nullptr);
    app.mapName = std::filesystem::path(path).stem().string();
    std::string lerr;
    if (!xs::LoadXWorld(data, app.world, lerr)) {
      std::fprintf(stderr, "load failed: %s\n", lerr.c_str());
      return false;
    }
    app.staticProps.clear();
    {
      std::string perr;
      if (!xs::LoadStaticProps(data, app.staticProps, nullptr, &perr))
        std::printf("[demo] static props: %s\n", perr.c_str());
    }

    // search roots: map dir, parent dir, extra dirs from argv
    std::string dir, base;
    SplitDirBase(path, dir, base);
    app.searchRoots.clear();
    app.searchRoots.push_back(dir);
    if (dir != "." && dir != "/" && !dir.empty()) {
      size_t slash = dir.find_last_of("/\\");
      if (slash != std::string::npos && slash > 0)
        app.searchRoots.push_back(dir.substr(0, slash));
    }
    if (!gameDir.empty()) app.searchRoots.push_back(gameDir);
    // the 3D skybox anchor of this map, before any mesh building
    app.ParseSkyCamera();
    app.ParseSkyName();
    app.ParseFogController();

    // Source maps: the first argument after the map is the game folder (e.g.
    // ".../Half-Life 2/hl2"); its gameinfo.txt defines the search paths
    if (IsSourceWorld(app.world)) {
      app.sourceMaterials = std::make_unique<xs::source::MaterialResolver>();
      std::vector<uint8_t> pak;
      if (xs::ExtractSourcePakLump(data, pak)) {
        std::string perr;
        if (app.sourceMaterials->AddEmbeddedPak(std::move(pak), &perr))
          std::printf("[demo] embedded map materials mounted\n");
        else
          std::printf("[demo] embedded pak not usable: %s\n", perr.c_str());
      }
      if (!gameDir.empty()) {
        std::string gerr;
        if (app.sourceMaterials->OpenGame(gameDir, &gerr)) {
          for (const auto& m : app.sourceMaterials->Files().Mounts())
            std::printf("[demo] mount %s\n", m.c_str());
          // Garry's Mod's physgun model/materials (after HL2, so HL2 always wins).
          // An SDK game does not get the physgun nor its extra content.
          const std::string gmod = hl2Game ? FindGmodContent() : std::string();
          if (!gmod.empty()) {
            std::string xerr;
            if (app.sourceMaterials->AddContentDir(gmod, &xerr))
              std::printf("[demo] extra content: %s (weapon_physgun)\n", gmod.c_str());
            else
              std::printf("[demo] extra content skipped: %s (%s)\n", gmod.c_str(), xerr.c_str());
          }
          // the HUD layout and the scheme colors of the game (platform work:
          // the game's .res files position the interface)
          std::string herr;
          hudScheme = xs::ui::HudScheme{};
          {
            std::vector<uint8_t> ab;
            hudAnimText = app.sourceMaterials->Files().ReadFile("scripts/HudAnimations.txt", ab)
                              ? std::string(ab.begin(), ab.end())
                              : std::string();
            hudAnimW = hudAnimH = 0;  // parsed again for the window on the next HUD frame
          }
          sourceScheme = xs::ui::HudScheme{};
          if (!xs::ui::LoadScheme(app.sourceMaterials->Files(), "resource/SourceScheme.res",
                                  sourceScheme))
            std::printf("[demo] resource/SourceScheme.res not loaded\n");
          if (xs::ui::LoadHudScheme(app.sourceMaterials->Files(), hudScheme, &herr))
            std::printf("[demo] hud layout: %zu panels, %zu scheme colors\n",
                        hudScheme.elements.size(), hudScheme.colors.size());
          else
            std::printf("[demo] hud layout not loaded: %s\n", herr.c_str());
        } else {
          std::printf("[demo] cannot open game %s: %s\n", gameDir.c_str(), gerr.c_str());
        }
      }
    }
    return true;
  };
  // the main menu runs on the game's background map (GameUI: scripts/
  // ChapterBackgrounds.txt maps the last unlocked chapter to backgroundNN; the
  // level is loaded as a background level: no player, no HUD, the menu over it)
  if (mapPath.empty()) startMenu = true;
  bool inBackgroundLevel = false;
  bool menuOnly = false;
  if (startMenu && mapPath.empty() && !gameDir.empty()) {
    xs::source::MaterialResolver bgFiles;
    std::vector<uint8_t> b;
    std::string bg = "background01";
    if (bgFiles.OpenGame(gameDir) && bgFiles.Files().ReadFile("scripts/ChapterBackgrounds.txt", b)) {
      std::vector<xs::kv::Node> nodes;
      if (xs::kv::Parse(std::string(b.begin(), b.end()), nodes) && !nodes.empty() && nodes[0].isBlock)
        if (const xs::kv::Node* c = xs::kv::Find(nodes[0].children, "1")) bg = c->value;  // chapter 1
    }
    const std::filesystem::path bgMap = std::filesystem::path(gameDir) / "maps" / (bg + ".bsp");
    std::error_code ec;
    bool backgroundExists = std::filesystem::exists(bgMap, ec);
    if (!backgroundExists) {
      xs::source::GameFileSystem mountedBackground;
      std::string mountError;
      backgroundExists = mountedBackground.OpenGame(gameDir, &mountError) &&
                         mountedBackground.Exists("maps/" + bg + ".bsp");
    }
    if (backgroundExists) {
      // Keep the logical hl2 path. LoadMapData resolves this virtual BSP
      // through the mounted Source filesystem when it is inside a VPK.
      mapPath = bgMap.string();
      inBackgroundLevel = true;
      playMode = false;
      std::printf("[demo] background level: %s\n", bg.c_str());
    }
  }
  // No map argument means GameUI, not an automatically selected chapter or
  // credits map. Missing background content must not prevent opening GameUI.
  if (mapPath.empty()) {
    menuOnly = true;
    inBackgroundLevel = true;
    playMode = false;
    startMenu = true;
    app.sourceMaterials = std::make_unique<xs::source::MaterialResolver>();
    std::string mountError;
    if (!app.sourceMaterials->OpenGame(gameDir, &mountError)) {
      std::fprintf(stderr, "[demo] cannot mount menu resources: %s\n", mountError.c_str());
      return 1;
    }
    for (const auto& m : app.sourceMaterials->Files().Mounts())
      std::printf("[demo] mount %s\n", m.c_str());
    xs::ui::LoadScheme(app.sourceMaterials->Files(), "resource/SourceScheme.res", sourceScheme);
    std::string hudError;
    xs::ui::LoadHudScheme(app.sourceMaterials->Files(), hudScheme, &hudError);
    std::printf("[demo] main menu without background BSP (base HL2 content missing or incomplete)\n");
    // No substitute BSP is generated. The render loop uses the cleared world
    // while GameUI remains visible until the user chooses a real map.
  } else if (!LoadMapData(mapPath, true)) {
    return 2;
  }

  // window
  // ---- the system analyzer ---------------------------------------------------
  // CPU, memory, GPU and Vulkan readiness. A machine with Vulkan 1.1+ starts on
  // Vulkan; every other machine starts on OpenGL. The probe never links the
  // Vulkan loader, so a Windows 7 box without vulkan-1.dll is a normal result.
  const xs::sys::SystemInfo sysInfo = xs::sys::Probe();
  for (const std::string& line : xs::sys::DescribeLines(sysInfo))
    std::printf("[sys] %s\n", line.c_str());
  std::fflush(stdout);  // keep the report before any stderr fallback message
  const bool vulkanUsable = xs::build::kHasVulkan && sysInfo.vulkan.available;

  // the renderer API: an explicit --api wins. Otherwise r_api_auto (the default)
  // picks Vulkan 1.1+ when the analyzer found it, and the video settings'
  // r_api / r_api_auto 0 pair is the manual override. The window is made for the
  // API: an OpenGL context for OpenGL, a Vulkan surface for Vulkan.
  std::string apiName;
  std::string apiSource;
  const std::string savedApi = ReadConfigValue("r_api");
  const std::string savedAuto = ReadConfigValue("r_api_auto");
  const bool autoApi = savedAuto.empty() || savedAuto == "1";
  if (!apiArg.empty()) {
    apiName = apiArg;
    apiSource = "--api";
  } else if (autoApi) {
    apiName = vulkanUsable ? "vulkan" : "opengl";
    apiSource = "auto";
  } else if (!savedApi.empty()) {
    apiName = savedApi;
    apiSource = "video settings";
  } else {
    // r_api_auto 0 with no saved API is a damaged/partial config: OpenGL is
    // the safe manual default
    apiName = "opengl";
    apiSource = "video settings";
  }
  if (apiName != "opengl" && apiName != "vulkan") {
    std::fprintf(stderr, "[demo] unknown renderer \"%s\"; using OpenGL\n", apiName.c_str());
    apiName = "opengl";
    apiSource = "fallback";
  }
  if (apiName == "vulkan" && !xs::build::kHasVulkan) {
    std::fprintf(stderr, "[demo] Vulkan is not compiled into this build; using OpenGL\n");
    apiName = "opengl";
    apiSource = "fallback";
  }
  // Vulkan 1.1+ is the contract. On an OpenGL-only machine `--api vulkan` is
  // not applied at all: no error, no restart, the game simply runs on OpenGL.
  if (apiName == "vulkan" && !vulkanUsable) {
    std::fprintf(stderr,
                 "[demo] Vulkan 1.1+ is not available on this machine; %s, using OpenGL\n",
                 apiSource == "--api" ? "--api vulkan is ignored"
                                      : "the selected Vulkan renderer is not available");
    apiName = "opengl";
    apiSource = "fallback";
  }
  if (apiName == "opengl" && !xs::build::kHasGl) {
    if (vulkanUsable) {
      std::fprintf(stderr, "[demo] this build has no OpenGL backend; using Vulkan\n");
      apiName = "vulkan";
      apiSource = "fallback";
    } else {
      std::fprintf(stderr, "[demo] this build has no usable renderer\n");
      return 5;
    }
  }
  std::printf("[demo] renderer selection: %s (%s)\n", apiName.c_str(), apiSource.c_str());
  // an API that cannot start (no backend, or the driver refused it) restarts the
  // program with OpenGL: the window is already made for the failed API
  auto relaunchWithOpenGL = [&](const char* why) {
    if (!xs::build::kHasGl) {  // nothing to fall back to
      std::fprintf(stderr, "renderer %s: %s (this build has no OpenGL backend)\n", apiName.c_str(), why);
      return 5;
    }
    std::printf("[demo] renderer %s: %s; restarting with OpenGL\n", apiName.c_str(), why);
    std::fflush(stdout);
    // a Vulkan path that failed at startup is not retried at every launch
    WriteConfigValue("r_api_auto", "0");
    WriteConfigValue("r_api", "opengl");
    std::vector<std::string> a(argv, argv + argc);
    a[0] = exePath.string();
    a.push_back("--api");
    a.push_back("opengl");
    std::vector<char*> av;
    for (std::string& x : a) av.push_back(x.data());
    av.push_back(nullptr);
    xs::platform::ShutdownWindow();
    ExecSelf(exePath.string().c_str(), av.data());
    std::fprintf(stderr, "cannot restart with OpenGL\n");
    return 5;
  };
  const bool vulkan = apiName == "vulkan";
  const bool windowOk = vulkan
      ? xs::platform::CreateWindowVulkan(gameIdentity.title.c_str(), winW, winH, winW, winH)
      : xs::platform::CreateWindow(gameIdentity.title.c_str(), winW, winH, winW, winH);
  if (!windowOk) {
    if (vulkan) return relaunchWithOpenGL("the Vulkan window could not be created");
    return 4;
  }
  if (gameIdentity.icon.w > 0 && gameIdentity.icon.h > 0)
    xs::platform::SetWindowIcon(gameIdentity.icon.pixels.data(), gameIdentity.icon.w,
                                gameIdentity.icon.h);
  std::unique_ptr<xs::rhi::IRenderer> renderer(xs::rhi::CreateRenderer(ApiFromName(apiName)));
  if (!renderer) {
    if (apiName == "opengl") {
      std::fprintf(stderr, "no renderer available\n");
      return 5;
    }
    return relaunchWithOpenGL("not built into this version");
  }
  int glMaj = 0, glMin = 0;
  if (!renderer->Init(xs::platform::GlProcAddress, glMaj, glMin)) {
    if (apiName == "opengl") {
      std::fprintf(stderr, "renderer init failed\n");
      return 6;
    }
    renderer.reset();
    return relaunchWithOpenGL("initialisation failed");
  }
  std::printf("[demo] renderer: %s\n", apiName.c_str());
  app.rend = renderer.get();
  // xsource_mcore (archived, default 1): the worker pool. The config value is
  // read here so the map load below already follows it; the frame loop keeps
  // following the console variable at runtime.
  {
    const std::string cfgMcore = ReadConfigValue("xsource_mcore");
    // An absent config entry means the documented default (1 = all cores but
    // one), not 0: atoi("") would otherwise make the first map load serial.
    int mode = cfgMcore.empty() ? 1 : std::atoi(cfgMcore.c_str());
    if (threadsOverride > 0) mode = threadsOverride;  // -threads wins before the load
    xs::threads::Pool().SetEnabled(mode != 0);
    if (mode > 1)
      xs::threads::Pool().SetWorkers((unsigned)std::min(mode, 31));
  }
  // text: the given font, else a system font with Latin and Cyrillic
  if (fontFile.empty()) {
    const char* candidates[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf"};
    for (const char* c : candidates) {
      if (std::FILE* f = std::fopen(c, "rb")) {
        std::fclose(f);
        fontFile = c;
        break;
      }
    }
  }
  xs::text::TextRenderer text;
  {
    // the UI's body text follows the scheme's own "Default" font (the game's
    // family and size for this screen; the Windows families stand in as the
    // local DejaVu). An explicit --font or a scheme-less launch falls back to
    // the fixed 16px file.
    bool ok = false;
    std::string terr;
    if (!fontArg && app.sourceMaterials) {
      xs::ui::HudFont f;
      std::string fileName;
      std::vector<uint8_t> bytes;
      if (xs::ui::ResolveSchemeFont(hudScheme, "Default", winH, true, f) &&
          !f.family.empty() &&
          xs::ui::FindSchemeFontFile(app.sourceMaterials->Files(), f.family, fileName) &&
          app.sourceMaterials->Files().ReadFile("resource/" + fileName, bytes) &&
          text.InitWithBytes(renderer.get(), bytes, f.tall, &terr)) {
        ok = true;
        std::printf("[demo] ui body font from the scheme (%s %dpx)\n", f.family.c_str(),
                    f.tall);
      }
    }
    if (!ok && !fontFile.empty()) {
      if (!text.Init(renderer.get(), fontFile, 16, &terr))
        std::printf("[demo] text disabled: %s\n", terr.c_str());
    } else if (!ok) {
      std::printf("[demo] text disabled: no font (use --font <file.ttf>)\n");
    }
  }
  app.BuildLightmaps(renderer.get());
  app.BuildMeshes();
  app.BuildStaticProps();
  app.AddPropCollision();
  app.BuildSkyBox();
  renderer->Resize(winW, winH);
  std::printf("[demo] %s: %zu groups, %zu texinfos, format=%s\n", mapPath.c_str(),
              app.groups.size(), app.world.texinfos.size(),
              xs::WorldFormatName(app.world.format));

  // --- camera: start at the map's player spawn (Source rules: the Master
  // info_player_start, else the first one, else a deathmatch spot), fall back
  // to a safe offset when absent
  float camPos[3] = {65.f, 65.f, 96.f};
  float yaw = 210.f, pitch = -25.f;
  {
    xs::Entity spawn;
    if (xs::PickSpawnEntity(xs::ParseEntityBlock(app.world.entityBlock), spawn)) {
      if (const std::string* origin = spawn.Get("origin")) {
        float x = 0, y = 0, z = 0;
        if (std::sscanf(origin->c_str(), "%f %f %f", &x, &y, &z) == 3) {
          camPos[0] = x;
          camPos[1] = y;
          camPos[2] = z + (inBackgroundLevel ? 64.f : 22.f);  // the player's eye on a background level
        }
      }
      if (const std::string* angles = spawn.Get("angles")) {
        float p = 0, y2 = 0, r = 0;
        if (std::sscanf(angles->c_str(), "%f %f %f", &p, &y2, &r) == 3) {
          pitch = p;
          yaw = y2;
        }
      } else if (const std::string* ang = spawn.Get("angle")) {
        float y2 = 0;
        if (std::sscanf(ang->c_str(), "%f", &y2) == 1) yaw = y2;
      }
      std::printf("[demo] camera at player spawn: %g %g %g, yaw %g\n",
                  camPos[0], camPos[1], camPos[2], yaw);
    }
  }
  // origin of the entity of this class and targetname, if the map has it
  auto findEntityOrigin = [&](const char* cls, const std::string& name, float out[3]) {
    for (const xs::Entity& e : xs::ParseEntityBlock(app.world.entityBlock)) {
      const std::string* c = e.GetClassname();
      const std::string* tn = e.Get("targetname");
      const std::string* org = e.Get("origin");
      if (!c || *c != cls || !tn || *tn != name || !org) continue;
      return std::sscanf(org->c_str(), "%f %f %f", &out[0], &out[1], &out[2]) == 3;
    }
    return false;
  };
  if (!landmarkName.empty()) {
    float lm[3];
    if (findEntityOrigin("info_landmark", landmarkName, lm)) {
      camPos[0] = lm[0] + landmarkOffset[0];
      camPos[1] = lm[1] + landmarkOffset[1];
      camPos[2] = lm[2] + landmarkOffset[2] + 22.f;  // camPos = origin + 22
      std::printf("[demo] arrived by landmark %s at %g %g %g\n", landmarkName.c_str(), camPos[0],
                  camPos[1], camPos[2]);
    } else {
      std::printf("[demo] landmark %s not found: default spawn\n", landmarkName.c_str());
    }
  }
  // headless test hook: XS_START="x y z" puts the feet at that point (play mode)
  if (const char* st = std::getenv("XS_START")) {
    float fx = 0, fy = 0, fz = 0;
    if (std::sscanf(st, "%f %f %f", &fx, &fy, &fz) == 3) {
      camPos[0] = fx;
      camPos[1] = fy;
      camPos[2] = fz + 22.f;  // camPos = feet + 22 (see the spawn code)
    }
    UnsetEnv("XS_START");  // test only for this map: level changes start a new process
  }
  // headless test hook: XS_VIEW="yaw pitch" sets the view (test only for this map)
  if (const char* vw = std::getenv("XS_VIEW")) {
    float vy = 0, vp = 0;
    if (std::sscanf(vw, "%f %f", &vy, &vp) == 2) {
      yaw = vy;
      pitch = vp;
    }
    UnsetEnv("XS_VIEW");
  }
  // a background level's view: the point_viewcontrol a logic_auto enables
  // on map spawn ("OnMapSpawn" "view_controller,Enable,..."), looking at its
  // target entity (the engine's view from the camera entity, not the player)
  auto setupBackgroundView = [&]() {
    const std::vector<xs::Entity> ents = xs::ParseEntityBlock(app.world.entityBlock);
    std::string camName;
    for (const xs::Entity& e : ents) {
      const std::string* c = e.GetClassname();
      if (!c || *c != "logic_auto") continue;
      for (const auto& kv : e.pairs)
        if (kv.key == "OnMapSpawn") {
          const size_t c1 = kv.value.find(',');
          if (c1 != std::string::npos && kv.value.compare(c1 + 1, 6, "Enable") == 0)
            camName = kv.value.substr(0, c1);
        }
    }
    auto byName = [&](const std::string& n) -> const xs::Entity* {
      for (const xs::Entity& e : ents)
        if (const std::string* t = e.Get("targetname"); t && *t == n) return &e;
      return nullptr;
    };
    if (const xs::Entity* cam = camName.empty() ? nullptr : byName(camName)) {
      float o[3] = {0, 0, 0}, a3[3] = {0, 0, 0};
      if (const std::string* v = cam->Get("origin")) std::sscanf(v->c_str(), "%f %f %f", &o[0], &o[1], &o[2]);
      if (const std::string* v = cam->Get("angles")) std::sscanf(v->c_str(), "%f %f %f", &a3[0], &a3[1], &a3[2]);
      camPos[0] = o[0]; camPos[1] = o[1]; camPos[2] = o[2];
      pitch = -a3[0];  // Source pitch is positive down
      yaw = a3[1];
      if (const std::string* t = cam->Get("target"))
        if (const xs::Entity* tg = byName(*t))
          if (const std::string* v = tg->Get("origin")) {
            float q[3];
            if (std::sscanf(v->c_str(), "%f %f %f", &q[0], &q[1], &q[2]) == 3) {
              const float dx = q[0] - o[0], dy = q[1] - o[1], dz = q[2] - o[2];
              yaw = std::atan2(dy, dx) * 180.f / 3.14159265f;
              pitch = std::atan2(dz, std::hypot(dx, dy)) * 180.f / 3.14159265f;
            }
          }
      std::printf("[demo] background view: %s at %g %g %g, yaw %g pitch %g\n", camName.c_str(), o[0], o[1],
                  o[2], yaw, pitch);
    }
  };
  if (inBackgroundLevel) setupBackgroundView();
  // the view carries over from the previous map (set by the level change)
  if (hasView) {
    yaw = viewYaw;
    pitch = viewPitch;
  }
  float speed = 180.f;
  bool keysDown[512] = {false};
  // headless test hook: XS_HOLD=<keys> holds keys from the start (e.g. "d");
  // comma-separated decimal tokens are raw keysyms ("w,304" = W + LSHIFT)
  if (const char* hold = std::getenv("XS_HOLD"))
    for (const char* p = hold; *p;) {
      const char* end = std::strchr(p, ',');
      const std::string token = end ? std::string(p, (size_t)(end - p)) : std::string(p);
      if (!token.empty() && token.find_first_not_of("0123456789") == std::string::npos)
        keysDown[std::atoi(token.c_str()) & 511] = true;
      else
        for (const char c : token) keysDown[(unsigned char)c] = true;
      p = end ? end + 1 : p + std::strlen(p);
    }

  // the suit's aux power starts full; the test hook presets it (a screenshot
  // of the HudSuitPower chunk bar at a chosen charge)
  float auxPower = 100.f;
  if (const char* aux = std::getenv("XS_AUXPOWER")) {
    double v = std::atof(aux);
    auxPower = v < 0.f ? 0.f : v > 100.f ? 100.f : (float)v;
    std::printf("[demo] aux power preset %g%%\n", auxPower);
  }

  // play mode: a first-person player on the map's collision (Source maps)
  std::unique_ptr<xs::play::SourcePlayer> player;
  bool flyMode = !playMode;
  bool thirdPerson = false;  // thirdperson: the camera sits behind the player
  xs::demo::Weapons weapons;             // the player's guns (impulse 101 gives them)
  bool weaponsLoaded = false;            // the weapon list is read from the game's scripts (once)
  // weapon_* map entities and the `drop` command: a world pickup with its own
  // clip/reserve; touching it gives the weapon and removes the prop
  struct WorldWeaponPickup {
    std::string cls;
    int prop = -1;
    const void* id = nullptr;
    int clip = 0, reserve = 0;
    xs::Vec3 pos;
    double pickupAt = 0.0;
  };
  std::vector<WorldWeaponPickup> weaponPickups;
  bool weaponPickupsSpawned = false;
  bool mapNpcsSpawned = false;
  // the minimal NPC weapon-use layer: dummy combatants on the map with their
  // own active weapon, clip/reserve, reload and fire conditions
  std::vector<xs::npc::Agent> npcAgents;
  std::map<int, xs::npc::Squad> npcSquads;
  xs::demo::CloseCaptionTable captionTable;
  xs::demo::SentenceTable sentenceTable;
  xs::demo::CaptionQueue captions;
  xs::demo::ScenePlayer scenePlayer;
  xs::demo::DialogueQueue dialogue;
  std::map<std::string, xs::demo::FacialController> npcFaces;
  std::vector<std::string> pendingScenes;
  bool captionsLoaded = false;
  // the derived navmesh: grid areas sampled from the BSP collision, A* over
  // their links, and string-pulled paths for the NPC schedule layer
  xs::nav::Mesh navMesh;
  bool navReady = false;
  std::function<bool(const xs::Vec3&, const xs::Vec3&)> navClear;
  auto buildNavMesh = [&]() {
    if (navReady) return;
    const xs::Vec3 centre(camPos[0], camPos[1], camPos[2]);
    auto clear = [&](const xs::Vec3& a, const xs::Vec3& b) {
      const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(-16, -16, 0), xs::Vec3(16, 16, 72),
                                                     a + xs::Vec3(0, 0, 36), b + xs::Vec3(0, 0, 36),
                                                     0x1 | 0x2 | 0x8);
      return !tr.hit || tr.fraction > 0.98f;
    };
    navClear = clear;
    // source nav data first: maps/<map>.nav through the game filesystem;
    // otherwise derive a local mesh from the BSP floor/headroom traces
    std::vector<uint8_t> navBytes;
    if (app.sourceMaterials && !app.mapName.empty() &&
        app.sourceMaterials->Files().ReadFile("maps/" + app.mapName + ".nav", navBytes) &&
        navMesh.LoadSourceNav(navBytes, clear)) {
      navReady = navMesh.WalkableCount() > 0;
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[nav] loaded maps/%s.nav: %zu areas\n", app.mapName.c_str(), navMesh.Count());
      return;
    }
    auto floor = [&](float x, float y, float& z) {
      const xs::Vec3 start(x, y, centre.z + 384.f), end(x, y, centre.z - 768.f);
      const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                     start, end, 0x1 | 0x2 | 0x8);
      if (!tr.hit || tr.startSolid || tr.planeNormal.z < 0.7f) return false;
      z = tr.endPos.z;
      if (xs::collision::PointContents(app.world, xs::Vec3(x, y, z + 18.f)) != 0 ||
          xs::collision::PointContents(app.world, xs::Vec3(x, y, z + 54.f)) != 0)
        return false;
      return true;
    };
    navMesh.Build(centre, 768.f, 48.f, floor, clear);
    navReady = navMesh.WalkableCount() > 0;
    if (std::getenv("XS_WPNDIAG"))
      std::printf("[nav] derived mesh: %zu areas (%zu walkable), centre %.0f %.0f %.0f\n",
                  navMesh.Count(), navMesh.WalkableCount(), centre.x, centre.y, centre.z);
  };
  xs::demo::ViewModel viewModel;         // the first-person weapon model
  // creates the walking player at the current camera feet point; the caller
  // teleports it to the real spawn afterwards when needed
  auto CreatePlayer = [&]() -> bool {
    auto p = std::make_unique<xs::play::SourcePlayer>();
    const float feet[3] = {camPos[0], camPos[1], camPos[2] - 22.f};  // camPos = feet + 22
    std::string perr;
    if (!p->Init(app.world, feet, &perr)) {
      std::printf("[demo] play mode unavailable (%s): fly mode\n", perr.c_str());
      return false;
    }
    float settled[3];
    p->Feet(settled);
    camPos[0] = settled[0];
    camPos[1] = settled[1];
    camPos[2] = settled[2] + xs::play::SourceUnits::kEyeHeight;
    std::printf("[demo] play mode: feet at %g %g %g\n", settled[0], settled[1], settled[2]);
    player = std::move(p);
    player->SetDynamicWorld(&app.physProps.DynamicWorld());
    return true;
  };
  if (playMode && !CreatePlayer()) flyMode = true;

  xs::demo::Console console;  // developer console (see console.hpp)
  // kill/respawn: puts the player (or the camera in fly mode) back at the
  // map's spawn point (Source rules: the Master info_player_start, else the
  // first one, else a deathmatch spot), with its angles
  auto respawnAtSpawn = [&]() {
    float feet[3] = {0, 0, 0};
    if (player) {
      player->Feet(feet);
    } else {
      feet[0] = camPos[0];
      feet[1] = camPos[1];
      feet[2] = camPos[2] - xs::play::SourceUnits::kEyeHeight;
    }
    xs::Entity spawn;
    if (xs::PickSpawnEntity(xs::ParseEntityBlock(app.world.entityBlock), spawn)) {
      if (const std::string* origin = spawn.Get("origin"))
        std::sscanf(origin->c_str(), "%f %f %f", &feet[0], &feet[1], &feet[2]);
      if (const std::string* angles = spawn.Get("angles")) {
        float p = 0, y2 = 0, r = 0;
        if (std::sscanf(angles->c_str(), "%f %f %f", &p, &y2, &r) == 3) yaw = y2;
      } else if (const std::string* angle = spawn.Get("angle")) {
        float y2 = 0;
        if (std::sscanf(angle->c_str(), "%f", &y2) == 1) yaw = y2;
      }
    }
    if (player) {
      player->Teleport(feet);
      camPos[0] = feet[0];
      camPos[1] = feet[1];
      camPos[2] = feet[2] + xs::play::SourceUnits::kEyeHeight;
    } else {
      camPos[0] = feet[0];
      camPos[1] = feet[1];
      camPos[2] = feet[2] + 22.f;
    }
    console.Print("respawned at the spawn point");
  };

  // source-style key bindings (bind <key> <command...>); executed on key press
  xs::demo::KeyBinds binds;
  // buttons pressed from the console ("+forward" typed stays down until "-forward")
  std::set<std::string> consoleButtons;
  // a button ("+forward") is down while a key bound to it is held (any part of a
  // "a; b" binding), or after the console pressed it
  auto buttonDown = [&](const char* name) {
    if (consoleButtons.count(name)) return true;
    for (const auto& [key, cmd] : binds.All()) {
      if (key < 0 || key >= 512 || !keysDown[key]) continue;
      for (const std::string& part : xs::demo::SplitCommands(cmd)) {
        std::string c2;
        std::vector<std::string> a2;
        xs::demo::ParseLine(part, c2, a2);
        if (c2 == name) return true;
      }
    }
    return false;
  };
  // the player's health (100 at spawn), the god cheat and death
  int health = 100;
  bool godMode = false;
  bool dead = false;
  double deathTime = 0.0;
  bool deathReleased = false;  // every button went up after the death (respawnable)
  float deathEye = -1.f;       // the eye height the death camera starts from
  std::function<void(float)> damagePlayer;  // set below
  // the flashlight (impulse 100) and noclip, Source style
  bool flashlightOn = false;
  xs::Vec3 noclipVel(0.f, 0.f, 0.f);
  std::function<void(bool)> setFlashlight;  // set below (prints, sound)
  // noclip: the player flies through the world from where it is; turning it
  // off leaves the player where the flight ended (with the flight's velocity),
  // nudged out of solid geometry if it ended inside it
  std::function<void(bool)> setNoclip;
  // `screenshot` captures the frame in flight: the path, empty until asked
  std::string wantShot;
  // level changes: `map <name>` and trigger_changelevel volumes request one.
  // The engine does the change in-process: the window, renderer, console,
  // cvars and settings live on; only the world data and its GPU copies are
  // redone (Source semantics).
  std::string pendingMap;
  // trigger_changelevel (facts from the Source SDK, code ours): the player
  // touching the trigger's brushes changes the level, unless the trigger has
  // NOTOUCH (spawnflag 2: only map logic fires it) or the player is in noclip;
  // a CHAPTER trigger (spawnflag 4) on a map started as a new game (not
  // reached by a transition) becomes a solid wall and never fires, so the
  // player cannot walk back into the previous chapter; with trigger_transition
  // volumes named after the landmark the player must touch one of them too
  struct Changelevel {
    std::string target;
    std::string landmark;
    int model = 0;
    int spawnflags = 0;
    bool touched = false;  // m_bTouched: fires once per map load
    xs::Vec3 mins, maxs;   // world-space bounds (for the `triggers` listing)
  };
  constexpr int kChangelevelNoTouch = 0x2, kChangelevelChapter = 0x4;
  std::string pendingLandmark;
  float pendingOffset[3] = {0, 0, 0};
  float pendingVelocity[3] = {0, 0, 0};
  bool arrivedByTransition = false;  // MapLoad_Transition vs MapLoad_NewGame
  std::vector<Changelevel> changelevels;
  std::vector<std::pair<std::string, int>> transitionVolumes;  // trigger_transition: name, model
  // trigger_hurt (Source CTriggerHurt): damage per second while touched, dealt
  // in half-second portions (HurtThink every 0.5 s), the first one on contact;
  // a negative damage heals; StartDisabled triggers do nothing
  struct HurtTrigger {
    int model = 0;
    float damage = 10.f;  // per second
    bool touching = false;
    double next = 0.0;    // the next half-second portion
  };
  std::vector<HurtTrigger> hurtTriggers;
  // item_healthcharger / item_suitcharger: a +use-held brush model, 1 health
  // or suit point per 0.1 s until its juice (sk_healthcharger/sk_suitcharger)
  // runs out. The citadel suitcharger also restores 5 health per charge.
  struct Charger {
    int prop = -1;                 // the static world model (health/suit charger)
    const void* id = nullptr;
    xs::Vec3 origin;
    xs::Vec3 angles;
    bool suit = false;
    bool citadel = false;
    float juice = 0.f, maxJuice = 1.f;
    double next = 0.0, denyAt = 0.0;
  };
  std::vector<Charger> chargers;
  // the map's entity I/O (xsource/entity_io.hpp): every entity of the map, the logic
  // classes (logic_auto, logic_relay, logic_timer, trigger_multiple/once) and the queue
  xs::io::MapLoad ioLoadKind = landmarkName.empty() ? xs::io::MapLoad::NewGame : xs::io::MapLoad::Transition;
  bool ioDebug = false;     // ent_debug 1: print the inputs and outputs of the map
  double ioClock = 0.0;     // simulation seconds since the map started
  // game_text channels and the env_fade screen overlay ("Display"/"Fade")
  struct GameTextLine {
    bool active = false;
    xs::io::GameTextParams p;
    double start = 0.0;
  };
  std::array<GameTextLine, 8> gameTexts;
  struct ScreenFade {
    bool active = false;
    xs::io::ScreenFadeParams p;
    double start = 0.0;
  } screenFade;
  bool ioPlayerValid = false;
  xs::Vec3 ioFeet;          // the player's feet this update (for the trigger volumes)
  // the HEV suit: a new game starts without it (HL2's trainstation), the
  // chapter maps put an item_suit on the start; it stays over level changes
  bool hasSuit = false;
  std::vector<xs::Vec3> suitItems;
  // HL2's item_* entities on the map (health, HEV power, ammunition): the
  // world prop and its touch effect. A map can have hundreds (item crates and
  // resupply stations are separate).
  struct WorldItemPickup {
    std::string cls;
    std::string ammo;  // ammo items
    int amount = 0;
    int prop = -1;
    const void* id = nullptr;
    xs::Vec3 pos;
    bool health = false, battery = false;
  };
  std::vector<WorldItemPickup> itemPickups;
  // the sound system (OpenAL): soundscripts, ambient_generic, footsteps
  xs::demo::GameSound gameSound;
  uint32_t menuMusic = 0;  // the main menu's gamestartup track (stops at a map)
  {
    std::string serr;
    if (!gameSound.Init(&serr)) std::printf("[sound] no OpenAL: %s\n", serr.c_str());
  }
  // env_tonemap_controller: the map's overrides of the exposure range and the
  // bloom scale, set by its inputs (usually logic_auto OnMapSpawn outputs
  // "tonemap,SetAutoExposureMax,1.5,0,-1") through the entity I/O
  static xs::demo::TonemapOverride tonemapOverride;
  // the exposure control and the bloom amount (Source's client, ResetToneMapping
  // at every level init)
  static xs::hdr::ToneMapper toneMapper;
  static xs::hdr::BloomAmount bloomAmount;
  // the game's own cvar writes (past the cheat flag, as ConVarRef::SetValue);
  // bound once the cvar table exists
  std::function<void(const std::string&, float)> setGameCvar;
  auto startMapSounds = [&]() {
    if (app.sourceMaterials) gameSound.SetFiles(&app.sourceMaterials->Files());
    gameSound.StopMusic(menuMusic);  // Source: the menu music stops when a map starts
    menuMusic = 0;
    // the soundscapes write dsp_room / dsp_volume as cvars (see soundscapes.hpp;
    // the write callback binds itself in the sound block once the cvars exist)
    if (setGameCvar) setGameCvar("dsp_room", 0.f);  // a new map: no soundscape yet
    gameSound.StartMap(app.world, xs::ParseEntityBlock(app.world.entityBlock));
  };
  // the map's entities go into the I/O world; the logic classes take them and
  // the triggers look at the player through the box test of the trigger_hurt
  static xs::io::BrushHost brushHost;
  // the game's global state (env_global): it survives a level change, as Source's
  // save file keeps it
  static xs::io::GlobalStateTable ioGlobals;
  auto BuildEntityIO = [&]() {
    app.ioWorld = std::make_unique<xs::io::EntityWorld>();
    ioClock = 0.0;
    gameTexts = {};
    screenFade = {};
    xs::io::RegisterLogicEntities(*app.ioWorld);
    app.ioWorld->SetSceneHost([&](int, const std::string& file) {
      if (!file.empty()) pendingScenes.push_back(file);
    });
    // game_text keeps one message per channel; a new Display on the same
    // channel replaces it, as Source's HUD text channel slot does
    app.ioWorld->SetGameTextHost([&](const xs::io::GameTextParams& p) {
      GameTextLine* dst = nullptr;
      for (GameTextLine& line : gameTexts)
        if (line.active && line.p.channel == p.channel) { dst = &line; break; }
      if (!dst)
        for (GameTextLine& line : gameTexts)
          if (!line.active) { dst = &line; break; }
      if (!dst) dst = &gameTexts[0];
      dst->active = true;
      dst->p = p;
      dst->start = ioClock;
    });
    app.ioWorld->SetScreenFadeHost([&](const xs::io::ScreenFadeParams& p) {
      screenFade.active = true;
      screenFade.p = p;
      screenFade.start = ioClock;
    });
    app.ioWorld->SetGlobals(&ioGlobals);
    xs::io::RegisterAreaPortalEntities(*app.ioWorld, &app.areaPortals);
    // the brush entities ask the game for their model's bounds, its sounds and
    // where the player stands (the rotating doors open away from him)
    brushHost.modelBounds = [&](int model, xs::Vec3& mn, xs::Vec3& mx) {
      if (model <= 0 || (size_t)model >= app.world.models.size()) return false;
      mn = app.world.models[(size_t)model].mins;
      mx = app.world.models[(size_t)model].maxs;
      return true;
    };
    brushHost.emitSound = [&](int, const std::string& snd, const xs::Vec3& at) { gameSound.Emit(snd, at, 1.f); };
    brushHost.playerFeet = [&](xs::Vec3& feet) {
      if (!ioPlayerValid) return false;
      feet = ioFeet;
      return true;
    };
    app.areaPortals.SetModelBounds(brushHost.modelBounds);  // after the host's lambdas are set
    xs::io::RegisterBrushEntities(*app.ioWorld, &brushHost);
    app.ioWorld->SetLog([&](const std::string& line) {
      if (!ioDebug) return;
      std::printf("[io] %s\n", line.c_str());
      console.Print(line);
    });
    app.ioWorld->SetLogOutputs(ioDebug);
    app.ioWorld->SetMapLoad(ioLoadKind);
    app.ioWorld->SetNow(0.0);
    app.ioWorld->SpawnPlayer();
    tonemapOverride = xs::demo::TonemapOverride{};
    toneMapper.Reset(1.f);
    xs::demo::RegisterTonemapController(*app.ioWorld, &tonemapOverride, [&](const std::string& name, float v) {
      if (setGameCvar) setGameCvar(name, v);
    });
    app.ioWorld->SetPlayerTouch([&](int model) {
      if (!ioPlayerValid || model <= 0 || (size_t)model >= app.world.models.size()) return false;
      const xs::Vec3 off = app.world.modelOffset[(size_t)model];
      return xs::BoxTouchesModel(app.world, model, ioFeet - off, xs::Vec3(-16, -16, 0), xs::Vec3(16, 16, 72));
    });
    // filter_activator_mass_greater: the mass of the prop of that name (kg); the
    // player and entities without a body have none
    app.ioWorld->SetEntityMass([&](int id) -> float {
      const xs::io::Entity* e = app.ioWorld->Get(id);
      return e ? (float)app.physProps.MassByName(e->Name()) : 0.f;
    });
    const std::vector<xs::Entity> ents = xs::ParseEntityBlock(app.world.entityBlock);
    // the entities a point_template turns into templates never spawn in Source
    // (mapentities.cpp removes them before the spawn list is activated): tell
    // the world their names so a prop or a brush body is not made for them
    {
      std::set<std::string> templateNames;
      for (const xs::Entity& e : ents) {
        const std::string* cls = e.GetClassname();
        if (!cls || *cls != "point_template") continue;
        const std::string* flagsText = e.Get("spawnflags");
        const int flags = flagsText ? std::atoi(flagsText->c_str()) : 0;
        if (flags & 1) continue;  // SF_POINTTEMPLATE_DONTREMOVETEMPLATEENTITIES
        for (int i = 1; i <= 16; i++) {
          char key[16];
          std::snprintf(key, sizeof key, "Template%02d", i);
          if (const std::string* n = e.Get(key))
            if (!n->empty()) templateNames.insert(*n);
        }
      }
      app.ioWorld->SetTemplateEntityNames(std::move(templateNames));
    }
    int withLogic = 0;
    for (const xs::Entity& e : ents) {
      const std::string* cls = e.GetClassname();
      if (!cls) continue;
      std::vector<std::pair<std::string, std::string>> keys;
      keys.reserve(e.pairs.size());
      for (const xs::EntityKVPair& kv : e.pairs) keys.emplace_back(kv.key, kv.value);
      if (app.ioWorld->HasClass(*cls)) withLogic++;
      app.ioWorld->Spawn(*cls, keys);
    }
    app.ioWorld->PostSpawnAll();
    app.ioWorld->ActivateAll();
    app.areaPortals.ResolveWindows(*app.ioWorld);
    std::printf("[demo] areaportal windows: %d entities, %d target brushes resolved\n",
                app.areaPortals.WindowCount(), app.areaPortals.ResolvedWindowCount());
    // the render target cameras (point_camera) and their monitors
    // (func_monitor): the screen's material names _rt_camera and the monitor
    // entity's "target" names the camera that feeds it (CMonitorScreen).
    // Everything until here may have removed entities; scan what is left.
    app.rtCameras.clear();
    for (size_t id = 0; id < app.ioWorld->Count(); id++) {
      const auto* e = app.ioWorld->Get((int)id);
      if (!e || e->Removed() || e->ClassName() != "point_camera") continue;
      DemoApp::RtCameraView c;
      c.name = e->Name();
      c.pos = xs::demo::detail::ParseColour(e->Key("origin"));
      const xs::Vec3 a = xs::demo::detail::ParseColour(e->Key("angles", "0 0 0"));
      c.fwd = xs::io::AngleForward(a);
      // the view's up (CBaseEntity's parented axes; vertical views shift the
      // reference axis like the flashlight does)
      xs::Vec3 r = c.fwd.Cross(std::fabs(c.fwd.z) < 0.99f ? xs::Vec3(0, 0, 1) : xs::Vec3(1, 0, 0));
      r = r * (1.f / std::max(1e-5f, r.Length()));
      c.up = r.Cross(c.fwd) * (1.f / std::max(1e-5f, r.Cross(c.fwd).Length()));
      c.fov = e->KeyFloat("FOV", 90.f);
      if (c.fov <= 0.f || c.fov >= 180.f) c.fov = 90.f;
      c.resolution = e->KeyInt("resolution", 256);
      app.rtCameras.push_back(c);
      std::printf("[demo] point_camera '%s': res %d fov %.0f\n", c.name.c_str(), c.resolution, c.fov);
    }
    if (!app.rtCameras.empty()) {
      int monitors = 0;
      for (size_t id = 0; id < app.ioWorld->Count(); id++) {
        const auto* e = app.ioWorld->Get((int)id);
        if (!e || e->Removed() || e->ClassName() != "func_monitor") continue;
        const std::string target = e->Key("target");
        bool found = false;
        for (const DemoApp::RtCameraView& c : app.rtCameras) found |= c.name == target;
        monitors += found ? 1 : 0;
        if (!found) std::printf("[demo] func_monitor '%s': no point_camera '%s'\n", e->Name().c_str(), target.c_str());
      }
      std::printf("[demo] %zu camera feeds, %d func_monitor screens\n", app.rtCameras.size(), monitors);
    }
    std::printf("[demo] entity I/O: %zu entities, %d with logic\n", ents.size(), withLogic);
  };
  // the brush entities' poses into the collision world (MOVETYPE_PUSH): the
  // traces take the model at its origin; one that turned from its spawn angles
  // stops blocking (the traces know no rotation); a player standing on a moving
  // one or caught by it is carried along (SV_PushMove's push, translation only)
  auto SyncBrushEntities = [&](xs::play::SourcePlayer* who) {
    if (!app.ioWorld) return;
    for (size_t id = 0; id < app.ioWorld->Count(); id++) {
      auto* be = dynamic_cast<xs::io::BrushEntity*>(app.ioWorld->Get((int)id));
      if (!be) continue;
      const int mi = be->Model();
      if (mi <= 0 || (size_t)mi >= app.world.models.size() || (size_t)mi >= app.world.modelOffset.size()) continue;
      const xs::Vec3 o = be->Origin(), a = be->Angles(), sa = be->SpawnAngles();
      const bool turned = std::fabs(a.x - sa.x) + std::fabs(a.y - sa.y) + std::fabs(a.z - sa.z) > 0.5f;
      const xs::Vec3 old = app.world.modelOffset[(size_t)mi];
      const xs::Vec3 d = o - old;
      if (who && app.world.modelSolid[(size_t)mi] && d.Length() > 1e-4f) {
        float f[3];
        who->SimFeet(f);
        const xs::Vec3 feet(f[0], f[1], f[2]);
        const xs::Vec3 mins(-16.f, -16.f, 0.f), maxs(16.f, 16.f, who->IsDucked() ? 36.f : 72.f);
        const bool standing = xs::BoxTouchesModel(app.world, mi, feet - xs::Vec3(0.f, 0.f, 1.f) - old, mins, maxs);
        const bool caught = xs::BoxTouchesModel(app.world, mi, feet - o, mins, maxs);
        if (standing || caught) who->Push(d);
      }
      app.world.modelOffset[(size_t)mi] = o;
      app.world.modelSolid[(size_t)mi] = be->IsSolid() && !turned ? 1 : 0;
    }
  };
  // +use on a brush entity (CBasePlayer::FindUseEntity, PLAYER_USE_RADIUS 80):
  // the nearest usable one the view ray meets; false when none takes the use
  auto UseBrushEntity = [&](const xs::Vec3& eye, const xs::Vec3& dir) {
    if (!app.ioWorld) return false;
    xs::io::BrushEntity* best = nullptr;
    float bestT = 80.f;
    for (size_t id = 0; id < app.ioWorld->Count(); id++) {
      auto* be = dynamic_cast<xs::io::BrushEntity*>(app.ioWorld->Get((int)id));
      if (!be || be->Removed()) continue;
      const int mi = be->Model();
      if (mi <= 0 || (size_t)mi >= app.world.models.size()) continue;
      const xs::Vec3 lo = app.world.models[(size_t)mi].mins + be->Origin(),
                     hi = app.world.models[(size_t)mi].maxs + be->Origin();
      // the ray against the box (slabs)
      float t0 = 0.f, t1 = bestT;
      const float o3[3] = {eye.x, eye.y, eye.z}, d3[3] = {dir.x, dir.y, dir.z};
      const float l3[3] = {lo.x, lo.y, lo.z}, h3[3] = {hi.x, hi.y, hi.z};
      bool hit = true;
      for (int k = 0; k < 3 && hit; k++) {
        if (std::fabs(d3[k]) < 1e-6f) {
          hit = o3[k] >= l3[k] && o3[k] <= h3[k];
          continue;
        }
        float a = (l3[k] - o3[k]) / d3[k], b = (h3[k] - o3[k]) / d3[k];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        hit = t0 <= t1;
      }
      if (hit && t0 < bestT) {
        bestT = t0;
        best = be;
      }
    }
    return best && best->PlayerUse(app.ioWorld->PlayerId());
  };
  auto ScanChangelevels = [&]() {
    BuildEntityIO();
    changelevels.clear();
    transitionVolumes.clear();
    hurtTriggers.clear();
    chargers.clear();
    suitItems.clear();
    weaponPickups.clear();
    itemPickups.clear();
    weaponPickupsSpawned = false;  // a new map: spawn its weapon/item entities again
    mapNpcsSpawned = false;
    navReady = false;              // the old navigation mesh belongs to the old map
    navMesh = xs::nav::Mesh{};
    int chapterWalls = 0;
    for (const xs::Entity& e : xs::ParseEntityBlock(app.world.entityBlock)) {
      const std::string* cls = e.GetClassname();
      if (cls && *cls == "item_suit")
        if (const std::string* o = e.Get("origin")) {
          xs::Vec3 v;
          if (std::sscanf(o->c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3) suitItems.push_back(v);
        }
      if (cls && (*cls == "item_healthcharger" || *cls == "item_suitcharger")) {
        Charger c;
        c.suit = *cls == "item_suitcharger";
        const std::string* sf = e.Get("spawnflags");
        const int flags = sf ? std::atoi(sf->c_str()) : 0;
        c.citadel = (flags & 0x2000) != 0;
        c.maxJuice = c.juice = xs::demo::GameSkill().Get(c.suit ? "sk_suitcharger" : "sk_healthcharger",
                                                         c.suit ? 75.f : 50.f);
        if (c.suit && c.citadel)
          c.maxJuice = c.juice = xs::demo::GameSkill().Get("sk_suitcharger_citadel", 500.f);
        if (const std::string* o = e.Get("origin")) {
          if (std::sscanf(o->c_str(), "%f %f %f", &c.origin.x, &c.origin.y, &c.origin.z) != 3) continue;
        } else {
          continue;
        }
        if (const std::string* a = e.Get("angles"))
          std::sscanf(a->c_str(), "%f %f %f", &c.angles.x, &c.angles.y, &c.angles.z);
        chargers.push_back(c);
        if (std::getenv("XS_WPNDIAG"))
          std::printf("[charger] %s at %.0f %.0f %.0f juice %.0f%s\n", cls->c_str(),
                      c.origin.x, c.origin.y, c.origin.z, c.juice, c.citadel ? " (citadel)" : "");
        continue;
      }
      const std::string* mdl = e.Get("model");
      if (!cls || !mdl || mdl->size() < 2 || (*mdl)[0] != '*') continue;
      const int idx = std::atoi(mdl->c_str() + 1);
      if (idx <= 0 || (size_t)idx >= app.world.models.size()) continue;
      if (*cls == "trigger_hurt") {
        const std::string* dis = e.Get("StartDisabled");
        if (dis && std::atoi(dis->c_str()) != 0) continue;
        HurtTrigger h;
        h.model = idx;
        if (const std::string* d = e.Get("damage")) h.damage = (float)std::atof(d->c_str());
        hurtTriggers.push_back(h);
        continue;
      }
      if (*cls == "trigger_transition") {
        const std::string* name = e.Get("targetname");
        if (name) transitionVolumes.push_back({*name, idx});
        continue;
      }
      const std::string* target = e.Get("map");
      if (*cls != "trigger_changelevel" || !target || target->empty()) continue;
      const xs::BspModel& bm = app.world.models[(size_t)idx];
      const xs::Vec3 off = app.world.modelOffset[(size_t)idx];
      const std::string* lm = e.Get("landmark");
      const std::string* sf = e.Get("spawnflags");
      Changelevel c;
      c.target = *target;
      c.landmark = lm ? *lm : std::string();
      c.model = idx;
      c.spawnflags = sf ? std::atoi(sf->c_str()) : 0;
      c.mins = bm.mins + off;
      c.maxs = bm.maxs + off;
      if ((c.spawnflags & kChangelevelChapter) && !arrivedByTransition) {
        app.world.modelSolid[(size_t)idx] = 1;  // VPhysicsInitStatic, solid, no touch
        chapterWalls++;
      }
      changelevels.push_back(std::move(c));
    }
    if (!changelevels.empty())
      std::printf("[demo] %zu changelevel triggers (%d chapter walls)\n", changelevels.size(),
                  chapterWalls);
    startMapSounds();
  };
  if (!menuOnly) {
    ScanChangelevels();
    app.BuildPhysProps();
  }

  auto changeLevelWith = [&](const std::string& name, const std::vector<std::string>& extra) {
    namespace fs = std::filesystem;
    const fs::path next = fs::path(mapPath).parent_path() / (name + ".bsp");
    if (!fs::exists(next)) {
      console.Print("map not found: " + next.string());
      std::printf("[demo] map not found: %s\n", next.string().c_str());
      return;
    }
    std::vector<std::string> a = {exePath.string(), next.string()};
    if (!gameDir.empty()) { a.push_back("--game"); a.push_back(gameDir); }
    if (playMode) a.push_back("--play");
    a.push_back("--width");
    a.push_back(std::to_string(winW));
    a.push_back("--height");
    a.push_back(std::to_string(winH));
    if (!fontFile.empty()) { a.push_back("--font"); a.push_back(fontFile); }
    {
      char view[64];
      std::snprintf(view, sizeof view, "%.4f,%.4f", yaw, pitch);
      a.push_back("--view");
      a.push_back(view);
    }
    if (!pendingLandmark.empty()) {
      char off[96];
      std::snprintf(off, sizeof off, "%.3f,%.3f,%.3f", pendingOffset[0], pendingOffset[1],
                    pendingOffset[2]);
      a.push_back("--landmark");
      a.push_back(pendingLandmark);
      a.push_back("--landmark-offset");
      a.push_back(off);
    }
    // the renderer API and the selected language go on to the next map
    a.push_back("--api");
    a.push_back(apiName);
    if (!languageName.empty()) { a.push_back("-language"); a.push_back(languageName); }
    a.insert(a.end(), extra.begin(), extra.end());
    std::vector<char*> av;
    for (std::string& x : a) av.push_back(x.data());
    av.push_back(nullptr);
    std::printf("[demo] changing level to %s\n", next.string().c_str());
    std::fflush(stdout);
    xs::platform::ShutdownWindow();
    ExecSelf(exePath.string().c_str(), av.data());
    std::printf("[demo] cannot start the next level\n");
  };
  // in-process level change (See above). Only the renderer-API change still
  // restarts the process: the window and the context must be remade.
  auto SwitchToMap = [&](const std::string& name, const std::string& landmark,
                         const float offset[3], bool goPlay) -> bool {
    // a level change with a landmark is a transition; without one, the map is a new one
    ioLoadKind = landmark.empty() ? xs::io::MapLoad::NewGame : xs::io::MapLoad::Transition;
    namespace fs = std::filesystem;
    const fs::path next = fs::path(mapPath).parent_path() / (name + ".bsp");
    if (!fs::exists(next)) {
      console.Print("map not found: " + next.string());
      return false;
    }
    console.Print("changing level to " + name);
    // the Source loading screen: a black frame with "Loading..." in the middle
    // (no map names), presented at once; it stays on the screen while the
    // world and its GPU copies rebuild below
    if (text.PixelSize() > 0) {
      const std::string s = "Loading...";
      renderer->BeginFrame(0.f, 0.f, 0.f);
      renderer->ClearDepth();
      text.Add(s, (float)winW * 0.5f - text.Width(s) * 0.5f,
               (float)winH * 0.5f - text.LineHeight() * 0.5f, 0.75f, 0.75f, 0.75f);
      text.Flush(winW, winH);
      renderer->EndFrame();
      xs::platform::SwapBuffers();
    }
    app.DestroyGpu();
    // the weapons' models keep their texture handles of the old map (the
    // hands and the held weapon turned into the checker): they load again
    // with the new map's textures when next drawn
    viewModel.Clear(renderer.get());
    npcAgents.clear();
    npcSquads.clear();
    npcFaces.clear();
    changelevels.clear();
    player.reset();
    arrivedByTransition = !landmark.empty() && offset;
    inBackgroundLevel = false;  // a real level replaces the background one
    // the health travels with the player across a transition; death restarts fresh
    if (dead || !arrivedByTransition) {
      health = 100;
      dead = false;
    }
    if (!LoadMapData(next.string(), false)) {
      console.Print("map failed to load: " + next.string());
      return false;
    }
    mapPath = next.string();
    ScanChangelevels();
    app.ParseSkyCamera();
    app.ParseSkyName();
    app.BuildLightmaps(renderer.get());
    app.BuildMeshes();
    app.BuildStaticProps();
    app.AddPropCollision();
    app.BuildPhysProps();
    app.BuildSkyBox();
    // the entry point on the new map, settled before the player exists: the
    // player's landmark offset (Source keeps the offset between the old
    // landmark and the player), else the new map's spawn point with its yaw
    bool hasEntry = false;
    float entry[3] = {0.f, 0.f, 0.f};
    if (!landmark.empty() && offset) {
      float lm[3];
      if (findEntityOrigin("info_landmark", landmark, lm)) {
        entry[0] = lm[0] + offset[0];
        entry[1] = lm[1] + offset[1];
        entry[2] = lm[2] + offset[2];
        hasEntry = true;
      } else {
        console.Print("landmark not found: " + landmark + " (spawn point)");
      }
    }
    if (!hasEntry) {
      // Source rules: the Master info_player_start, else the first one, else
      // a deathmatch spot, with its yaw
      xs::Entity spawn;
      if (xs::PickSpawnEntity(xs::ParseEntityBlock(app.world.entityBlock), spawn)) {
        if (const std::string* origin = spawn.Get("origin"))
          std::sscanf(origin->c_str(), "%f %f %f", &entry[0], &entry[1], &entry[2]);
        if (const std::string* angles = spawn.Get("angles")) {
          float p = 0, y2 = 0, r = 0;
          if (std::sscanf(angles->c_str(), "%f %f %f", &p, &y2, &r) == 3) yaw = y2;
        } else if (const std::string* angle = spawn.Get("angle")) {
          float y2 = 0;
          if (std::sscanf(angle->c_str(), "%f", &y2) == 1) yaw = y2;
        }
        hasEntry = true;
      }
      if (!hasEntry) {
        console.Print("no spawn point on " + name + " (origin stays)");
        entry[0] = camPos[0];
        entry[1] = camPos[1];
        entry[2] = camPos[2] - xs::play::SourceUnits::kEyeHeight;
      }
    }
    camPos[0] = entry[0];
    camPos[1] = entry[1];
    if (goPlay) {
      // the walking player at the final entry point (Init settles on the floor)
      flyMode = false;
      camPos[2] = entry[2] + xs::play::SourceUnits::kEyeHeight;
      if (!CreatePlayer()) flyMode = true;
      else if (arrivedByTransition) player->SetVelocity(pendingVelocity);
    } else {
      camPos[2] = entry[2] + 22.f;  // camera height in fly mode
    }
    std::printf("[demo] map loaded in-process: %s\n", name.c_str());
    return true;
  };
  // a plain level change (no extra arguments)
  auto changeLevel = [&](const std::string& name) {
    return SwitchToMap(name, pendingLandmark,
                       pendingLandmark.empty() ? nullptr : pendingOffset, playMode);
  };

  bool running = true;
  // developer console and its commands (see console.hpp)
  // console variables (cvars.hpp): read every frame, so a change applies at once
  xs::demo::CVars cvars;
  setGameCvar = [&](const std::string& name, float v) { cvars.SetClamped(name, v); };
  using xs::demo::kCvarArchive;
  using xs::demo::kCvarCheat;
  cvars.Register("sv_cheats", "0", "Allow cheats on server", xs::demo::kCvarNotify);
  // the movement variables of noclip (movevars_shared.cpp defaults) and the
  // client's move speeds (cl_forwardspeed etc., HL2 values)
  cvars.Register("r_flashlightfov", "45", "flashlight cone in degrees");
  cvars.Register("r_flashlightfar", "750", "flashlight reach");
  cvars.Register("r_flashlightlinear", "100", "flashlight linear attenuation");
  cvars.Register("r_flashlightoffsety", "-20", "flashlight offset along the view's up", kCvarCheat);
  cvars.Register("r_flashlightnear", "4", "flashlight shadow near plane", kCvarCheat);
  cvars.Register("r_flashlightdepthtexture", xs::build::kLegacy ? "0" : "1", "the flashlight casts shadows", kCvarArchive);
  cvars.Register("r_flashlightdepthres", "1024", "the flashlight shadow map size", kCvarArchive);
  cvars.Register("sv_noclipspeed", "5", "noclip speed multiplier", kCvarArchive | xs::demo::kCvarNotify);
  cvars.Register("sv_noclipaccelerate", "5", "noclip acceleration", kCvarArchive | xs::demo::kCvarNotify);
  cvars.Register("sv_maxspeed", "320", "maximum player speed", xs::demo::kCvarNotify);
  cvars.Register("sv_friction", "4", "World friction.", xs::demo::kCvarNotify);
  cvars.Register("cl_forwardspeed", "450", "forward move speed", kCvarArchive);
  cvars.Register("cl_sidespeed", "450", "side move speed", kCvarArchive);
  cvars.Register("cl_upspeed", "320", "up move speed (+moveup/+movedown)", kCvarArchive);
  cvars.Register("sv_gravity", "600", "World gravity.", xs::demo::kCvarNotify);
  cvars.Register("cl_righthand", "1", "Use right-handed view models.", kCvarArchive);
  cvars.Register("sensitivity", "1", "mouse look speed multiplier", kCvarArchive);
  cvars.SetRange("sensitivity", 0.1f, 5.f);
  // fov_desired: Source's horizontal field of view at 4:3 (wider screens see
  // more at the sides: ScaleFOVByWidthRatio keeps the vertical angle)
  cvars.Register("fov_desired", "75", "Sets the base field-of-view.", kCvarArchive);
  cvars.SetRange("fov_desired", 75.f, 90.f);
  // the advanced keyboard options: the quick weapon switch and the developer console key
  cvars.Register("viewmodel_fov", "54", "the field of view the weapon in the hands is drawn with", kCvarCheat);
  cvars.SetRange("viewmodel_fov", 0.f, 179.f);
  cvars.Register("hud_fastswitch", "0", "weapon selection: 1 switches at once, 0 the bucket panel (LMB takes it)",
                 kCvarArchive);
  cvars.SetRange("hud_fastswitch", 0.f, 1.f);
  cvars.Register("con_enable", "1", "1: the developer console opens with its key", kCvarArchive);
  cvars.SetRange("con_enable", 0.f, 1.f);
  cvars.Register("soundscape_fadetime", "3.0", "time to crossfade sound effects between soundscapes", 0);
  cvars.Register("cl_showfps", "0", "show the frame rate and the movement mode", kCvarArchive);
  cvars.Register("r_drawstaticprops", "1", "draw the map's static props (0: hide them)");
  cvars.Register("npc_draw_distance", "4000", "draw map NPCs within this distance (0: no limit)", kCvarArchive);
  cvars.SetRange("npc_draw_distance", 0.f, 20000.f);
  cvars.Register("npc_ai_hz", "20", "NPC thinks per second (sight, schedules, weapon state)", kCvarArchive);
  cvars.SetRange("npc_ai_hz", 1.f, 66.f);
  // Build 0023: the multithreaded mode. 1 (default): a worker pool runs the
  // CPU jobs (texture decode at the map load, the visibility and culling
  // pre-passes); 0: everything runs on the main thread, bit-identical output.
  cvars.Register("xsource_mcore", threadsOverride > 0 ? std::to_string(threadsOverride) : "1",
                 "multithreaded render/engine: 0 off, 1 all cores, N = N workers (-threads N)", kCvarArchive);
  cvars.SetRange("xsource_mcore", 0.f, 31.f);
  cvars.Register("m_invert", "0", "invert the vertical mouse look", kCvarArchive);
  // the cvars of the game's options pages (GameUI binds its controls to them)
  cvars.Register("m_filter", "0", "Mouse filtering (set this to 1 to average the mouse over 2 frames)", kCvarArchive);
  cvars.Register("m_rawinput", "0", "Use Raw Input for mouse input.", kCvarArchive);
  cvars.Register("m_customaccel_exponent", "1.05", "Mouse acceleration exponent", kCvarArchive);
  cvars.Register("hud_quickinfo", "1", "Show the quick info around the crosshair", kCvarArchive);
  cvars.Register("crosshair", "1", "Draw the crosshair (CHudCrosshair and the quick info)", kCvarArchive);
  cvars.Register("snd_musicvolume", "1.0", "Music volume", kCvarArchive);
  cvars.Register("snd_mute_losefocus", "1", "Mute sound when the window loses focus", kCvarArchive);
  cvars.Alias("default_fov", "fov_desired");  // GoldSrc name
  cvars.Alias("fov", "fov_desired");
  cvars.Alias("gravity", "sv_gravity");   // GoldSrc name
  cvars.Alias("sensitivity_mouse", "sensitivity");
  auto showFps = [&]() { return cvars.Int("cl_showfps") != 0; };
  // renderer API: a restart with the new API applies it (see the video page)
  cvars.Register("r_api", apiName,
                 "renderer API: opengl (GL/GLES/WebGL) or vulkan; "
                 "r_api_auto 0 keeps this manual choice",
                 kCvarArchive);
  cvars.Register("r_api_auto", autoApi ? "1" : "0",
                 "1: Vulkan on a Vulkan 1.1+ machine, OpenGL otherwise; "
                 "0: use the r_api saved by the video settings",
                 kCvarArchive);
  cvars.Register("cl_language", languageName, "the game's language (Source short name)", kCvarArchive);
  cvars.Register("cc_subtitles", "1",
                 "show dialogue, sound-effect and player-action captions (Source's all-subtitles mode)",
                 kCvarArchive);
  cvars.Register("cc_captiontrace", "0", "log the selected close-caption tokens");
  // the APIs this build and this machine can create; another choice is refused
  auto rendererAvailable = [vulkanUsable](const std::string& name) {
    if (name == "opengl") return xs::build::kHasGl;
    if (name == "vulkan") return vulkanUsable;  // built in and Vulkan 1.1+ present
    return false;
  };
  // video: the window mode, size and vertical sync (applied by applyVideo)
  cvars.Register("r_fullscreen", "0", "desktop fullscreen (1) or the windowed size (0)", kCvarArchive);
  cvars.Register("r_width", std::to_string(winW), "windowed width in pixels", kCvarArchive);
  cvars.SetRange("r_width", 640.f, 7680.f);
  cvars.Register("r_height", std::to_string(winH), "windowed height in pixels", kCvarArchive);
  cvars.SetRange("r_height", 480.f, 4320.f);
  cvars.Register("r_vsync", "1", "wait for the screen refresh before showing a frame", kCvarArchive);
  cvars.Register("fps_max", "0", "frame rate limit, 0 for unlimited", kCvarArchive);
  cvars.SetRange("fps_max", 0.f, 1000.f);
  // audio: the master volume and mute (the mixer reads them every frame)
  cvars.Register("snd_volume", "100", "master volume in percent", kCvarArchive);
  cvars.SetRange("snd_volume", 0.f, 100.f);
  cvars.Register("snd_mute", "0", "silence all sound", kCvarArchive);
  // the gain variables (engine/sound_shared.cpp: all FCVAR_CHEAT) and the
  // obscured-gain trace step; the demo pushes them into the engine per frame
  cvars.Register("snd_refdb", "60", "the reference dB level at the reference distance", kCvarCheat);
  cvars.Register("snd_refdist", "36", "the distance snd_refdb is measured at", kCvarCheat);
  cvars.Register("snd_foliage_db_loss", "4", "extra dB of loss per 1200 units", kCvarCheat);
  cvars.Register("snd_gain", "1", "the base gain of every sound", kCvarCheat);
  cvars.Register("snd_gain_max", "1", "the compressed gain is scaled by it", kCvarCheat);
  cvars.Register("snd_gain_min", "0.01", "a gain below it fades the sound out", kCvarCheat);
  cvars.Register("snd_obscured_gain_db", "-2.70", "dB of loss per hidden obscuring trace point", kCvarCheat);
  // the room DSP (the soundscapes write dsp_room / dsp_volume through the
  // game's cvar writes, the rest are cheats; the preset carries its own mix)
  cvars.Register("dsp_room", "0", "the room DSP preset (0: none, the soundscapes set it)", kCvarCheat);
  cvars.Register("dsp_volume", "1.0", "the room DSP's wet volume", kCvarArchive);
  cvars.Register("dsp_off", "0", "1: the room DSP is off", kCvarCheat);
  cvars.Register("dsp_dist_min", "0", "the wet mix range starts at this distance", kCvarCheat);
  cvars.Register("dsp_dist_max", "1440", "the wet mix range ends at this distance", kCvarCheat);
  cvars.Register("dsp_mix_min", "0", "the preset's mix at dsp_dist_min", kCvarCheat);
  cvars.Register("dsp_mix_max", "1", "the preset's mix at dsp_dist_max", kCvarCheat);
  cvars.Register("dsp_db_min", "0", "sounds quieter than this dB drop the wet mix", kCvarCheat);
  cvars.Register("dsp_db_mixdrop", "0", "the wet mix drop below dsp_db_min", kCvarCheat);
  // the batch of the Source debugging and gameplay variables
  cvars.Register("host_timescale", "1", "scale of the simulation time (0.1 slow motion, 2 fast)", kCvarCheat);
  cvars.SetRange("host_timescale", 0.1f, 10.f);
  cvars.Register("cl_showpos", "0", "draw the position, angles and speed of the player (1), also velocity (2)");
  cvars.Register("cam_idealdist", "64", "thirdperson: camera distance behind the player, units", kCvarCheat);
  cvars.SetRange("cam_idealdist", 0.f, 1000.f);
  cvars.Register("mat_wireframe", "0", "draw the world as wireframe (1)", kCvarCheat);
  // the video settings of Source's advanced dialog (COptionsSubVideoAdvancedDlg)
  cvars.Register("mat_picmip", "0", "texture detail: top mip levels skipped (-1..2)", kCvarArchive);
  cvars.SetRange("mat_picmip", -10.f, 4.f);
  cvars.Register("mat_trilinear", "0", "trilinear texture filtering", kCvarArchive);
  cvars.Register("mat_forceaniso", "1", "anisotropic filtering level (1: off, 2..16)", kCvarArchive);
  cvars.SetRange("mat_forceaniso", 1.f, 16.f);
  cvars.Register("mat_antialias", "0", "multisample antialiasing samples (not drawn yet)", kCvarArchive);
  cvars.Register("mat_aaquality", "0", "antialiasing quality level", kCvarArchive);
  // temporal AA: camera-only reprojection, 3x3 history clamp (no motion vectors)
  cvars.Register("r_taa", "0", "temporal antialiasing (camera reprojection + history)", kCvarArchive);
  // History weight: temporal AA is mostly the accumulated history (0.9), not
  // the fresh jittered frame. A low value (the old 0.1) leaves the subpixel
  // jitter visible as a per-frame shake.
  cvars.Register("r_taa_blend", "0.9", "TAA history weight (0.5..0.98)", kCvarArchive);
  cvars.SetRange("r_taa_blend", 0.5f, 0.98f);
  cvars.Register("r_taa_clamp", "1.0", "TAA neighbourhood clamp expansion", kCvarArchive);
  cvars.SetRange("r_taa_clamp", 0.5f, 4.f);
  cvars.Register("r_rootlod", "0", "model detail: the root LOD (not used yet)", kCvarArchive);
  cvars.SetRange("r_rootlod", 0.f, 2.f);
  cvars.Register("r_shadowrendertotexture", xs::build::kLegacy ? "0" : "1", "1: render-to-texture shadows, 0: blobby shadows", kCvarArchive);
  cvars.Register("r_shadows", "1", "the props' shadows", 0);
  cvars.Register("r_shadowmaxrendered", "32", "the most render-to-texture shadows drawn", 0);
  cvars.Register("r_waterforceexpensive", "0", "water reflections (not drawn yet)", kCvarArchive);
  cvars.Register("r_waterforcereflectentities", "0", "water reflects entities (not drawn yet)", kCvarArchive);
  cvars.Register("mat_reducefillrate", "0", "low shader detail (not used yet)", kCvarArchive);
  cvars.Register("mat_queue_mode", "-1", "multicore rendering: -1 default, 0 single thread", kCvarArchive);
  cvars.SetRange("mat_queue_mode", -2.f, 2.f);
  cvars.Register("mat_hdr_level", xs::build::kLegacy ? "0" : "2", "0: LDR, 1: LDR with bloom, 2: full HDR (a map load applies the lighting)",
                 kCvarArchive);
  cvars.SetRange("mat_hdr_level", 0.f, 2.f);
  cvars.Register("mat_bloomscale", "1", "the bloom's strength (env_tonemap_controller SetBloomScale overrides it)", 0);
  // Source's bloom and exposure controls (viewpostprocess.cpp, downsample_nohdr.cpp,
  // cmatrendercontext.cpp: the same names, defaults and cheat flags)
  cvars.Register("vprof_print", "0", "1: print the frame budget (ms per phase) every 2 seconds", 0);
  cvars.Register("r_novis", "0", "1: the PVS is ignored, every leaf in the frustum is drawn", kCvarCheat);
  cvars.Register("r_lockpvs", "0", "1: the PVS of the current view cluster is kept (debug)", kCvarCheat);
  // the sky gates (Source's cvars; the pass itself is gated by the leaves'
  // LEAF_FLAGS_SKY/SKY2D per CViewRender's ComputeSkyboxVisibility)
  cvars.Register("r_3dsky", "1", "draw the 3D skybox (2: force it where the flags say 2D only)", kCvarArchive);
  cvars.Register("r_skybox", "1", "draw the 2D sky cube (suppressed when the 3D sky drew)", kCvarArchive);
  cvars.Register("r_areaportals", "1", "cull the leaves of areas behind closed areaportals", kCvarArchive);
  cvars.Register("r_windowfade", "1", "the func_areaportalwindow brush fades with distance", kCvarArchive);
  cvars.Register("r_proppush", "1", "dynamic props are solid to the player and pushed by him", kCvarArchive);
  cvars.Register("r_fog", "1", "the env_fog_controller's range fog (world and props)", kCvarArchive);
  cvars.Register("r_fogstart", "-1", "override the fog's start distance (-1: from the map)", kCvarArchive);
  cvars.Register("r_fogend", "-1", "override the fog's end distance (-1: from the map)", kCvarArchive);
  cvars.Register("r_fogcolor", "", "override the fog colour (three 0..1 numbers)", kCvarArchive);
  cvars.Register("mat_bloomamount_rate", "0.05", "the share of the gap the bloom amount closes per frame", kCvarCheat);
  cvars.Register("mat_non_hdr_bloom_scalefactor", "0.3", "the bloom scale without HDR (mat_hdr_level 1)", 0);
  cvars.Register("mat_bloom_scalefactor_scalar", "1.0", "a scale on the bloom amount", 0);
  cvars.Register("mat_disable_bloom", "0", "no bloom", 0);
  cvars.Register("mat_force_bloom", "0", "bloom even on a map without HDR lighting", kCvarCheat);
  cvars.Register("r_bloomtintr", "0.3", "the bloom downsample's luminance weight (red)", 0);
  cvars.Register("r_bloomtintg", "0.59", "the bloom downsample's luminance weight (green)", 0);
  cvars.Register("r_bloomtintb", "0.11", "the bloom downsample's luminance weight (blue)", 0);
  cvars.Register("r_bloomtintexponent", "2.2", "the bloom downsample's colour exponent", 0);
  cvars.Register("mat_tonemap_algorithm", "1", "0 = Original Algorithm 1 = New Algorithm", kCvarCheat);
  cvars.Register("mat_tonemap_percent_target", "60.0", "the brightness the brightest pixels are brought to (%)", kCvarCheat);
  cvars.Register("mat_tonemap_percent_bright_pixels", "2.0", "the share of the brightest pixels metered (%)", kCvarCheat);
  cvars.Register("mat_tonemap_min_avglum", "3.0", "the lowest median brightness (%)", kCvarCheat);
  cvars.Register("mat_hdr_manual_tonemap_rate", "1.0", "the exposure adaptation rate (env_tonemap_controller SetTonemapRate)", 0);
  cvars.Register("mat_accelerate_adjust_exposure_down", "3.0", "how much faster an over-exposed view adapts", kCvarCheat);
  cvars.Register("mat_force_tonemap_scale", "0.0", "a fixed tone map scale (0: off)", kCvarCheat);
  cvars.Register("mat_hdr_uncapexposure", "0", "the exposure range 0..20", kCvarCheat);
  cvars.Register("mat_exposure_center_region_x", "0.9", "the metered width share of the view", kCvarCheat);
  cvars.Register("mat_exposure_center_region_y", "0.85", "the metered height share of the view", kCvarCheat);
  cvars.Register("mat_debug_autoexposure", "0", "prints the exposure control each frame", kCvarCheat);
  cvars.Register("mat_fullbright", "0", "1: the tone map scale fixed at 1 and no bloom", kCvarCheat);
  cvars.Register("mat_bumpmap", xs::build::kLegacy ? "0" : "1", "the world's normal maps and bump lightmaps", kCvarArchive);
  cvars.Register("mat_specular", xs::build::kLegacy ? "0" : "1", "the world's envmap reflections", kCvarArchive);
  cvars.Register("mat_detail", "1", "the detail textures of the materials", kCvarArchive);
  cvars.Register("mat_selfillum", "1", "the self-illumination of the materials", kCvarArchive);
  cvars.Register("mat_autoexposure_min", "0.5", "the HDR exposure's lower limit (env_tonemap_controller)", 0);
  cvars.Register("mat_autoexposure_max", "2", "the HDR exposure's upper limit (env_tonemap_controller)", 0);
  cvars.Register("mat_hdr_tonemapscale", "1.0", "the HDR tone map goal (shown; set by the exposure control)", kCvarCheat);
  cvars.Register("mat_dynamic_tonemapping", "1", "the exposure adapts to the scene's brightness", kCvarCheat);
  // the original algorithm for the games Source lists (UpdateLuminanceRanges:
  // dod, cstrike, lostcoast; its loop stops before "hl1")
  for (const char* g : {"dod", "cstrike", "lostcoast"}) {
    const std::string gd = gameDir;
    const size_t n = std::strlen(g);
    std::string tail = gd;
    while (!tail.empty() && (tail.back() == '/' || tail.back() == '\\')) tail.pop_back();
    if (tail.size() >= n) {
      std::string end = tail.substr(tail.size() - n);
      for (char& ch : end) ch = (char)std::tolower((unsigned char)ch);
      if (end == g) cvars.SetClamped("mat_tonemap_algorithm", 0.f);
    }
  }
  cvars.Register("mat_colorcorrection", "0", "color correction (not drawn yet)", kCvarArchive);
  cvars.Register("mat_motion_blur_enabled", "0", "motion blur (not drawn yet)", kCvarArchive);
  cvars.Register("mat_monitorgamma", "2.2", "monitor gamma (applied in fullscreen, as in Source)", kCvarArchive);
  cvars.SetRange("mat_monitorgamma", 1.6f, 2.6f);
  cvars.Alias("mat_vsync", "r_vsync");
  xs::demo::Mixer mixer;
  std::string audioErr;
  const bool audioOk = xs::platform::AudioOpen(44100, xs::demo::MixerCallback, &mixer, &audioErr);
  const int audioRate = audioOk ? xs::platform::AudioRate() : 44100;
  std::printf("[demo] audio: %s\n", audioOk ? "output open" : ("no output: " + audioErr).c_str());
  // applies the video variables when they change (the window follows the cvars)
  struct VideoApplied {
    int fullscreen = -1, width = -1, height = -1, vsync = -1;
  } applied;
  float appliedGamma = 2.2f;
  auto applyVideo = [&]() {
    const int fs = cvars.Int("r_fullscreen"), w = cvars.Int("r_width"), h = cvars.Int("r_height");
    // texture filtering: anisotropic over trilinear over bilinear; picmip >= 0
    {
      const int aniso = cvars.Int("mat_forceaniso");
      renderer->SetTextureFiltering(aniso >= 2 ? aniso : (cvars.Int("mat_trilinear") ? 1 : 0),
                                    std::max(0, cvars.Int("mat_picmip")));
    }
    // the hardware gamma ramp in fullscreen only (windowed: the identity)
    {
      const float g = fs ? cvars.Float("mat_monitorgamma") : 2.2f;
      if (std::fabs(g - appliedGamma) > 1e-4f) {
        xs::platform::SetGammaRamp(g);
        appliedGamma = g;
      }
    }
    const int vs = cvars.Int("r_vsync");
    if (vs != applied.vsync) {
      xs::platform::SetVsync(vs != 0);
      renderer->SetVsync(vs != 0);  // the Vulkan presentation mode (OpenGL: no-op)
      applied.vsync = vs;
    }
    if (fs != applied.fullscreen) {
      xs::platform::SetFullscreen(fs != 0);
      applied.fullscreen = fs;
    }
    if (fs == 0 && (w != applied.width || h != applied.height)) {
      xs::platform::SetWindowSize(w, h);
      applied.width = w;
      applied.height = h;
    }
  };

  // the command table: the names Tab completes and help lists
  static const char* const kCommands[] = {
      "help",     "find",     "cvarlist",  "clear",          "echo",
      "exec",     "toggle",   "host_writeconfig",            "pos",
      "leaf",
      "portal",
      "window",
      "setpos",   "noclip",   "god",       "fps",            "play",
      "triggers", "map",      "changelevel", "restart",     "reload",
      "version",  "status",   "sysinfo",    "screenshot",   "kill",  "respawn",
      "firstperson", "thirdperson",
      "weapon_ammo", "weapon_list", "weapon_equip", "sethealth", "drop",
      "npc_spawn", "npc_list", "npc_equip", "npc_clear", "npc_cover", "npc_kill", "save", "load",
      "nav_diag", "say",
      "scene_play", "scene_overlap", "scene_stop", "model_flex",
      "bind",     "unbind",   "unbindall", "bindlist",
      "quit",     "exit",     "impulse",  "give",  "mat_shaderinfo",  "prop_physics_create", "phys_shootring", "phys_tunnels", "phys_near", "prop_ragdoll_create", "memstats", "toggleconsole", "gamemenucommand", "pause", "disconnect",
      "changegame", "game",
      "alias",    "wait",     "incrementvar", "differences", "bindtoggle", "condump",
      "+forward", "+back",    "+moveleft", "+moveright", "+jump", "+duck", "+speed",
      "+walk",    "+use",     "+attack",  "+attack2",   "+moveup", "+movedown"};
  auto commandNames = [&]() {
    std::vector<std::string> out(std::begin(kCommands), std::end(kCommands));
    for (const std::string& n : cvars.Names()) out.push_back(n);
    return out;
  };
  // the argument completion of the console (Tab after a command word): map
  // names from the maps folder, key names, config file names
  auto argCompleter = [&](const std::string& cmd, const std::string& prefix)
      -> std::vector<std::string> {
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    std::string lc;
    for (char c : cmd) lc.push_back((char)std::tolower((unsigned char)c));
    if (lc == "map" || lc == "changelevel") {
      fs::path maps = fs::path(mapPath).parent_path();
      if (maps.empty() && !gameDir.empty()) maps = fs::path(gameDir) / "maps";
      std::error_code ec;
      if (!fs::exists(maps, ec)) return out;
      for (fs::directory_iterator it(maps, ec), end; !ec && it != end; ++it) {
        const fs::path& p = it->path();
        if (p.extension().string() != ".bsp") continue;
        const std::string stem = p.stem().string();
        if (stem.compare(0, prefix.size(), prefix) == 0) out.push_back(stem);
      }
    } else if (lc == "bind" || lc == "unbind") {
      for (int k = 0; k < 512; k++) {
        const std::string n = xs::demo::KeyName(k);
        if (!n.empty() && n.compare(0, prefix.size(), prefix) == 0) out.push_back(n);
      }
    } else if (lc == "exec") {
      // config names from the user's config folder
      fs::path dir = fs::path(ConfigFilePath()).parent_path();
      std::error_code ec;
      if (!fs::exists(dir, ec)) return out;
      for (fs::directory_iterator it(dir, ec), end; !ec && it != end; ++it) {
        const fs::path& p = it->path();
        if (p.extension().string() != ".cfg") continue;
        const std::string stem = p.stem().string();
        if (stem.compare(0, prefix.size(), prefix) == 0) out.push_back(stem);
      }
    }
    return out;
  };
  // the config file: the archived variables, in the user's config folder
  auto configPath = []() -> std::string { return ConfigFilePath(); };  // the console's history kept across runs, beside the config (console_history.txt)
  auto historyFile = [&]() {
    return (std::filesystem::path(configPath()).parent_path() / "console_history.txt").string();
  };
  auto saveConsoleHistory = [&]() {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(historyFile()).parent_path(), ec);
    console.SaveHistory(historyFile());
  };
  console.LoadHistory(historyFile());


  // the GameUI dialogs (vgui_dialog.hpp), opened from the menu; set up below
  std::function<void()> openOptions, openNewGame, openQuit;
  std::function<void()> openMenuForDialog;  // shows the menu under a dialog
  std::function<void(const std::string&, const std::string&)> openChangeGame;  // confirm + restart
  std::function<void(const std::string&)> requestLanguageChange;  // confirm + restart
  std::function<void()> resumeGame;  // gamemenucommand resumegame
  // Source-style restarts: a different -game or a different -language.
  std::function<void(const std::string&)> restartWithGame;
  std::function<void(const std::string&)> restartWithLanguage;
  // the console is a GameUI dialog: opening it from the game brings the GameUI
  // (the menu, the darkened paused world) up; closing it then returns to the game
  std::function<void(bool)> setConsole;
  std::function<void()> disconnectGame;  // back to the main menu's background level
  bool userPaused = false;               // the `pause` command
  std::function<int(const std::string&, const std::vector<std::string>&)> runCommand;
  // the engine's command buffer: every input path adds text, the frame runs it
  xs::demo::CommandBuffer cbuf;
  auto runBuffer = [&]() -> bool {
    return cbuf.Execute(runCommand, [&](const std::string& c) { console.Print("Unknown command \"" + c + "\""); });
  };
  // runs a text file line by line through the same commands (exec, the config)
  // exec: the file's text goes to the front of the command buffer (Cbuf_InsertText),
  // so it runs before whatever was queued after the exec
  auto execFile = [&](const std::string& file) -> bool {
    std::ifstream in(file);
    if (!in) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    cbuf.AddText(ss.str() + "\n", true);
    return true;
  };
  auto joined = [](const std::vector<std::string>& args) {
    std::string t;
    for (const std::string& a : args) t += (t.empty() ? "" : " ") + a;
    return t;
  };
  // joined, but from the i-th argument on (bind <key> <the rest>)
  auto joinedFrom = [&joined](const std::vector<std::string>& args, size_t i) {
    std::vector<std::string> rest(args.begin() + i, args.end());
    return joined(rest);
  };
  auto writeConfig = [&]() {
    const std::string path = configPath();
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (!cvars.WriteArchive(path)) return false;
    // the bindings go right after the variables: exec restores them (the `bind`
    // command exists), so the config stays a plain Source-style script
    std::ofstream out(path, std::ios::app);
    for (const std::string& l : binds.ConfigLines()) out << l << "\n";
    return (bool)out;
  };
  setFlashlight = [&](bool on) {
    flashlightOn = on;
    // the game's own sound for the switch (HL2Player.FlashLightOn/Off: items/flashlight1.wav)
    std::string c2;
    std::vector<std::string> a2 = {"items/flashlight1.wav"};
    if (runCommand) runCommand("play", a2);
    (void)c2;
  };
  // CBasePlayer::OnTakeDamage in short: no damage under god or when dead; the
  // health drops (never below zero), the HUD plays HealthDamageTaken, zero is
  // death (HudPlayerDeath). Healing (negative damage) caps at the max health.
  damagePlayer = [&](float amount) {
    if (!player || dead) return;
    if (amount < 0.f) {
      health = std::min(100, health + (int)(-amount));
      return;
    }
    if (godMode) return;
    const int dmg = std::max(1, (int)amount);
    health = std::max(0, health - dmg);
    hudAnim.RunEvent("HealthDamageTaken", xs::platform::TimeSeconds());
    if (health <= 0) {
      dead = true;
      deathTime = xs::platform::TimeSeconds();
      if (flashlightOn) setFlashlight(false);
      hudAnim.RunEvent("HudPlayerDeath", deathTime);
      gameSound.PlayLocal("Player.Death");  // CBasePlayer::DeathSound
      deathReleased = false;
    }
  };
  setNoclip = [&](bool on) {
    if (!player || on == flyMode) return;
    if (on) {
      float v[3];
      player->Velocity(v);
      noclipVel = xs::Vec3(v[0], v[1], v[2]);
      flyMode = true;
      console.Print("noclip ON");
    } else {
      const float feet[3] = {camPos[0], camPos[1], camPos[2] - player->EyeHeight()};
      player->Teleport(feet);  // where the flight ended
      const float v[3] = {noclipVel.x, noclipVel.y, noclipVel.z};
      player->SetVelocity(v);
      flyMode = false;
      console.Print("noclip OFF");
    }
  };
  // ConVar_PrintDescription (Source format): "name" = "value" ( def. "x" ) min. max.,
  // the flag words, " - help"
  auto printDescription = [&](const xs::demo::CVar& v) {
    std::string line = "\"" + v.name + "\" = \"" + v.value + "\"";
    if (v.value != v.def) line += " ( def. \"" + v.def + "\" )";
    char mm[64];
    if (v.hasRange) {
      std::snprintf(mm, sizeof mm, " min. %f max. %f", v.min, v.max);
      line += mm;
    }
    console.PrintHighlight(line);
    std::string flags;
    if (v.flags & kCvarArchive) flags += " archive";
    if (v.flags & kCvarCheat) flags += " cheat";
    if (v.flags & xs::demo::kCvarNotify) flags += " notify";
    if (!flags.empty()) console.Print(flags);
    if (!v.help.empty()) console.Print(" - " + v.help);
  };
  runCommand = [&](const std::string& cmd, const std::vector<std::string>& args) -> int {
    // buttons typed in the console: "+name" holds, "-name" releases
    if (!cmd.empty() && cmd[0] == '+' && cmd.size() > 1) {
      consoleButtons.insert(cmd);
      return 0;
    }
    if (!cmd.empty() && cmd[0] == '-' && cmd.size() > 1) {
      consoleButtons.erase("+" + cmd.substr(1));
      return 0;
    }
    if (cmd == "alias") {  // alias <name> "<commands>"; alone: the list
      if (args.empty()) {
        console.Print("Current alias commands:");
        for (const auto& [n, t] : cbuf.aliases) console.Print(n + " : " + t);
      } else if (args.size() == 1) {
        auto it = cbuf.aliases.find(xs::kv::ToLower(args[0]));
        if (it != cbuf.aliases.end()) console.Print(it->first + " : " + it->second);
      } else {
        cbuf.aliases[xs::kv::ToLower(args[0])] = joinedFrom(args, 1);
      }
      return 0;
    }
    if (cmd == "incrementvar") {  // incrementvar <cvar> <min> <max> <delta>: wraps around
      if (args.size() < 4) { console.Print("Usage: incrementvar varName minValue maxValue delta"); return 0; }
      xs::demo::CVar* v = cvars.Find(args[0]);
      if (!v) { console.Print("Unknown variable " + args[0]); return 0; }
      const float lo = (float)std::atof(args[1].c_str()), hi = (float)std::atof(args[2].c_str());
      float nv = cvars.Float(v->name) + (float)std::atof(args[3].c_str());
      if (nv > hi) nv = lo;
      if (nv < lo) nv = hi;
      char b[32];
      std::snprintf(b, sizeof b, "%g", nv);
      runCommand(v->name, {b});
      return 0;
    }
    if (cmd == "condump") {  // the console's text to condumpNNN.txt
      namespace fs = std::filesystem;
      const fs::path dir = fs::path(configPath()).parent_path();
      std::error_code ec;
      fs::create_directories(dir, ec);
      for (int n = 0; n < 1000; n++) {
        char nm[32];
        std::snprintf(nm, sizeof nm, "condump%03d.txt", n);
        if (fs::exists(dir / nm, ec)) continue;
        std::ofstream out(dir / nm);
        for (const auto& l : console.log) out << l.text << "\n";
        console.Print(std::string("condump: ") + (dir / nm).string());
        break;
      }
      return 0;
    }
    if (cmd == "differences") {  // the variables away from their defaults
      for (const xs::demo::CVar* v : cvars.All())
        if (v->value != v->def) printDescription(*v);
      return 0;
    }
    if (cmd == "bindtoggle") {  // bindtoggle <key> <cvar>: the key flips it
      if (args.size() < 2) { console.Print("bindtoggle <key> <cvar>: invalid syntax specified"); return 0; }
      runCommand("bind", {args[0], "incrementvar " + args[1] + " 0 1 1"});
      return 0;
    }
    if (cmd == "gamemenucommand") {  // Source: runs a GameUI menu command
      if (args.empty()) return 0;
      const std::string g = xs::kv::ToLower(args[0]);
      if (openMenuForDialog) openMenuForDialog();
      if (g == "openoptionsdialog" && openOptions) openOptions();
      else if (g == "opennewgamedialog" && openNewGame) openNewGame();
      else if (g == "quit" && openQuit) openQuit();
      else if (g == "resumegame") {
        // the .res file uses "cmd gamemenucommand resumegame" (lower case)
        if (resumeGame) resumeGame();
      }
      else if (g == "quitnoconfirm") return 1;
      else console.Print("gamemenucommand: " + args[0] + " is not available yet");
      return 0;
    }
    if (cmd == "changegame" || cmd == "game") {
      // Console form of the main menu's CHANGE GAME row: <game directory>
      // (the same `game <dir>` name the xash3d-fwgs engine uses).
      if (args.empty()) { console.Print("usage: changegame <dir>"); return 0; }
      if (restartWithGame) restartWithGame(args[0]);
      return 0;
    }
    if (cmd == "toggleconsole") {
      if (cvars.Int("con_enable") == 0 && !console.open) {
        console.Print("the developer console is disabled (con_enable 0)");
        return 0;
      }
      if (setConsole) setConsole(!console.open);
      else console.open = !console.open;
      return 0;
    }
    // the game's commands this build has no system for yet (weapons, saves,
    // the HUD selection): accepted quietly, so the default bindings stay valid
    {
      static const char* const kLater[] = {"phys_swap", "bug_swap", "jpeg"};
      for (const char* k : kLater)
        if (cmd == k) return 0;
    }
    if (cmd == "ent_fire") {  // Source's ent_fire <target> <input> [param] [delay]: an input to the map's entities
      if (!app.ioWorld || args.size() < 2) {
        console.Print("usage: ent_fire <target> <input> [param] [delay]");
        return 0;
      }
      const xs::io::Variant v = args.size() >= 3 ? xs::io::Variant::String(args[2]) : xs::io::Variant::Void();
      const float delay = args.size() >= 4 ? (float)std::atof(args[3].c_str()) : 0.f;
      if (delay > 0.f)
        app.ioWorld->QueueInput(args[0], args[1], v, delay, app.ioWorld->PlayerId(), xs::io::kNoEntity);
      else
        app.ioWorld->Input(args[0], args[1], v, app.ioWorld->PlayerId(), xs::io::kNoEntity);
      return 0;
    }
    if (cmd == "ent_debug") {  // ent_debug [0|1]: print the map's inputs and outputs (alone: toggles)
      ioDebug = args.empty() ? !ioDebug : std::atoi(args[0].c_str()) != 0;
      if (app.ioWorld) app.ioWorld->SetLogOutputs(ioDebug);
      console.Print(std::string("entity I/O debug ") + (ioDebug ? "on" : "off"));
      return 0;
    }
    if (cmd == "pause") {  // single player only: the world stands still
      if (player && !inBackgroundLevel) {
        userPaused = !userPaused;
        console.Print(userPaused ? "Game paused" : "Game unpaused");
      }
      return 0;
    }
    if (cmd == "disconnect") {  // leaves the game, the engine keeps running
      if (disconnectGame) disconnectGame();
      return 0;
    }
    // the weapon selection (HL2 default binds: the number keys, the wheel); the
    // panel waits for the attack button (hud_fastswitch 1: switches at once)
    if (cmd.size() == 5 && cmd.compare(0, 4, "slot") == 0 && cmd[4] >= '1' && cmd[4] <= '6') {
      weapons.SlotKey(cmd[4] - '0', cvars.Int("hud_fastswitch") != 0);
      return 0;
    }
    if (cmd == "invprev" || cmd == "invnext") {
      weapons.Cycle(cmd == "invnext" ? 1 : -1, cvars.Int("hud_fastswitch") != 0);
      return 0;
    }
    if (cmd == "lastinv") {
      weapons.SelectLast();
      return 0;
    }
    if (cmd == "cancelselect") {
      weapons.Cancel();
      return 0;
    }
    // prop_physics_create <model>: a physics prop in front of the player (Source's cheat)
    if (cmd == "prop_physics_create") {
      if (args.empty() || !app.sourceMaterials) {
        console.Print("usage: prop_physics_create <model>   (e.g. props_junk/wood_crate001a)");
        return 0;
      }
      std::string m = args[0];
      if (m.rfind("models/", 0) != 0) m = "models/" + m;
      if (m.size() < 4 || m.compare(m.size() - 4, 4, ".mdl") != 0) m += ".mdl";
      const float dist = args.size() > 1 ? (float)std::atof(args[1].c_str()) : 80.f;
      const xs::Vec3 at = xs::Vec3(camPos[0], camPos[1], camPos[2]) +
                          xs::Vec3(std::cos(yaw * 3.14159265f / 180.f), std::sin(yaw * 3.14159265f / 180.f), 0.f) * dist;
      if (!app.physProps.AddProp(renderer.get(), app.sourceMaterials->Files(), m, at, xs::Vec3(0.f, yaw, 0.f)))
        console.Print("prop_physics_create: " + m + " has no physics model");
      return 0;
    }
    // phys_shootring <model> [n] [speed] [pitch]: n props thrown around the eye (a
    // tunnelling test); phys_tunnels: how many bodies the guard has put back
    if (cmd == "phys_shootring" && app.sourceMaterials && !args.empty()) {
      std::string m = args[0];
      if (m.rfind("models/", 0) != 0) m = "models/" + m;
      if (m.size() < 4 || m.compare(m.size() - 4, 4, ".mdl") != 0) m += ".mdl";
      const int n = args.size() > 1 ? std::atoi(args[1].c_str()) : 16;
      const float sp = args.size() > 2 ? (float)std::atof(args[2].c_str()) : 1500.f;
      const float pt = args.size() > 3 ? (float)std::atof(args[3].c_str()) : 10.f;
      const int made = app.physProps.ShootRing(renderer.get(), app.sourceMaterials->Files(), m,
                                               xs::Vec3(camPos[0], camPos[1], camPos[2]), n, sp, pt);
      console.Print("phys_shootring: " + std::to_string(made) + " props thrown");
      return 0;
    }
    if (cmd == "memstats") {
      if (!args.empty() && xs::kv::ToLower(args[0]) == "reset") {
        xs::mem::ResetPeaks();
        console.Print("memstats: peaks reset");
        return 0;
      }
      xs::mem::Stats s;
      if (!xs::mem::Snapshot(s)) {
        console.Print("memstats: Rust memory component not loaded (libxs_memory.so)");
        return 0;
      }
      auto mb = [](uint64_t b) {
        char out[32];
        std::snprintf(out, sizeof out, "%.1f MB", (double)b / (1024.0 * 1024.0));
        return std::string(out);
      };
      console.Print("mem RAM " + mb(s.usedRam) + " (peak " + mb(s.peakRam) + ")  VRAM " +
                    mb(s.usedVram) + " (peak " + mb(s.peakVram) + ")");
      console.Print("mem texture " + mb(s.textureVram) + "  mesh " + mb(s.meshVram) +
                    "  buffer " + mb(s.bufferVram) + "  staging " + mb(s.stagingRam));
      return 0;
    }
    // prop_ragdoll_create <model>: a ragdoll of the model in front of the player (an
    // XSource test command: XS-Physics' ragdolls, like a map's prop_ragdoll)
    if (cmd == "prop_ragdoll_create" && app.sourceMaterials && !args.empty()) {
      std::string m = args[0];
      if (m.rfind("models/", 0) != 0) m = "models/" + m;
      if (m.size() < 4 || m.compare(m.size() - 4, 4, ".mdl") != 0) m += ".mdl";
      const xs::Vec3 at = xs::Vec3(camPos[0], camPos[1], camPos[2] - 30.f) +
                          xs::Vec3(std::cos(yaw * 3.14159265f / 180.f), std::sin(yaw * 3.14159265f / 180.f), 0.f) * 70.f;
      if (!app.physProps.AddRagdoll(renderer.get(), app.sourceMaterials->Files(), m, at, xs::Vec3(0.f, yaw + 180.f, 0.f)))
        console.Print("prop_ragdoll_create: " + m + " has no ragdoll");
      return 0;
    }
    if (cmd == "phys_near") {
      const float r = args.empty() ? 256.f : (float)std::atof(args[0].c_str());
      app.physProps.DebugNear(xs::Vec3(camPos[0], camPos[1], camPos[2]), r);
      return 0;
    }
    if (cmd == "phys_tunnels") {
      console.Print("phys_tunnels: " + std::to_string(app.physProps.Tunnels()));
      std::printf("[phys] tunnels put back: %d\n", app.physProps.Tunnels());
      return 0;
    }
    // mat_shaderinfo <material>: how the material system reads a material
    if (cmd == "mat_shaderinfo") {
      if (args.empty()) {
        console.Print("usage: mat_shaderinfo <material>   (e.g. glass/glasswindow001a)");
        return 0;
      }
      const xs::demo::MaterialInfo& mi = app.MaterialOf(args[0]);
      console.Print("shader: " + (mi.shader.empty() ? std::string("(no vmt)") : mi.shader) + " -> " +
                    xs::demo::FamilyName(mi.family));
      char b[200];
      std::snprintf(b, sizeof b, "$basetexture %s  $translucent %d  $additive %d  $alphatest %d (ref %.2f)  $alpha %.2f",
                    mi.base.c_str(), (int)mi.translucent, (int)mi.additive, (int)mi.alphatest, mi.alphaRef, mi.alpha);
      console.Print(b);
      std::snprintf(b, sizeof b, "$color %.2f %.2f %.2f  $nocull %d  unlit %d", mi.color.x, mi.color.y, mi.color.z,
                    (int)mi.nocull, (int)mi.unlit);
      console.Print(b);
      std::string nd;
      for (const std::string& k : mi.notDrawn) nd += " " + k;
      if (!nd.empty()) console.Print("read, not drawn yet:" + nd);
      return 0;
    }
    if (cmd == "give") {  // CC_Player_Give (a cheat), now including the NPC/cut classes
      if (!args.empty() && args[0] == "item_suit") {
        hasSuit = true;
        console.Print("HEV suit equipped");
      } else if (!args.empty() && args[0].rfind("weapon_", 0) == 0 && weapons.IndexOf(args[0]) >= 0) {
        weapons.GiveWeapon(args[0]);
        console.Print("gave " + args[0]);
      } else if (!args.empty() && args[0] == "all") {
        weapons.GiveAll();
        console.Print("all HL2 player weapons and ammunition");
      } else if (!args.empty() && args[0].rfind("weapon_", 0) == 0) {
        console.Print("unknown weapon " + args[0]);
        if (std::getenv("XS_WPNDIAG"))
          std::printf("[weapon] give: unknown or unavailable %s\n", args[0].c_str());
      }
      return 0;
    }
    if (cmd == "sethealth" && !args.empty()) {  // test hook for item/charger checks
      health = std::clamp(std::atoi(args[0].c_str()), 0, 100);
      console.Print("health " + std::to_string(health));
      return 0;
    }
    if (cmd == "weapon_ammo" && args.size() >= 3) {  // headless test hook
      weapons.SetAmmo(args[0], std::atoi(args[1].c_str()), std::atoi(args[2].c_str()));
      return 0;
    }
    if (cmd == "weapon_equip" && !args.empty()) {  // headless test hook: give and draw a class
      if (weapons.GiveWeapon(args[0], -1, -1, true)) {
        console.Print("equipped " + args[0]);
        if (std::getenv("XS_WPNDIAG")) std::printf("[weapon] equip %s\n", args[0].c_str());
      } else {
        console.Print("unknown weapon " + args[0]);
      }
      return 0;
    }
    if (cmd == "weapon_list") {  // every class the engine has a definition for
      for (const xs::demo::WeaponDef& d : weapons.All()) {
        char b[256];
        std::snprintf(b, sizeof b, "%-26s kind=%d clip=%d ammo=%s ammo2=%s view=%s world=%s",
                      d.cls.c_str(), (int)d.kind, d.clip, d.ammo.c_str(),
                      d.ammo2.empty() ? "-" : d.ammo2.c_str(), d.viewModel.c_str(), d.worldModel.c_str());
        console.Print(b);
        if (std::getenv("XS_WPNDIAG")) std::printf("[weapon] def %s\n", b);
      }
      return 0;
    }
    if (cmd == "drop") {  // CBaseCombatWeapon::Drop of the held weapon
      std::string cls;
      int clip = 0, reserve = 0;
      if (!weapons.DropCurrent(&cls, &clip, &reserve)) {
        console.Print("no weapon to drop");
        return 0;
      }
      const int wi = weapons.IndexOf(cls);
      const xs::demo::WeaponDef* def = wi >= 0 ? &weapons.All()[(size_t)wi] : nullptr;
      const float d2r = 3.14159265f / 180.f;
      const xs::Vec3 fwd(std::cos(yaw * d2r) * std::cos(pitch * d2r),
                         std::sin(yaw * d2r) * std::cos(pitch * d2r), std::sin(pitch * d2r));
      const xs::Vec3 eye(camPos[0], camPos[1], camPos[2]);
      int prop = -1;
      if (def && app.sourceMaterials && !def->worldModel.empty())
        prop = app.physProps.AddNamedProp(renderer.get(), app.sourceMaterials->Files(), def->worldModel,
                                          eye + fwd * 24.f, xs::Vec3(0.f, yaw, 0.f), "");
      WorldWeaponPickup wp;
      wp.cls = cls;
      wp.prop = prop;
      wp.id = app.physProps.PropId(prop);
      wp.clip = clip;
      wp.reserve = reserve;
      wp.pos = eye + fwd * 24.f;
      wp.pickupAt = xs::platform::TimeSeconds() + 1.0;
      if (prop >= 0) {
        app.physProps.SetPropNoGrab(prop);
        // CBaseCombatWeapon::Drop: toss it forward so it does not fall back
        // into the player's pickup radius
        app.physProps.SetPropVelocity(prop, app.physProps.PropId(prop), fwd * 300.f);
      }
      weaponPickups.push_back(wp);
      console.Print("dropped " + cls);
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[weapon] dropped %s (clip %d reserve %d, prop %d)\n", cls.c_str(), clip, reserve, prop);
      return 0;
    }
    if (cmd == "npc_spawn") {  // headless NPC weapon test: a dummy combatant
      if (!app.sourceMaterials) return 0;
      const std::string cls = args.empty() ? "weapon_smg1" : args[0];
      const float spawnDist = args.size() > 1 ? (float)std::atof(args[1].c_str()) : 120.f;
      const int wi = weapons.IndexOf(cls);
      if (wi < 0) { console.Print("unknown weapon " + cls); return 0; }
      const xs::demo::WeaponDef& def = weapons.All()[(size_t)wi];
      buildNavMesh();
      const float d2r = 3.14159265f / 180.f;
      const xs::Vec3 fwd(std::cos(yaw * d2r) * std::cos(pitch * d2r),
                         std::sin(yaw * d2r) * std::cos(pitch * d2r), std::sin(pitch * d2r));
      // an optional lateral offset (5th argument) spreads a group of NPCs so a
      // multi-agent scene shows every character instead of one behind another
      const float side = args.size() > 4 ? (float)std::atof(args[4].c_str()) : 0.f;
      xs::Vec3 right(-fwd.y, fwd.x, 0.f);
      const float rightLen = std::sqrt(right.x * right.x + right.y * right.y);
      if (rightLen > 1e-4f) right = right * (1.f / rightLen);
      const xs::Vec3 at(camPos[0] + fwd.x * spawnDist + right.x * side,
                        camPos[1] + fwd.y * spawnDist + right.y * side,
                        camPos[2] + fwd.z * spawnDist - 18.f);
      xs::npc::Agent a;
      a.name = args.size() > 3 ? args[3] : "npc_weapon_" + std::to_string(npcAgents.size());
      a.weapon = def.cls;
      a.feet = at;
      a.feet.z = NpcFloorZ(app.world, a.feet);
      a.eye = a.feet + xs::Vec3(0.f, 0.f, 36.f);
      a.health = a.maxHealth = 100.f;
      a.clip = std::max(0, def.clip);
      a.reserve = def.ammo != "None" && !def.ammo.empty() ? xs::demo::AmmoMax(def.ammo) : 0;
      a.ammo2 = def.ammo2.empty() ? 0 : xs::demo::AmmoMax(def.ammo2);
      // the agent is drawn as its actor's character studio model (no prop dummy)
      a.model = ExistingNpcModel(app.sourceMaterials ? &app.sourceMaterials->Files() : nullptr,
                                 xs::demo::NpcVisual::PreferredModel(a.name));
      a.bodyYaw = yaw + 180.f;
      a.prop = -1;
      a.propId = nullptr;
      a.squad = args.size() > 2 ? std::atoi(args[2].c_str()) : -1;
      npcAgents.push_back(a);
      if (a.squad >= 0) {
        npcSquads[a.squad].Add((int)npcAgents.size() - 1);
        npcSquads[a.squad].AssignRoles(npcAgents);
      }
      console.Print("spawned " + a.name + " with " + a.weapon);
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[npc] %s spawned with %s at %.0f %.0f %.0f (model %s, clip %d)\n",
                    a.name.c_str(), a.weapon.c_str(), at.x, at.y, at.z, a.model.c_str(), a.clip);
      return 0;
    }
    if (cmd == "npc_equip" && !args.empty()) {  // switch the dummy's active weapon
      const int wi = weapons.IndexOf(args[0]);
      if (wi < 0) { console.Print("unknown weapon " + args[0]); return 0; }
      const xs::demo::WeaponDef& def = weapons.All()[(size_t)wi];
      for (xs::npc::Agent& a : npcAgents) {
        a.weapon = def.cls;
        a.clip = std::max(0, def.clip);
        a.reserve = def.ammo != "None" && !def.ammo.empty() ? xs::demo::AmmoMax(def.ammo) : 0;
        a.ammo2 = def.ammo2.empty() ? 0 : xs::demo::AmmoMax(def.ammo2);
        a.reloadLeft = a.cooldown = a.secondaryCooldown = 0.f;
        if (std::getenv("XS_WPNDIAG"))
          std::printf("[npc] %s equipped %s (clip %d reserve %d)\n", a.name.c_str(), def.cls.c_str(),
                      a.clip, a.reserve);
      }
      return 0;
    }
    if (cmd == "npc_cover") {  // assign the squad a reachable point hidden from the player
      buildNavMesh();
      std::vector<xs::Vec3> candidates;
      for (const xs::nav::Area& area : navMesh.Areas())
        if (area.walkable) candidates.push_back(area.center);
      const xs::Vec3 enemy(camPos[0], camPos[1], camPos[2]);
      auto blocked = [&](const xs::Vec3& a, const xs::Vec3& b) {
        const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                        a, b, 0x1 | 0x2 | 0x8);
        return tr.hit;
      };
      const double now = xs::platform::TimeSeconds();
      int assigned = 0, flanks = 0;
      // CAI_Squad coordination: roles, distinct cover points and a flank point
      for (auto& [squadId, sq] : npcSquads) {
        const xs::npc::SquadTactics plan = xs::npc::PlanSquadTactics(
            npcAgents, sq, enemy, candidates, blocked, navClear, 768.f, now);
        assigned += plan.coverAssigned;
        flanks += plan.flankAssigned;
        if (std::getenv("XS_WPNDIAG")) {
          std::printf("[squad] id=%d live=%d roles leader=%d assault=%d suppress=%d flank=%d cover=%d "
                      "coverAssigned=%d flankAssigned=%d\n",
                      squadId, plan.live, plan.leaders, plan.assaults, plan.suppressors, plan.flanks,
                      plan.covers, plan.coverAssigned, plan.flankAssigned);
          for (int idx : sq.members) {
            if (idx < 0 || (size_t)idx >= npcAgents.size() || npcAgents[(size_t)idx].dead) continue;
            const xs::npc::Agent& a = npcAgents[(size_t)idx];
            std::printf("[squad] %s role=%s schedule=%s task=%s cover=%d flank=%d\n", a.name.c_str(),
                        xs::npc::RoleName(a.squadRole), xs::npc::ScheduleName(a.schedule),
                        xs::npc::TaskName(a.task), (int)a.hasCover, (int)a.hasFlank);
            if (a.hasCover)
              std::printf("[cover] %s -> %.0f %.0f %.0f\n", a.name.c_str(), a.coverGoal.x,
                          a.coverGoal.y, a.coverGoal.z);
            if (a.hasFlank)
              std::printf("[flank] %s -> %.0f %.0f %.0f\n", a.name.c_str(), a.flankGoal.x,
                          a.flankGoal.y, a.flankGoal.z);
          }
        }
      }
      // agents outside a squad still get an individual cover point
      for (xs::npc::Agent& a : npcAgents) {
        if (a.squad >= 0) continue;
        xs::Vec3 cover;
        bool found = xs::npc::FindCover(candidates, a.feet, enemy, blocked, navClear, 768.f, cover);
        if (!found)  // a blocked point without a clear path is still a cover candidate
          found = xs::npc::FindCover(candidates, a.feet, enemy, blocked, {}, 1024.f, cover);
        if (found) {
          a.coverGoal = cover;
          a.hasCover = true;
          a.coverUntil = (float)now + 4.f;
          a.schedule = (int)xs::npc::Schedule::TakeCover;
          a.task = (int)xs::npc::Task::GetPath;
          a.path.clear();
          candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                          [&](const xs::Vec3& p) { return (p - cover).Length() < 64.f; }),
                           candidates.end());
          assigned++;
          if (std::getenv("XS_WPNDIAG"))
            std::printf("[cover] %s -> %.0f %.0f %.0f\n", a.name.c_str(), cover.x, cover.y, cover.z);
        }
      }
      console.Print("cover points assigned: " + std::to_string(assigned) +
                    ", flank points: " + std::to_string(flanks));
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[cover] assigned %d cover points, %d flank points (%zu candidates)\n", assigned,
                    flanks, candidates.size());
      return 0;
    }
    if (cmd == "npc_kill") {  // debug kill: the death->ragdoll transition runs next frame
      const std::string want = args.empty() ? "" : args[0];
      int killed = 0;
      for (xs::npc::Agent& a : npcAgents) {
        if (!want.empty() && a.name != want) continue;
        if (a.dead) continue;
        a.health = 0.f;
        a.dead = true;
        killed++;
      }
      console.Print("killed " + std::to_string(killed) + " NPCs");
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[npc] npc_kill %s: %d\n", want.empty() ? "*" : want.c_str(), killed);
      return 0;
    }
    if (cmd == "npc_list") {
      for (const xs::npc::Agent& a : npcAgents) {
        char b[256];
        std::snprintf(b, sizeof b,
                      "%s weapon=%s health=%.0f clip=%d reserve=%d ammo2=%d burning=%d dead=%d "
                      "squad=%d role=%s schedule=%s task=%s memory=%.2f alert=%d ragdoll=%d",
                      a.name.c_str(), a.weapon.c_str(), a.health, a.clip, a.reserve, a.ammo2,
                      (int)a.burning, (int)a.dead, a.squad, xs::npc::RoleName(a.squadRole),
                      xs::npc::ScheduleName(a.schedule), xs::npc::TaskName(a.task),
                      a.enemy.strength, (int)a.alert, a.ragdoll);
        console.Print(b);
        if (std::getenv("XS_WPNDIAG")) std::printf("[npc] %s\n", b);
      }
      return 0;
    }
    if (cmd == "npc_clear") {
      for (xs::npc::Agent& a : npcAgents)
        if (a.prop >= 0) app.physProps.RemoveProp(renderer.get(), a.prop);
      std::vector<int> ragdolls;
      for (const xs::npc::Agent& a : npcAgents)
        if (a.ragdoll >= 0) ragdolls.push_back(a.ragdoll);
      std::sort(ragdolls.begin(), ragdolls.end(), std::greater<int>());
      for (int d : ragdolls) app.physProps.RemoveRagdoll(renderer.get(), d);
      npcAgents.clear();
      npcSquads.clear();
      app.npcVisual.Clear(renderer.get());
      console.Print("NPCs cleared");
      return 0;
    }
    if (cmd == "say" && !args.empty()) {  // a sentence name or a closecaption token
      std::string key;
      for (const std::string& a : args) key += (key.empty() ? "" : " ") + a;
      std::string text = captionTable.Get(key);
      float duration = 3.0f;
      std::string token = key;
      if (text.empty()) {
        if (const xs::demo::SentenceEntry* e = sentenceTable.Find(key)) {
          duration = std::max(0.5f, e->length);
          if (!e->caption.empty()) {
            token = e->caption;
            text = captionTable.Get(token);
          }
        }
      }
      if (text.empty()) text = key;  // a raw diagnostic line
      dialogue.Enqueue({"player", key, duration, 10, true}, xs::platform::TimeSeconds());
      if (std::getenv("XS_WPNDIAG") || cvars.Int("cc_captiontrace"))
        std::printf("[caption] say %s -> token=%s text=%.*s (%.1fs, queued)\n", key.c_str(),
                    token.c_str(), 96, text.c_str(), duration);
      return 0;
    }
    if (cmd == "model_flex") {  // parse a model's flex controllers/vertices and apply one
      if (!app.sourceMaterials) {
        if (std::getenv("XS_WPNDIAG")) std::printf("[flex] no game filesystem yet\n");
        return 0;
      }
      const std::string path = args.empty() ? "models/alyx.mdl" : args[0];
      xs::StudioModel model;
      xs::StudioSkeleton sk;
      std::string err;
      if (!xs::LoadStudioModel(app.sourceMaterials->Files(), path, model, &err, false, &sk)) {
        console.Print("cannot load " + path + ": " + err);
        if (std::getenv("XS_WPNDIAG")) std::printf("[flex] cannot load %s: %s\n", path.c_str(), err.c_str());
        return 0;
      }
      std::map<std::string, float> weights;
      if (args.size() > 1) {
        if (const xs::demo::ActorState* actor = scenePlayer.Actor(args[1])) {
          weights = actor->flex;
          if (!actor->expression.empty() && !weights.count(actor->expression))
            weights[actor->expression] = 1.f;
        }
      }
      if (weights.empty() && !model.flexes.empty()) weights[model.flexes[0].name] = 0.7f;
      std::vector<xs::Vec3> p = model.positions, n = model.normals;
      const int active = xs::StudioApplyFlex(model, weights, p, n);
      int moved = 0;
      for (size_t i = 0; i < p.size() && i < model.positions.size(); i++)
        if ((p[i] - model.positions[i]).Length() > 1e-4f) moved++;
      console.Print("model flex: " + path + " controllers=" + std::to_string(model.flexControllers.size()) +
                    " flexes=" + std::to_string(model.flexes.size()) + " moved=" + std::to_string(moved));
      if (std::getenv("XS_WPNDIAG")) {
        std::printf("[flex] %s controllers=%zu flexes=%zu active=%d moved=%d\n", path.c_str(),
                    model.flexControllers.size(), model.flexes.size(), active, moved);
        for (size_t i = 0; i < model.flexControllers.size(); i++)
          std::printf("[flex]   controller=%s\n", model.flexControllers[i].c_str());
        for (size_t i = 0; i < model.flexes.size() && i < 12; i++)
          std::printf("[flex]   name=%s verts=%zu\n", model.flexes[i].name.c_str(), model.flexes[i].verts.size());
      }
      return 0;
    }
    if (cmd == "scene_overlap") {  // two actors speaking at overlapping times
      const char* text =
          "// Choreo version 1\nmapname testroom\nfps 30\n"
          "actor \"Alyx\" { channel \"default\" { event speak \"a\" { time 0 2 param \"COMBINE_PAIN0\" } "
          "event expression \"smile\" { time 0.2 1.8 param \"smile\" param2 \"0.7\" } } }\n"
          "actor \"Barney\" { channel \"default\" { event speak \"b\" { time 0.5 2.5 param \"NPC_Combine.Death\" } } }\n";
      xs::demo::Scene scene;
      if (!xs::demo::ParseScene(text, scene)) { console.Print("cannot parse overlap scene"); return 0; }
      scenePlayer.Start(std::move(scene), xs::platform::TimeSeconds());
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[scene] overlap started: %zu events\n", scenePlayer.Current().events.size());
      return 0;
    }
    if (cmd == "scene_play") {  // text VCD playback: a file or the built-in dialogue test
      std::string text;
      if (!args.empty() && app.sourceMaterials) {
        std::vector<uint8_t> b;
        std::string path = args[0];
        if (path.find('/') == std::string::npos) path = "scenes/" + path + ".vcd";
        if (app.sourceMaterials->Files().ReadFile(path, b) && !b.empty()) {
          if (b.size() >= 4 && b[0] == 'b' && b[1] == 'v' && b[2] == 'c' && b[3] == 'd') {
            console.Print("binary VCD is not supported (text VCD only)");
            return 0;
          }
          text.assign(b.begin(), b.end());
          if (text.size() >= 2 && (uint8_t)text[0] == 0xFF && (uint8_t)text[1] == 0xFE)
            text = xs::demo::DecodeCaptionText(b);
        }
      }
      if (text.empty())
        text =
            "// Choreo version 1\nmapname testroom\nfps 30\n"
            "event speak \"pain\" { time 0 1.5 param \"COMBINE_PAIN0\" }\n"
            "event speak \"death\" { time 2 3.5 param \"NPC_Combine.Death\" }\n";
      xs::demo::Scene scene;
      if (!xs::demo::ParseScene(text, scene)) {
        console.Print("cannot parse scene");
        return 0;
      }
      scenePlayer.Start(std::move(scene), xs::platform::TimeSeconds());
      console.Print("scene started");
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[scene] started: %zu events, %.1fs\n", scenePlayer.Current().events.size(),
                    scenePlayer.Current().duration);
      return 0;
    }
    if (cmd == "scene_stop") {
      scenePlayer.Stop();
      dialogue.Clear();
      console.Print("scene stopped");
      return 0;
    }
    if (cmd == "nav_diag") {  // runtime A* obstacle check on a synthetic 512x512 floor
      xs::nav::Mesh m;
      auto floor = [](float x, float y, float& z) {
        if (std::fabs(x) < 40.f && std::fabs(y) < 40.f) return false;
        z = 0.f;
        return true;
      };
      auto clear = [](const xs::Vec3& a, const xs::Vec3& b) {
        for (int i = 0; i <= 16; i++) {
          const float t = (float)i / 16.f;
          if (std::fabs(a.x + (b.x - a.x) * t) < 40.f &&
              std::fabs(a.y + (b.y - a.y) * t) < 40.f)
            return false;
        }
        return true;
      };
      m.Build(xs::Vec3(0, 0, 0), 240.f, 32.f, floor, clear);
      const auto path = m.FindPath(xs::Vec3(-200, 0, 0), xs::Vec3(200, 0, 0));
      console.Print("nav_diag: " + std::to_string(path.size()) + " path points around a pillar");
      if (std::getenv("XS_WPNDIAG")) {
        std::printf("[nav] synthetic A*: %zu areas, %zu points\n", m.Count(), path.size());
        for (const xs::Vec3& p : path) std::printf("[nav]   %.0f %.0f %.0f\n", p.x, p.y, p.z);
      }
      return 0;
    }
    if (cmd == "save") {  // native JSAV/VALV container + embedded XS weapon/NPC payload
      xs::demo::SaveFile s;
      s.map = app.mapName;
      s.health = health;
      s.weapons = weapons.Snapshot();
      s.npcs = npcAgents;
      xs::demo::sav::SourceSaveGame native;
      native.header.mapName = app.mapName;
      native.header.comment = "XSource save";
      if (app.ioWorld) xs::demo::SaveEntityWorld(*app.ioWorld, native);
      xs::demo::PlayerRuntime pr;
      pr.health = health;
      pr.dead = dead;
      pr.hasSuit = hasSuit;
      pr.auxPower = auxPower;
      pr.yaw = yaw;
      pr.pitch = pitch;
      if (player) {
        float feet[3] = {0, 0, 0}, vel[3] = {0, 0, 0};
        player->Feet(feet);
        player->Velocity(vel);
        pr.feet = xs::Vec3(feet[0], feet[1], feet[2]);
        pr.velocity = xs::Vec3(vel[0], vel[1], vel[2]);
      } else {
        pr.feet = xs::Vec3(camPos[0], camPos[1], camPos[2]);
      }
      xs::demo::sav::SourceEntity playerEntity;
      xs::demo::SavePlayerStateEntity(s, pr, playerEntity);
      native.entities.push_back(std::move(playerEntity));
      const auto physics = app.physProps.SnapshotPhysics();
      xs::demo::sav::SourceEntity physicsEntity;
      xs::demo::SavePhysicsStateEntity(physics, physicsEntity);
      native.entities.push_back(std::move(physicsEntity));
      std::vector<uint8_t> bytes;
      std::string serr;
      if (!xs::demo::sav::WriteSaveGame(native, bytes, &serr)) {
        console.Print("cannot serialize save: " + serr);
        return 0;
      }
      const std::string name = args.empty() ? "quicksave" : args[0];
      namespace fs = std::filesystem;
      const fs::path dir = fs::path(gameDir) / "save";
      std::error_code ec;
      fs::create_directories(dir, ec);
      const fs::path path = dir / (name + ".sav");
      std::ofstream out(path, std::ios::binary);
      if (!out) { console.Print("cannot write " + path.string()); return 0; }
      out.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
      console.Print("saved " + path.string());
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[save] wrote %s (JSAV/VALV %zu entities, health %d, %zu weapons, %zu npcs, "
                    "%zu props/%zu ragdolls/%zu constraints)\n",
                    path.c_str(), native.entities.size(), s.health, s.weapons.owned.size(),
                    s.npcs.size(), physics.props.size(), physics.ragdolls.size(),
                    physics.constraints.size());
      return 0;
    }
    if (cmd == "load") {  // native JSAV/VALV container; fall back to old XS envelope
      const std::string name = args.empty() ? "quicksave" : args[0];
      namespace fs = std::filesystem;
      const fs::path path = fs::path(gameDir) / "save" / (name + ".sav");
      std::ifstream in(path, std::ios::binary);
      if (!in) { console.Print("cannot read " + path.string()); return 0; }
      std::stringstream ss;
      ss << in.rdbuf();
      const std::string fileBytes = ss.str();
      xs::demo::sav::SourceSaveGame native;
      std::string lerr;
      const std::vector<uint8_t> raw(fileBytes.begin(), fileBytes.end());
      const bool nativeOk = xs::demo::sav::ParseSaveGame(raw, native, &lerr);
      xs::demo::SaveFile s;
      xs::demo::PlayerRuntime pr;
      bool payloadOk = false;
      bool playerFields = false;
      bool physicsFields = false;
      xs::demo::PhysProps::PhysicsSnapshot physics;
      if (nativeOk) {
        for (const xs::demo::sav::SourceEntity& e : native.entities) {
          if (e.table.classname == "xs_player_state") {
            playerFields = xs::demo::LoadPlayerStateEntity(e, s, pr);
            payloadOk = playerFields;
          } else if (e.table.classname == "xs_physics_state") {
            physicsFields = xs::demo::LoadPhysicsStateEntity(e, physics);
          }
        }
        if (!payloadOk) {
          // compatibility with build 71/72 saves before player fields existed
          const std::string payload = native.globals.String("xs_weapon_npc_payload");
          payloadOk = !payload.empty() && xs::demo::ParseSave(payload, s);
        }
      }
      if (!payloadOk) {
        // old saves written by build <= 70: JSAV + u32 size + XS_SAVE text
        if (!xs::demo::ParseSourceSav(ss.str(), s)) {
          console.Print("bad save file " + path.string());
          if (!lerr.empty()) console.Print(lerr);
          return 0;
        }
      }
      if (!nativeOk && !s.map.empty()) native.header.mapName = s.map;
      if (!s.map.empty() && s.map != app.mapName) {
        console.Print("save is for map " + s.map + ", current map is " + app.mapName);
        return 0;
      }
      health = std::clamp(playerFields ? pr.health : s.health, 0, 100);
      dead = playerFields ? pr.dead : (health <= 0);
      if (playerFields) {
        hasSuit = pr.hasSuit;
        auxPower = pr.auxPower;
        yaw = pr.yaw;
        pitch = pr.pitch;
      }
      weapons.Restore(s.weapons);
      for (xs::npc::Agent& a : npcAgents)
        if (a.prop >= 0) app.physProps.RemoveProp(renderer.get(), a.prop);
      std::vector<int> oldRagdolls;
      for (const xs::npc::Agent& a : npcAgents)
        if (a.ragdoll >= 0) oldRagdolls.push_back(a.ragdoll);
      std::sort(oldRagdolls.begin(), oldRagdolls.end(), std::greater<int>());
      for (int d : oldRagdolls) app.physProps.RemoveRagdoll(renderer.get(), d);
      npcAgents.clear();
      for (xs::npc::Agent a : s.npcs) {
        if (a.model.empty()) a.model = xs::demo::NpcVisual::PreferredModel(a.name);
        if (a.bodyYaw == 0.f) a.bodyYaw = yaw + 180.f;
        a.prop = -1;
        a.propId = nullptr;
        a.reportedDead = a.dead;
        npcAgents.push_back(a);
      }
      size_t restoredEntities = 0;
      if (nativeOk && app.ioWorld && !native.entities.empty()) {
        xs::demo::RestoreEntityWorld(*app.ioWorld, native, /*skipPhysics=*/physicsFields);
        restoredEntities = native.entities.size() - (playerFields ? 1 : 0) - (physicsFields ? 1 : 0);
      }
      bool physicsRestored = false;
      if (physicsFields) physicsRestored = app.physProps.RestorePhysics(physics);
      if (playerFields && player) {
        const float feet[3] = {pr.feet.x, pr.feet.y, pr.feet.z};
        const float vel[3] = {pr.velocity.x, pr.velocity.y, pr.velocity.z};
        player->Teleport(feet);
        player->SetVelocity(vel);
      }
      console.Print("loaded " + path.string());
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[save] loaded %s (health %d, current %s, %zu npcs, %zu entities, "
                    "%zu props/%zu ragdolls/%zu constraints restored=%d)\n",
                    path.c_str(), health, weapons.Current() ? weapons.Current()->cls.c_str() : "(none)",
                    npcAgents.size(), restoredEntities, physics.props.size(), physics.ragdolls.size(),
                    physics.constraints.size(), (int)physicsRestored);
      return 0;
    }
    if (cmd == "impulse") {
      const int n = args.empty() ? 0 : std::atoi(args[0].c_str());
      if (n == 100) {  // the flashlight (needs a walking player with the suit)
        if (player && (flashlightOn || (hasSuit && auxPower > 0.f))) setFlashlight(!flashlightOn);
      } else if (n == 101) {  // the suit, weapons and full ammunition (Source's cheat impulse)
        hasSuit = true;
        weapons.GiveAll();
        console.Print("all weapons and ammunition");
      }
      return 0;
    }
    char buf[320];
    if (cmd == "quit" || cmd == "exit") return 1;
    if (cmd == "help") {
      if (args.empty()) {
        console.Print("commands: help find cvarlist clear echo exec toggle host_writeconfig");
        console.Print("          pos setpos noclip god fps triggers map changelevel quit");
        console.Print("          play screenshot status sysinfo version kill respawn firstperson");
        console.Print("          thirdperson restart reload bind unbind unbindall bindlist");
        console.Print("Type a name and press Tab to complete. Up and Down show the history.");
        console.Print("help <name> describes a command or a variable.");
        return 0;
      }
      if (const xs::demo::CVar* v = cvars.Find(args[0])) {
        printDescription(*v);
        return 0;
      }
      for (const char* c : kCommands)
        if (args[0] == c) {
          console.PrintHighlight("\"" + args[0] + "\"");
          return 0;
        }
      console.Print("help:  no cvar or command named " + args[0]);
      return 0;
    }
    if (cmd == "find") {
      // Source: every command/variable whose name or help holds the text
      if (args.empty()) {
        console.Print("Usage:  find <string>");
        return 0;
      }
      const std::string text = xs::kv::ToLower(args[0]);
      for (const char* c : kCommands)
        if (std::string(c).find(text) != std::string::npos) console.PrintHighlight("\"" + std::string(c) + "\"");
      for (const xs::demo::CVar* v : cvars.All())
        if (v->name.find(text) != std::string::npos || xs::kv::ToLower(v->help).find(text) != std::string::npos)
          printDescription(*v);
      return 0;
    }
    if (cmd == "cvarlist") {
      // Source CvarList: the sorted variables and commands, "name : value :
      // flags : help", optionally only the names starting with a prefix
      const std::string partial = args.empty() ? std::string() : xs::kv::ToLower(args[0]);
      std::vector<std::pair<std::string, std::string>> rows;
      for (const xs::demo::CVar* v : cvars.All()) {
        if (v->name.compare(0, partial.size(), partial) != 0) continue;
        std::string flags;
        if (v->flags & kCvarArchive) flags += ", a";
        if (v->flags & kCvarCheat) flags += ", cheat";
        std::snprintf(buf, sizeof buf, "%-40s : %-8s : %-16s : %s", v->name.c_str(), v->value.c_str(),
                      flags.c_str(), v->help.c_str());
        rows.push_back({v->name, buf});
      }
      for (const char* c : kCommands) {
        const std::string n = c;
        if (n.compare(0, partial.size(), partial) != 0) continue;
        std::snprintf(buf, sizeof buf, "%-40s : %-8s : %-16s : %s", c, "cmd", "", "");
        rows.push_back({n, buf});
      }
      std::sort(rows.begin(), rows.end());
      console.Print("cvar list");
      console.Print("--------------");
      for (const auto& r : rows) console.Print(r.second);
      console.Print("--------------");
      std::snprintf(buf, sizeof buf,
                    partial.empty() ? "%3zu total convars/concommands" : "%3zu convars/concommands for [%s]",
                    rows.size(), partial.c_str());
      console.Print(buf);
      return 0;
    }
    if (cmd == "clear") {
      console.Clear();
      return 0;
    }
    if (cmd == "echo") {
      console.Print(joined(args));
      return 0;
    }
    if (cmd == "exec") {
      if (args.empty()) {
        console.Print("usage: exec <file>");
        return 0;
      }
      // a path as typed, or a file in the game folder
      const std::string file = args[0];
      const bool ok = execFile(file) || (!gameDir.empty() && execFile(gameDir + "/" + file));
      if (!ok) console.Print("cannot open " + file);
      return 0;
    }
    if (cmd == "toggle") {
      xs::demo::CVar* v = args.empty() ? nullptr : cvars.Find(args[0]);
      if (!v) {
        console.Print("usage: toggle <variable>");
        return 0;
      }
      const std::string err = cvars.Set(v->name, v->value == "0" ? "1" : "0");
      if (!err.empty()) console.Print(err);
      return 0;
    }
    if (cmd == "host_writeconfig") {
      console.Print(writeConfig() ? "config written: " + configPath()
                                  : "cannot write " + configPath());
      return 0;
    }
    if (cmd == "play") {
      if (args.empty()) {
        console.Print("usage: play <file.wav>   (a path, or a file in the game's sound folder)");
        return 0;
      }
      if (gameSound.PlayLocal(args[0])) {  // a soundscript or a file under sound/
        console.Print("playing " + args[0]);
        return 0;
      }
      if (!audioOk) {
        console.Print("no audio output: " + audioErr);
        return 0;
      }
      // the path as typed, then the game's sound folder
      std::vector<std::string> tries = {args[0]};
      if (!gameDir.empty()) {
        tries.push_back(gameDir + "/" + args[0]);
        tries.push_back(gameDir + "/sound/" + args[0]);
      }
      std::string lastErr;
      for (const std::string& file : tries) {
        std::vector<float> samples;
        if (xs::demo::LoadWavStereo(file, audioRate, samples, &lastErr)) {
          mixer.Play(std::move(samples));
          console.Print("playing " + file);
          return 0;
        }
      }
      console.Print(lastErr);
      return 0;
    }
    if (cmd == "pos") {
      std::snprintf(buf, sizeof buf, "eye %.1f %.1f %.1f  yaw %.1f pitch %.1f", camPos[0],
                    camPos[1], camPos[2], yaw, pitch);
      console.Print(buf);
      return 0;
    }
    if (cmd == "leaf") {
      const int li = xs::FindLeaf(app.world, xs::Vec3(camPos[0], camPos[1], camPos[2]));
      if (li < 0) {
        console.Print("eye is outside the BSP tree (no leaf)");
      } else {
        const xs::Leaf& l = app.world.leaves[(size_t)li];
        std::snprintf(buf, sizeof buf, "leaf %d: area %d cluster %d flags 0x%02x "
                      "(sky%s%s)", li, l.area, l.cluster, l.flags,
                      (l.flags & 0x01) ? " 3d" : "", (l.flags & 0x04) ? " 2d" : "");
        console.Print(buf);
      }
      return 0;
    }
    if (cmd == "portal") {  // the areaportals' run-time state at the eye
      const xs::Vec3 eye(camPos[0], camPos[1], camPos[2]);
      uint8_t ab[32], pb[24];
      const bool portalOn = cvars.Int("r_areaportals") != 0;
      app.areaPortals.Compute(eye, portalOn, 1.f, ab, pb);
      int areas = 0, portals = 0;
      for (int i = 0; i < 32; i++)
        for (int b = 0; b < 8; b++) areas += (ab[i] >> b) & 1;
      for (int i = 0; i < 24; i++)
        for (int b = 0; b < 8; b++) portals += (pb[i] >> b) & 1;
      const int li = xs::FindLeaf(app.world, eye);
      const int area = li >= 0 ? app.world.leaves[(size_t)li].area : -1;
      std::snprintf(buf, sizeof buf,
                    "area %d (leaf %d): %d/%d areas visible [%02x%02x%02x%02x], "
                    "%d portals open; vis faces %d; portal 10 %s",
                    area, li, areas, app.world.areaCount, ab[3], ab[2], ab[1], ab[0], portals,
                    app.worldVis.VisibleFaces(), app.areaPortals.IsOpen(10) ? "open" : "closed");
      console.Print(buf);
      if (li >= 0) {
        for (const xs::AreaPortal& p : app.world.areaPortals) {
          if (p.area != area) continue;
          const float d = p.normal.Dot(eye) - p.dist;
          std::snprintf(buf, sizeof buf, "  portal %d -> area %d: plane %.1f, state %d",
                        p.key, p.otherArea, d, (int)app.areaPortals.IsOpen((int)p.key));
          console.Print(buf);
        }
      }
      return 0;
    }
    if (cmd == "window") {  // the window brushes' fade at the eye
      const xs::Vec3 eye(camPos[0], camPos[1], camPos[2]);
      for (const auto& win : app.areaPortals.Windows()) {
        if (win.portal < 0) continue;
        std::snprintf(buf, sizeof buf,
                      "window portal %d model *%d target '%s' bounds %d [%.0f %.0f %.0f]-[%.0f %.0f %.0f] "
                      "fade %.0f..%.0f limit %.2f blend %.2f", win.portal, win.model,
                      win.target.c_str(), (int)win.hasBounds,
                      win.mins.x, win.mins.y, win.mins.z, win.maxs.x, win.maxs.y, win.maxs.z,
                      win.fadeStart, win.fadeDist,
                      win.translucencyLimit, app.areaPortals.WindowBlend(win.model, eye, 1.f));
        console.Print(buf);
      }
      return 0;
    }
    if (cmd == "noclip") {
      if (cvars.Int("sv_cheats") == 0) {
        console.Print("noclip can only be used with sv_cheats 1");
      } else if (!player) {
        console.Print("noclip: this map has no walking player (play mode is off)");
      } else {
        setNoclip(!flyMode);
      }
      return 0;
    }
    if (cmd == "god") {
      if (cvars.Int("sv_cheats") == 0) {
        console.Print("Can't use cheat command god in multiplayer, unless the server has sv_cheats set to 1.");
      } else {
        godMode = !godMode;
        console.Print(godMode ? "godmode ON" : "godmode OFF");
      }
      return 0;
    }
    if (cmd == "fps") {
      const std::string err = cvars.Set("cl_showfps", showFps() ? "0" : "1");
      if (!err.empty()) console.Print(err);
      console.Print(showFps() ? "fps counter on" : "fps counter off");
      return 0;
    }
    if (cmd == "triggers") {
      if (changelevels.empty()) console.Print("no changelevel triggers on this map");
      for (const Changelevel& c : changelevels) {
        char tb[300];
        const bool wall = (c.spawnflags & kChangelevelChapter) && !arrivedByTransition;
        std::snprintf(tb, sizeof tb, "-> %s  landmark %s  box (%.0f %.0f %.0f)..(%.0f %.0f %.0f)%s",
                      c.target.c_str(), c.landmark.c_str(), c.mins.x, c.mins.y, c.mins.z,
                      c.maxs.x, c.maxs.y, c.maxs.z,
                      (c.spawnflags & kChangelevelNoTouch) ? "  [map logic only]"
                      : wall                               ? "  [chapter: closed]"
                                                           : "");
        console.Print(tb);
      }
      return 0;
    }
    if (cmd == "setpos") {
      if (args.size() != 3) {
        console.Print("usage: setpos <x> <y> <z>   (eye position)");
        return 0;
      }
      const float x = std::stof(args[0]), y = std::stof(args[1]), z = std::stof(args[2]);
      camPos[0] = x;
      camPos[1] = y;
      camPos[2] = z;
      if (player) {
        const float feet[3] = {x, y, z - xs::play::SourceUnits::kEyeHeight};
        player->Teleport(feet);
      }
      console.Print("position set");
      return 0;
    }
    if (cmd == "setang") {
      if (args.empty() || args.size() > 3) {
        console.Print("usage: setang <pitch> <yaw> [roll]   (the cl_showpos angles)");
        return 0;
      }
      pitch = std::stof(args[0]);
      yaw = std::stof(args[1]);
      // roll is not drawn (Source's view roll is a viewpunch artefact only)
      console.Print("angles set");
      return 0;
    }
    if (cmd == "map" || cmd == "changelevel") {
      if (args.empty()) {
        console.Print(cmd == "map" ? "usage: map <name>   (a .bsp in the same folder; a new game)"
                                   : "usage: changelevel <name> [landmark]");
        return 0;
      }
      pendingMap = args[0];
      pendingLandmark.clear();
      // Menu state is closed at the frame's pending-map handoff below, after
      // the menu variables have been initialized; this command handler runs
      // before that UI state is declared.
      // Source: `changelevel map landmark` is a transition, the player keeps its
      // place relative to the landmark; `map` (or no landmark) starts fresh
      if (cmd == "changelevel" && args.size() >= 2) {
        float lm[3];
        if (findEntityOrigin("info_landmark", args[1], lm)) {
          float feet[3] = {camPos[0], camPos[1], camPos[2] - xs::play::SourceUnits::kEyeHeight};
          if (player) player->Feet(feet);
          for (int k = 0; k < 3; k++) pendingOffset[k] = feet[k] - lm[k];
          if (player) player->Velocity(pendingVelocity);
          pendingLandmark = args[1];
        } else {
          console.Print("landmark not found on this map: " + args[1] + " (spawn point)");
        }
      }
      return 0;
    }
    if (cmd == "restart" || cmd == "reload") {
      // the same map again (Source's reload); done through the pending map, so
      // the current frame is completed first
      pendingMap = std::filesystem::path(mapPath).stem().string();
      return 0;
    }
    if (cmd == "version") {
#ifndef XS_BUILD_NUMBER
#define XS_BUILD_NUMBER 0
#endif
      {
        char vb[96];
        std::snprintf(vb, sizeof vb, "XSource Engine, protocol version 24, build %04d", XS_BUILD_NUMBER);
        console.Print(vb);
      }
      console.Print("an open Source-format-compatible engine");
      console.Print("License: MIT OR Apache-2.0 (see LICENSE)");
      console.Print("map formats: VBSP v17-v21 | packages: VPK v1/v2 | textures: VTF 7.0-7.5");
      console.Print("renderer: " + apiName + " | physics: Box3D (xphysics shim)");
      return 0;
    }
    if (cmd == "sysinfo") {
      for (const std::string& line : xs::sys::DescribeLines(sysInfo)) console.Print(line);
      return 0;
    }
    if (cmd == "status") {
      char hn[128] = "localhost";
#ifdef _WIN32
      DWORD hnLen = (DWORD)sizeof hn;
      if (!GetComputerNameA(hn, &hnLen)) std::strcpy(hn, "localhost");
#else
      if (gethostname(hn, sizeof hn - 1) != 0) std::strcpy(hn, "localhost");
#endif
      console.Print(std::string("hostname: ") + hn);
      console.Print("version : 0.4.0/" __DATE__ " secure (XSource, renderer " + apiName + ")");
      console.Print("udp/ip  : offline build (single player, no network)");
      int edicts = (int)xs::ParseEntityBlock(app.world.entityBlock).size();
      std::snprintf(buf, sizeof buf, "edicts  : %d entities parsed from the map", edicts);
      console.Print(buf);
      if (player && !flyMode) {
        float feet[3], vel[3];
        player->Feet(feet);
        player->Velocity(vel);
        std::snprintf(buf, sizeof buf,
                      "map     : %s at: (%.1f, %.1f, %.1f) feet, speed %.1f",
                      std::filesystem::path(mapPath).stem().string().c_str(), feet[0],
                      feet[1], feet[2], std::sqrt(vel[0] * vel[0] + vel[1] * vel[1]));
      } else {
        std::snprintf(buf, sizeof buf, "map     : %s at: (%.1f, %.1f, %.1f) eye (fly mode)",
                      std::filesystem::path(mapPath).stem().string().c_str(), camPos[0],
                      camPos[1], camPos[2]);
      }
      console.Print(buf);
      return 0;
    }
    if (cmd == "screenshot") {
      if (apiName != "opengl") {
        console.Print("screenshot: not implemented on " + apiName + " yet");
        return 0;
      }
      std::string name;
      if (!args.empty()) {
        name = args[0];
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".ppm") != 0) name += ".ppm";
      } else {
        // the next free numbered shot file (Source saves shot00.NNN)
        std::error_code ec;
        std::filesystem::create_directories("screenshots", ec);
        for (int n = 0; n < 100000; n++) {
          char nm[64];
          std::snprintf(nm, sizeof nm, "screenshots/shot%03d.ppm", n);
          if (!std::filesystem::exists(nm, ec)) {
            name = nm;
            break;
          }
        }
        if (name.empty()) console.Print("screenshot: no free file name");
      }
      if (!name.empty()) wantShot = name;  // captured at the end of this frame
      return 0;
    }
    if (cmd == "kill") {  // Source: the player dies (the death sequence follows)
      if (player && !dead && damagePlayer) {
        const bool g = godMode;
        godMode = false;
        damagePlayer((float)health + 1000.f);
        godMode = g;
      }
      return 0;
    }
    if (cmd == "respawn") {
      respawnAtSpawn();
      health = 100;
      dead = false;
      return 0;
    }
    if (cmd == "firstperson") {
      thirdPerson = false;
      console.Print("firstperson");
      return 0;
    }
    if (cmd == "thirdperson") {
      if (cvars.Int("sv_cheats") == 0) {
        console.Print("thirdperson can only be used with sv_cheats 1");
      } else if (!player || flyMode) {
        console.Print("thirdperson follows the walking player (walk mode is off)");
      } else {
        thirdPerson = true;
        console.Print("thirdperson (cam_idealdist)");
      }
      return 0;
    }
    if (cmd == "bind") {
      if (args.empty() || args.size() == 1) {
        console.Print("usage: bind <key> <command...>   (bind p screenshot)");
        for (const std::string& l : binds.List()) console.Print("  " + l);
        return 0;
      }
      const int key = xs::demo::KeyFromName(args[0]);
      if (key < 0) {
        console.Print("unknown key name: " + args[0]);
        return 0;
      }
      binds.Bind(key, joinedFrom(args, 1));
      // Source: a successful bind prints nothing
      return 0;
    }
    if (cmd == "unbind") {
      if (args.size() != 1) {
        console.Print("usage: unbind <key>");
        return 0;
      }
      const int key = xs::demo::KeyFromName(args[0]);
      if (key < 0) console.Print("unknown key name: " + args[0]);
      else console.Print(binds.Unbind(key) ? "unbound " + args[0] : args[0] + " was not bound");
      return 0;
    }
    if (cmd == "unbindall") {
      binds.UnbindAll();
      // Source: unbindall prints nothing
      return 0;
    }
    if (cmd == "bindlist") {
      const std::vector<std::string> lines = binds.List();
      if (lines.empty()) console.Print("no bindings");
      for (const std::string& l : lines) console.Print(l);
      return 0;
    }
    // a variable: its name shows the value, "name value" sets it
    if (const xs::demo::CVar* v = cvars.Find(cmd)) {
      if (args.empty()) {
        printDescription(*v);
      } else {
        const std::string before = v->value;
        const std::string err = cvars.Set(v->name, joined(args));
        if (!err.empty()) console.Print(err);
        else if ((v->flags & xs::demo::kCvarNotify) && v->value != before)
          console.Print("Server cvar \"" + v->name + "\" changed to " + v->value);
      }
      return 0;
    }
    return -1;
  };
  // the archived settings of the last session
  if (execFile(configPath())) std::printf("[demo] config loaded: %s\n", configPath().c_str());
  runBuffer();  // the archived settings apply before the window is made
  // -threads N is a launch parameter: Source's command line wins over the
  // archived config (which may still hold xsource_mcore 1 from an old session)
  if (threadsOverride > 0) cvars.Set("xsource_mcore", std::to_string(threadsOverride));
  // Build 0047 changed r_taa_blend from "current-frame weight" to "history
  // weight". An archived 0.1 from the old build is clamped to the new minimum
  // 0.5 while loading, so 0.5 is the old value too: migrate it once to 0.9.
  if (cvars.Float("r_taa_blend") <= 0.5f) cvars.Set("r_taa_blend", "0.9");
  // no bindings saved yet: the game's cfg/config_default.cfg (Source runs it when
  // the user has no config), else the same HL2 defaults built in
  if (binds.All().empty()) {
    std::vector<uint8_t> bytes;
    bool fromGame = app.sourceMaterials &&
                    app.sourceMaterials->Files().ReadFile("cfg/config_default.cfg", bytes);
    std::string text = fromGame ? std::string(bytes.begin(), bytes.end())
                                : std::string(
        "bind \"`\" \"toggleconsole\"\nbind \"w\" \"+forward\"\nbind \"s\" \"+back\"\n"
        "bind \"a\" \"+moveleft\"\nbind \"d\" \"+moveright\"\nbind \"SPACE\" \"+jump\"\n"
        "bind \"CTRL\" \"+duck\"\nbind \"e\" \"+use\"\nbind \"ALT\" \"+walk\"\n"
        "bind \"SHIFT\" \"+speed\"\nbind \"MOUSE1\" \"+attack\"\nbind \"MOUSE2\" \"+attack2\"\n"
        "bind \"f\" \"impulse 100\"\n");
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      std::string c;
      std::vector<std::string> a;
      xs::demo::ParseLine(line, c, a);
      if (c.empty() || c.compare(0, 2, "//") == 0) continue;
      if (c == "bind_mac" || c == "unbind_mac") continue;  // the Mac variants
      runCommand(c, a);
    }
    std::printf("[demo] default bindings: %s (%zu keys)\n",
                fromGame ? "cfg/config_default.cfg" : "built in", binds.All().size());
  }
  for (const std::string& line : startCommands) cbuf.AddText(line);  // the +commands of the command line
  runBuffer();
  if (!apiArg.empty()) cvars.Set("r_api", apiName);  // --api, or its safe fallback
  double fpsTime = xs::platform::TimeSeconds();
  int fpsFrames = 0;
  double fpsShown = 0.0;
  double fpsLastReal = xs::platform::TimeSeconds();
  float fpsAvg = -1.f;
  int fpsLow = 0, fpsHigh = 0;
  // cl_showpos (2): the fly mode speed comes from the camera delta
  float prevCam[3] = {0.f, 0.f, 0.f};
  bool hasPrevCam = false;
  double tPrev = xs::platform::TimeSeconds();
  // headless test hook: XS_QUIT_AFTER=<seconds> forces clean exit (used by CI)
  const char* quitAfter = std::getenv("XS_QUIT_AFTER");
  const double quitLimit = quitAfter ? std::atof(quitAfter) : 0.0;
  double tStart = tPrev;
  bool printedSec = false;

  // start menu: the game's own menu (its GameMenu.res / gamemenu.res, labels from
  // its gameui tokens, title from gameinfo.txt or liblist.gam). It opens with --menu
  // or on a no-map launch, and with Esc during the game.
  enum class MenuPage { Main, Chapters, Options, Game, Video, Audio, Games };
  bool menuOpen = startMenu;
  // the menu's title lines: gameinfo "title"/"title2" (ModInfo GetGameTitle)
  std::string gameTitle1, gameTitle2;
  auto loadGameTitles = [&]() {
    gameTitle1.clear();
    gameTitle2.clear();
    std::ifstream gi(std::filesystem::path(gameDir.empty() ? "." : gameDir) / "gameinfo.txt");
    std::stringstream ss;
    ss << gi.rdbuf();
    std::vector<xs::kv::Node> top;
    if (xs::kv::Parse(ss.str(), top))
      if (const xs::kv::Node* info = xs::kv::Find(top, "GameInfo")) {
        if (const xs::kv::Node* t = xs::kv::Find(info->children, "title")) gameTitle1 = t->value;
        if (const xs::kv::Node* t = xs::kv::Find(info->children, "title2")) gameTitle2 = t->value;
      }
  };
  loadGameTitles();
  bool consoleOpenedUI = false;  // the console brought the GameUI up (it hides with it)
  float backdropAlpha = 0.f;     // the BasePanel's m_flBackgroundFillAlpha
  bool menuInGame = false;  // false: main menu, true: opened from the game
  bool windowFocused = true;  // the window has the keyboard focus (focus events)
  bool focusMuted = false;    // snd_mute_losefocus mutes while the window is out
  int lastDspRoom = -1;       // the dsp_room cvar's last value (SOUNDDIAG printing)
  setConsole = [&](bool open) {
    if (open == console.open) return;
    console.open = open;
    if (open) {
      if (!menuOpen) {
        menuOpen = true;
        menuInGame = player != nullptr && !inBackgroundLevel;
        consoleOpenedUI = true;
        xs::platform::SetMouseCapture(false);
      }
    } else if (consoleOpenedUI) {
      consoleOpenedUI = false;
      if (!inBackgroundLevel) {
        menuOpen = false;
        xs::platform::SetMouseCapture(true);
      }
    }
  };
  MenuPage menuPage = MenuPage::Main;
  int menuSel = 0;
  bool menuArmed = false;      // an item is armed (hovered or picked by the keys)
  bool menuMouseDown = false;  // the left button held over the armed item
  int menuCursorX = 0, menuCursorY = 0;  // absolute mouse cursor (the menu)
  xs::platform::SetMouseCapture(!menuOpen);  // the menu needs the free cursor
  xs::demo::GameMenuInfo gameMenu;
  if (!xs::demo::LoadGameMenu(gameProbe, gameDir, gameMenu, languageName) &&
      !xs::demo::LoadGameMenu(gameDir, gameMenu, languageName)) {
    // no game files: a plain menu
    gameMenu.title = "XSOURCE";
    gameMenu.entries = {{"NEW GAME", "OpenNewGameDialog"},
                        {"OPTIONS", "OpenOptionsDialog"},
                        {"QUIT", "Quit"}};
  }
  // the main menu's music: Source's GameUI runs `play *#ui/gamestartupN.mp3`
  // on the main menu — a dry-mix music sound, one of the shipped tracks
  if (startMenu && app.sourceMaterials && menuMusic == 0) {
    gameSound.SetFiles(&app.sourceMaterials->Files());  // menu-only: not set yet
    const std::vector<std::string> tracks = app.sourceMaterials->Files().ListFiles("sound/ui/gamestartup");
    if (!tracks.empty()) {
      std::mt19937 rng{(unsigned)std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count()};
      const std::string& pickTrack = tracks[rng() % tracks.size()];
      // PlayMusic wants the path without sound/ (the engine adds it, as the
      // console's `play *#ui/gamestartupN.mp3` does)
      menuMusic = gameSound.PlayMusic(pickTrack.compare(0, 6, "sound/") == 0 ? pickTrack.c_str() + 6 : pickTrack.c_str());
      if (menuMusic) std::printf("[sound] menu music: %s\n", pickTrack.c_str());
    }
  }
  // The New Game dialog's chapter list (gameui NewGameDialog: it scans the
  // game's cfg/chapterN.cfg files, sorts them 1 < 9a < 10, and starts the
  // chapter's first map). Each file holds `map <mapname>`; the localized
  // chapter titles live inside the game's VPKs, so the fallback label here is
  // "Chapter N". A build without a game dir keeps the map list of the maps
  // folder instead.
  struct Chapter {
    std::string name;      // the file's number part: "1", "9a", ...
    std::string label;
    std::string map;       // the `map` line of the cfg
  };
  std::vector<Chapter> chapters;
  std::vector<std::string> chapterMaps;  // fallback: every map of the folder
  auto loadChapters = [&]() {
    chapters.clear();
    chapterMaps.clear();
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const auto& ent : fs::directory_iterator(fs::path(mapPath).parent_path(), ec))
      if (ent.path().extension() == ".bsp") chapterMaps.push_back(ent.path().stem().string());
    std::sort(chapterMaps.begin(), chapterMaps.end());
    const fs::path cfgDir =
        fs::path(gameDir.empty() ? std::string(".") : gameDir) / "cfg";
    for (const auto& ent : fs::directory_iterator(cfgDir, ec)) {
      const std::string fn = ent.path().filename().string();
      if (fn.rfind("chapter", 0) != 0 || ent.path().extension() != ".cfg") continue;
      std::ifstream f(ent.path());
      std::string line, m;
      while (std::getline(f, line)) {
        if (line.rfind("map ", 0) == 0) {
          m = line.substr(4);
          while (!m.empty() && (m.back() == '\r' || m.back() == ' ')) m.pop_back();
        }
      }
      if (m.empty()) continue;
      Chapter c;
      c.name = fn.substr(7, fn.size() - 11);  // without "chapter" / ".cfg"
      c.map = m;
      c.label = "Chapter " + c.name;  // the tokens of titles.txt are in the VPKs
      chapters.push_back(std::move(c));
    }
    // ChapterSortFunc (gameui/NewGameDialog.cpp): the numeral first, then the
    // letter suffix, so chapter1 < chapter9a < chapter10
    auto chapterKey = [](const std::string& s) {
      int num = 0;
      size_t i = 0;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        num = num * 10 + (s[i] - '0');
        i++;
      }
      return std::pair<int, std::string>(num, s.substr(i));
    };
    std::sort(chapters.begin(), chapters.end(), [&](const Chapter& a, const Chapter& b) {
      return chapterKey(a.name) < chapterKey(b.name);
    });
  };
  loadChapters();
  auto upper = [](std::string t) {
    for (char& c : t) c = (char)std::toupper((unsigned char)c);  // ASCII only
    return t;
  };
  // Installed games for the main menu's CHANGE GAME page (filled below, once
  // the localization and the game's own menu are loaded).
  std::vector<xs::demo::InstalledGame> installedGames;
  // the game's entries for the menu being shown
  auto visibleEntries = [&]() {
    std::vector<xs::demo::GameMenuEntry> out;
    for (const xs::demo::GameMenuEntry& e : gameMenu.entries) {
      if (menuInGame && e.mainOnly) continue;
      if (e.hiddenInSingleplayer) continue;
      if (!menuInGame && e.inGame) continue;
      out.push_back(e);
    }
    return out;
  };
  // the settings pages (settings.hpp): their key, the page above them, the header
  auto settingsPage = [&]() {
    return menuPage == MenuPage::Options || menuPage == MenuPage::Game ||
           menuPage == MenuPage::Video || menuPage == MenuPage::Audio;
  };
  auto pageKey = [&]() -> std::string {
    switch (menuPage) {
      case MenuPage::Game: return "game";
      case MenuPage::Video: return "video";
      case MenuPage::Audio: return "audio";
      default: return "options";
    }
  };
  auto parentPage = [&]() {
    return (menuPage == MenuPage::Game || menuPage == MenuPage::Video ||
            menuPage == MenuPage::Audio)
               ? MenuPage::Options
               : MenuPage::Main;
  };
  // Source "disconnect": the game ends, the main menu comes back over the
  // background level; the engine stays up
  disconnectGame = [&]() {
    if (inBackgroundLevel) return;
    std::string bg = "background01";
    xs::source::MaterialResolver files;
    std::vector<uint8_t> b;
    if (files.OpenGame(gameDir) && files.Files().ReadFile("scripts/ChapterBackgrounds.txt", b)) {
      std::vector<xs::kv::Node> nodes;
      if (xs::kv::Parse(std::string(b.begin(), b.end()), nodes) && !nodes.empty() && nodes[0].isBlock)
        if (const xs::kv::Node* c = xs::kv::Find(nodes[0].children, "1")) bg = c->value;
    }
    userPaused = false;
    flashlightOn = false;
    setFlashlight(false);
    if (!SwitchToMap(bg, "", nullptr, false)) return;
    inBackgroundLevel = true;
    playMode = false;
    flyMode = true;
    setupBackgroundView();
    if (console.open) { console.open = false; consoleOpenedUI = false; }
    menuOpen = true;
    menuInGame = false;
    menuPage = MenuPage::Main;
    menuSel = 0;
    xs::platform::SetMouseCapture(false);
  };
  // activates the selected menu row (Enter and the mouse click both)
  auto menuActivate = [&]() {
    gameSound.PlayLocal("ui/buttonclickrelease.wav");
    const std::vector<xs::demo::GameMenuEntry> entries = visibleEntries();
    if (menuPage == MenuPage::Chapters) {
      const int rows = chapters.empty() ? (int)chapterMaps.size() : (int)chapters.size();
      if (menuSel < rows) {
        playMode = true;  // a New Game visit starts the walking player
        const std::string map = chapters.empty() ? chapterMaps[(size_t)menuSel]
                                                 : chapters[(size_t)menuSel].map;
        changeLevel(map);
        pendingLandmark.clear();
        pendingOffset[0] = pendingOffset[1] = pendingOffset[2] = 0.f;
        // the chapter is running: back to the game (like the dialog's StartGame)
        menuOpen = false;
        menuInGame = true;
        xs::platform::SetMouseCapture(true);
      } else {
        menuPage = MenuPage::Main;
        menuSel = 0;
      }
    } else if (menuPage == MenuPage::Games) {
      if (menuSel >= 0 && menuSel < (int)installedGames.size()) {
        const xs::demo::InstalledGame& game = installedGames[(size_t)menuSel];
        if (game.current) {
          console.Print(game.label + " is already active");
        } else if (openChangeGame) {
          openChangeGame(game.dir, game.label);
        }
      } else {
        menuPage = MenuPage::Main;
        menuSel = 0;
      }
    } else if (settingsPage()) {
      // the BACK row (the last one)
      menuPage = parentPage();
      menuSel = 0;
    } else if (menuSel < (int)entries.size()) {
      const std::string cmd = entries[(size_t)menuSel].command;
      if (cmd == "ResumeGame") {
        menuOpen = false;
        xs::platform::SetMouseCapture(true);
      } else if (cmd == "Disconnect") {
        if (disconnectGame) disconnectGame();
      } else if (cmd == "OpenNewGameDialog") {
        if (openNewGame) openNewGame();
      } else if (cmd == "OpenOptionsDialog") {
        if (openOptions) openOptions();
      } else if (cmd == "ChangeGame") {
        installedGames = xs::demo::DiscoverGames(executableDir.string(), gameDir);
        menuPage = MenuPage::Games;
        menuSel = 0;
        menuArmed = false;
      } else if (cmd == "Quit") {
        if (openQuit) openQuit();
        else running = false;
      } else {
        // the game's other dialogs (load, save, commentary, ...) are not built yet
        std::printf("[demo] menu: %s is not available yet\n", cmd.c_str());
        console.Print(cmd + ": not available yet");
      }
    }
  };
  auto menuItems = [&]() -> std::vector<std::string> {
    std::vector<std::string> out;
    if (menuPage == MenuPage::Chapters) {
      if (!chapters.empty()) {
        for (const Chapter& c : chapters) out.push_back(c.label);
      } else {
        for (const std::string& m : chapterMaps) out.push_back(upper(m));
      }
      out.push_back("BACK");
    } else if (menuPage == MenuPage::Games) {
      for (const xs::demo::InstalledGame& game : installedGames)
        out.push_back((game.current ? "* " : "") + game.label);
      out.push_back("BACK");
    } else if (settingsPage()) {
      for (const xs::demo::SettingRow& row : xs::demo::SettingsPage(pageKey(), vulkanUsable))
        out.push_back(xs::demo::RowText(row, cvars));
      out.push_back("BACK");
    } else {
      for (const xs::demo::GameMenuEntry& e : visibleEntries()) out.push_back(e.label);
    }
    return out;
  };
  // a row's action from the menu: a page to open, the config save, the test sound
  auto runSettingsAction = [&](const std::string& action) {
    if (action.empty()) return;
    if (action.compare(0, 5, "page:") == 0) {
      const std::string key = action.substr(5);
      menuPage = key == "game"    ? MenuPage::Game
                 : key == "video" ? MenuPage::Video
                 : key == "audio" ? MenuPage::Audio
                                  : MenuPage::Options;
      menuSel = 0;
    } else if (action == "save") {
      console.Print(writeConfig() ? "settings saved" : "cannot save settings");
    } else if (action == "testsound") {
      if (audioOk) {
        mixer.Play(xs::demo::ToneStereo(audioRate, 440.f, 0.6f, 0.3f));
      } else {
        console.Print("no audio output: " + audioErr);
      }
    }
  };
  // fonts from the game's own resource folder: the title uses the game's logo font
  // (halflife2.ttf), the entries use the game's body font (dejavusans.ttf); both
  // fall back to the HUD font when the install does not ship them
  auto findGameFile = [&](const char* name) -> std::string {
    namespace fs = std::filesystem;
    const fs::path gd(gameDir.empty() ? std::string(".") : gameDir);
    const fs::path cands[] = {gd / "resource" / name,
                              gd.parent_path() / "hl2" / "resource" / name};
    for (const fs::path& c : cands) {
      std::error_code ec;
      if (fs::exists(c, ec)) return c.string();
    }
    return std::string();
  };
  std::string titleFont, bodyFont;
  auto loadFontFiles = [&]() {
    titleFont = findGameFile("halflife2.ttf");
    bodyFont = findGameFile("dejavusans.ttf");
    if (titleFont.empty()) titleFont = fontFile;
    if (bodyFont.empty()) bodyFont = fontFile;
  };
  loadFontFiles();
  // the menu pictures come from the game's files (a Source game's materials)
  xs::demo::MenuArt backdrop, logo;
  xs::source::MaterialResolver menuMaterials;
  auto loadMenuArt = [&]() {
    backdrop.Reset();
    logo.Reset();
    if (!gameDir.empty()) {
      std::string merr;
      if (menuMaterials.OpenGame(gameDir, &merr)) {
        backdrop.Load(renderer.get(), menuMaterials,
                      {"console/background01_widescreen", "console/background01"}, 0.4f);
        logo.Load(renderer.get(), menuMaterials, {"vgui/resource/logo_game"}, 1.f);
      }
    }
  };
  loadMenuArt();
  // one scheme font -> a rasterized host: the family's TTF from the mounted
  // game files (FindSchemeFontFile covers the Windows family names), the size
  // and the glow cosmetics (blur/scanlines) from the scheme's entry picked for
  // this screen height; a missing scheme keeps the fallback file at a fixe size
  auto initSchemeFont = [&](xs::text::TextRenderer& host, const char* schemeName,
                            bool proportional, const std::string& fallbackFile,
                            int fallbackPx, int minTall = 0) -> bool {
    xs::ui::HudFont f;
    int px = fallbackPx;
    xs::text::FontOptions fo;
    std::vector<uint8_t> bytes;
    bool schemeFont = xs::ui::ResolveSchemeFont(hudScheme, schemeName, winH, proportional, f) &&
                      !f.family.empty();
    if (schemeFont) {
      px = f.tall;
      fo.blur = f.blur;
      fo.scanlines = f.scanlines;
      fo.dropShadow = f.dropShadow;
      fo.outline = f.outline;
    }
    // some scheme entries have a yres-specific (unscaled) size; the HUD text
    // must stay readable at the current window height
    if (minTall > 0) px = std::max(px, minTall);
    if (schemeFont) {
      std::string fileName;
      if (xs::ui::FindSchemeFontFile(menuMaterials.Files(), f.family, fileName) &&
          menuMaterials.Files().ReadFile("resource/" + fileName, bytes) &&
          host.InitWithBytes(renderer.get(), bytes, px, nullptr, fo))
        return true;
      std::printf("[demo] scheme font %s (%s %dpx) from file: bytes failed -> %s\n",
                  schemeName, f.family.c_str(), px, fileName.c_str());
    }
    if (fallbackFile.empty()) return false;
    return host.Init(renderer.get(), fallbackFile, px, nullptr, fo);
  };
  xs::text::TextRenderer menuText, titleText, digitsText, glowText, smallDigitsText, consoleText;
  xs::text::TextRenderer iconText, iconSelText;  // the weapon icons (HL2 halflife2.ttf glyphs)
  xs::text::TextRenderer crosshairText, quickInfoText, iconSmallText, selNumText, selNameText;
  xs::text::TextRenderer captionText;
  // the flashlight's projected texture of the game (materials/effects/flashlight001.vtf)
  uint32_t flashlightTex = 0;
  auto loadFlashlightTexture = [&]() {
    if (flashlightTex) renderer->DestroyTexture(flashlightTex);
    flashlightTex = 0;
    std::vector<uint8_t> vb;
    xs::vtf::Info vi;
    xs::ImageRgba cookie;
    std::string verr;
    if (menuMaterials.Files().ReadFile("materials/effects/flashlight001.vtf", vb) &&
        xs::vtf::ParseHeader(vb.data(), vb.size(), vi, &verr) &&
        xs::vtf::DecodeHighResMip(vb.data(), vb.size(), vi, 0, 0, 0, cookie, &verr)) {
      flashlightTex = renderer->CreateTexture(cookie);
      renderer->SetFlashlightTexture(flashlightTex);
      std::printf("[demo] flashlight texture: %dx%d\n", cookie.w, cookie.h);
    } else {
      std::printf("[demo] flashlight texture missing (%s): a plain spot\n", verr.c_str());
    }
  };
  loadFlashlightTexture();
  xs::text::TextRenderer conInfoText, fpsText;
  auto initSourceFont = [&](xs::text::TextRenderer& host, const char* name, int fallbackPx) {
    xs::ui::HudFont f;
    std::vector<uint8_t> bytes;
    std::string fileName;
    xs::text::FontOptions fo;
    if (xs::ui::ResolveSchemeFont(sourceScheme, name, winH, false, f)) {
      fo.dropShadow = f.dropShadow;
      fo.outline = f.outline;
      if (xs::ui::FindSchemeFontFile(menuMaterials.Files(), f.family, fileName) &&
          menuMaterials.Files().ReadFile("resource/" + fileName, bytes) &&
          host.InitWithBytes(renderer.get(), bytes, f.tall, nullptr, fo))
        return;
    }
    host.Init(renderer.get(), fontFile, fallbackPx, nullptr, fo);
  };
  // the scheme fonts for this window height; the game rebuilds its font
  // glyphs when the resolution changes (vgui Scheme ReloadFontGlyphs), so
  // the frame loop calls this again after a resize (the fullscreen switch
  // at start-up included): proportional faces scale with height / 480
  auto loadUiFonts = [&]() {
    // the HUD digit faces: HudNumbers draws the crisp additive digits,
    // HudNumbersGlow overlays them while the blur flash lasts, the small face
    // prints the secondary (the reserve) number
    initSchemeFont(digitsText, "HudNumbers", true, titleFont,
                   (int)(32.f * (float)winH / 480.f));
    initSchemeFont(glowText, "HudNumbersGlow", true, titleFont,
                   (int)(32.f * (float)winH / 480.f));
    initSchemeFont(smallDigitsText, "HudNumbersSmall", true, titleFont,
                   (int)(16.f * (float)winH / 480.f));
    // the weapon icons: WeaponIcons (64) and WeaponIconsSelected (64) of the client scheme,
    // the halflife2.ttf glyphs the bucket panel draws
    // (the selected face has the scheme's blur 5 and scanlines 2: the glowing icon)
    initSchemeFont(iconText, "WeaponIcons", true, titleFont, (int)(64.f * (float)winH / 480.f));
    initSchemeFont(iconSelText, "WeaponIconsSelected", true, titleFont, (int)(64.f * (float)winH / 480.f));
    // the crosshair (Crosshairs), the quick info brackets (QuickInfo: HL2crosshairs.ttf),
    // the ammunition icons (WeaponIconsSmall), the selection's numbers and names
    initSchemeFont(crosshairText, "Crosshairs", true, titleFont, (int)(40.f * (float)winH / 480.f));
    initSchemeFont(quickInfoText, "QuickInfo", true, titleFont, (int)(28.f * (float)winH / 480.f));
    initSchemeFont(iconSmallText, "WeaponIconsSmall", true, titleFont, (int)(32.f * (float)winH / 480.f));
    initSchemeFont(selNumText, "HudSelectionNumbers", true, bodyFont,
                   (int)(11.f * (float)winH / 480.f));
    initSchemeFont(selNameText, "HudSelectionText", true, bodyFont,
                   (int)(8.f * (float)winH / 480.f));
    // CHudCloseCaption uses CloseCaption_Normal exactly as the game's
    // clientscheme.res defines it (12 at 480, proportional; yres variants win).
    initSchemeFont(captionText, "CloseCaption_Normal", true, bodyFont,
                   (int)(12.f * (float)winH / 480.f));
    // the console's ConsoleText of SourceScheme.res (Lucida Console -> Liberation
    // Mono on Linux, 14 there), not proportional
    {
      xs::ui::HudFont f;
      std::vector<uint8_t> bytes;
      std::string fileName;
      bool ok = false;
      if (xs::ui::ResolveSchemeFont(sourceScheme, "ConsoleText", winH, false, f) &&
          xs::ui::FindSchemeFontFile(menuMaterials.Files(), f.family, fileName) &&
          menuMaterials.Files().ReadFile("resource/" + fileName, bytes))
        ok = consoleText.InitWithBytes(renderer.get(), bytes, f.tall, nullptr, xs::text::FontOptions{});
      if (!ok) consoleText.Init(renderer.get(), fontFile, 14, nullptr, xs::text::FontOptions{});
      std::printf("[demo] console font: %s %dpx\n", ok ? fileName.c_str() : fontFile.c_str(),
                  ok ? f.tall : 14);
    }
    // the engine's own panels in SourceScheme.res (not proportional): the
    // console's version/map lines (CConPanel: DefaultSmallDropShadow) and the
    // fps meter (CFPSPanel: DefaultFixedOutline)
    initSourceFont(conInfoText, "DefaultSmallDropShadow", 14);
    initSourceFont(fpsText, "DefaultFixedOutline", 14);
    if (!initSchemeFont(menuText, "MenuLarge", true, bodyFont, 30))
      std::printf("[demo] menu font disabled\n");
    if (!initSchemeFont(titleText, "ClientTitleFont", true, titleFont, 64))
      std::printf("[demo] title font disabled\n");
  };
  loadUiFonts();
  int fontsForH = winH;
  // the UI layer: everything on screen (menu, HUD, console) goes through one
  // command list painted in order; the hosts are the glyph pools by size
  xs::text::TextRenderer* uiHosts[xs::demo::fonts::Count] = {
      &text,        &menuText,      &titleText,     &digitsText, &glowText,   &smallDigitsText, &consoleText,
      &iconText,    &iconSelText,   &crosshairText, &quickInfoText, &iconSmallText, &selNumText, &selNameText,
      &conInfoText, &fpsText, &captionText};
  // the scenes' measures of those hosts
  xs::demo::TextMetrics uiMetrics;
  uiMetrics.width = [&uiHosts](int f, const std::string& t) {
    return f >= 0 && f < xs::demo::fonts::Count ? uiHosts[f]->Width(t) : 0.f;
  };
  uiMetrics.lineHeight = [&uiHosts](int f) {
    return f >= 0 && f < xs::demo::fonts::Count ? uiHosts[f]->LineHeight() : 0.f;
  };
  // the client scheme's main menu settings (BaseSettings strings: "Main.Menu.X" ...)
  std::map<std::string, std::string> clientSettings;
  auto loadClientSettings = [&]() {
    clientSettings.clear();
    std::vector<uint8_t> b;
    if (menuMaterials.Files().ReadFile("resource/clientscheme.res", b)) {
      std::vector<xs::kv::Node> top;
      if (xs::kv::Parse(std::string(b.begin(), b.end()), top)) {
        std::function<void(const std::vector<xs::kv::Node>&)> walk = [&](const std::vector<xs::kv::Node>& ns) {
          for (const xs::kv::Node& n : ns) {
            if (!xs::demo::vgui::TagOk(n.tags)) continue;
            if (n.isBlock) { if (xs::kv::ToLower(n.key) != "fonts") walk(n.children); }
            else clientSettings.emplace(xs::kv::ToLower(n.key), n.value);
          }
        };
        walk(top);
      }
    }
  };
  loadClientSettings();
  auto clientNum = [&](const char* k, float def) {
    auto it = clientSettings.find(xs::kv::ToLower(k));
    return it == clientSettings.end() ? def : (float)std::atof(it->second.c_str());
  };
  // --- GameUI dialogs from the game's .res layouts --------------------------
  namespace vg = xs::demo::vgui;
  vg::Localizer uiLoc;
  auto loadLocalization = [&]() {
    // Localizer::Load keeps the first file it sees, so a fresh object is needed
    // when the game directory changes. The selected language is loaded first,
    // English second: a missing token falls back instead of showing "#...".
    uiLoc = vg::Localizer{};
    auto loadTables = [&](const xs::source::GameFileSystem& fs) {
      for (const char* prefix : {"gameui", "hl2", "valve", "vgui"}) {
        uiLoc.Load(fs, "resource/" + std::string(prefix) + "_" + languageName + ".txt");
        if (languageName != "english")
          uiLoc.Load(fs, "resource/" + std::string(prefix) + "_english.txt");
      }
    };
    loadTables(menuMaterials.Files());
    // Episode dirs ship their own VPKs but usually not the full UI tables:
    // fall back to the base HL2 content so labels are not shown raw.
    const std::string gameName = std::filesystem::path(gameDir).filename().string();
    if (gameName != "hl2") {
      xs::source::GameFileSystem baseFs;
      std::string baseErr;
      const std::string baseDir = (executableDir / "hl2").string();
      if (baseFs.OpenGame(baseDir, &baseErr)) loadTables(baseFs);
    }
    // the options' language list shows names in the selected language
    if (cvars.Find("cl_language")) cvars.Set("cl_language", languageName);
  };
  loadLocalization();
  // The game's menu files have no Change Game row; Source adds it in code.
  // The label uses the game's own GameUI token, not a new string.
  auto addChangeGameEntry = [&]() {
    auto it = std::find_if(gameMenu.entries.begin(), gameMenu.entries.end(),
                           [](const xs::demo::GameMenuEntry& e) {
                             return e.command == "ChangeGame";
                           });
    xs::demo::GameMenuEntry entry;
    entry.label = uiLoc.Has("GameUI_GameMenu_ChangeGame")
                      ? uiLoc.Find("#GameUI_GameMenu_ChangeGame")
                      : "CHANGE GAME";
    entry.command = "ChangeGame";
    entry.mainOnly = true;
    entry.order = 95;  // HL2 gamemenu.res: Options is 90, Quit is 100
    if (it == gameMenu.entries.end()) gameMenu.entries.push_back(entry);
    else *it = entry;
    std::stable_sort(gameMenu.entries.begin(), gameMenu.entries.end(),
                     [](const xs::demo::GameMenuEntry& a, const xs::demo::GameMenuEntry& b) {
                       return a.order < b.order;
                     });
  };
  addChangeGameEntry();
  installedGames = xs::demo::DiscoverGames(executableDir.string(), gameDir);
  vg::Dialog optionsDlg, newGameDlg, quitDlg, advDlg, gammaDlg, keyAdvDlg, changeGameDlg,
      languageDlg;
  float gammaBefore = 2.2f;  // the gamma dialog's value when it opened (Close restores it)
  std::map<std::string, std::unique_ptr<xs::demo::MenuArt>> chapterPics;  // the New Game pictures
  int newGameFirst = 0, newGameSel = 0;  // the first visible chapter, the selected one
  const vg::Theme uiTheme{&sourceScheme};
  auto uiMeasure = [&](const std::string& t) { return text.Width(t); };
  static const char* const kResolutions[] = {"640 x 480",   "800 x 600",   "1024 x 768",
                                             "1280 x 720",  "1280 x 1024", "1366 x 768",
                                             "1600 x 900",  "1920 x 1080", "2560 x 1440"};
  // the value boxes next to the sliders (SensitivityLabel, ...)
  auto updateOptionLabels = [&]() {
    for (auto& page : optionsDlg.pages) {
      vg::Control* lab = vg::FindControl(page, "SensitivityLabel");
      vg::Control* sl = vg::FindControl(page, "Slider");
      if (lab && sl) { char b[32]; std::snprintf(b, sizeof b, "%.2f", sl->value); lab->text = b; }
      vg::Control* al = vg::FindControl(page, "MouseAccelerationLabel");
      vg::Control* as = vg::FindControl(page, "MouseAccelerationSlider");
      if (al && as) { char b[32]; std::snprintf(b, sizeof b, "%.2f", as->value); al->text = b; }
    }
  };
  // the controls <-> the cvars (the bindings GameUI's option pages make in code)
  auto loadOptionValues = [&]() {
    for (auto& page : optionsDlg.pages)
      for (vg::Control& c : page) {
        if (!c.cvar.empty()) {
          const float v = cvars.Float(c.cvar);
          if (c.kind == vg::Kind::Check) c.checked = c.negate ? v == 0.f : v != 0.f;
          if (c.kind == vg::Kind::Slider) c.value = v / c.scale;
        }
        if (c.name == "Resolution") {
          const std::string cur = std::to_string(cvars.Int("r_width")) + " x " + std::to_string(cvars.Int("r_height"));
          c.sel = 0;
          for (size_t i = 0; i < c.items.size(); i++) if (c.items[i] == cur) c.sel = (int)i;
        }
        if (c.name == "DisplayModeCombo") c.sel = cvars.Int("r_fullscreen") ? 0 : 1;
        if (c.name == "CloseCaptionCheck") {
          const int mode = cvars.Int("cc_subtitles");
          c.sel = mode == 0 ? 0 : (mode >= 2 ? 2 : 1);
        }
        if (c.name == "GammaButton") c.enabled = cvars.Int("r_fullscreen") != 0;  // the ramp is fullscreen only
        if (c.name == "Renderer")
          c.sel = vulkanUsable && cvars.Find("r_api") && cvars.Find("r_api")->value == "vulkan" ? 1 : 0;
        if (c.name == "Language") {
          c.sel = 0;
          for (size_t i = 0; i < availableLanguages.size(); i++)
            if (availableLanguages[i] == languageName) c.sel = (int)i;
        }
      }
    updateOptionLabels();
  };
  auto applyOptions = [&]() {
    const std::string apiBefore = cvars.Find("r_api") ? cvars.Find("r_api")->value : "";
    for (auto& page : optionsDlg.pages)
      for (vg::Control& c : page) {
        if (!c.cvar.empty()) {
          char b[32];
          if (c.kind == vg::Kind::Check)
            cvars.Set(c.cvar, c.negate ? (c.checked ? "1" : "0") : (c.checked ? "1" : "0"));
          if (c.kind == vg::Kind::Slider) {
            std::snprintf(b, sizeof b, "%g", c.value * c.scale);
            cvars.Set(c.cvar, b);
          }
        }
        if (c.name == "Resolution" && c.sel >= 0 && c.sel < (int)c.items.size()) {
          int rw = 0, rh = 0;
          if (std::sscanf(c.items[(size_t)c.sel].c_str(), "%d x %d", &rw, &rh) == 2) {
            cvars.Set("r_width", std::to_string(rw));
            cvars.Set("r_height", std::to_string(rh));
          }
        }
        if (c.name == "DisplayModeCombo") cvars.Set("r_fullscreen", c.sel == 0 ? "1" : "0");
        if (c.name == "CloseCaptionCheck")
          cvars.Set("cc_subtitles", std::to_string(c.sel == 0 ? 0 : (c.sel >= 2 ? 2 : 1)));
        if (c.name == "Renderer") cvars.Set("r_api", c.sel == 1 ? "vulkan" : "opengl");
        if (c.name == "Language" && c.sel >= 0 && c.sel < (int)availableLanguages.size() &&
            availableLanguages[(size_t)c.sel] != languageName && requestLanguageChange)
          requestLanguageChange(availableLanguages[(size_t)c.sel]);
      }
    const std::string apiNow = cvars.Find("r_api") ? cvars.Find("r_api")->value : "";
    // a renderer picked in the dialog is a manual choice, not the automatic one
    if (apiNow != apiBefore) cvars.Set("r_api_auto", "0");
    writeConfig();
    if (apiNow != apiBefore && rendererAvailable(apiNow))
      changeLevelWith(std::filesystem::path(mapPath).stem().string(), {"--api", apiNow, "--menu"});
  };
  // the key list rows: scripts/kb_act.lst ("blank" = a section title)
  auto loadKeyRows = [&]() {
    optionsDlg.keyRows.clear();
    std::vector<uint8_t> b;
    if (!menuMaterials.Files().ReadFile("scripts/kb_act.lst", b)) return;
    std::vector<xs::kv::Node> nodes;
    if (!xs::kv::Parse(std::string(b.begin(), b.end()), nodes)) return;
    for (const xs::kv::Node& n : nodes) {
      if (n.isBlock) continue;
      vg::Dialog::KeyRow r;
      r.command = xs::kv::ToLower(n.key) == "blank" ? std::string() : n.key;
      r.label = uiLoc.Find(n.value);
      optionsDlg.keyRows.push_back(r);
    }
  };
  // the key(s) bound to a command, as the list shows them
  auto keyOf = [&](const std::string& cmd) {
    std::string out;
    for (const auto& [key, c] : binds.All())
      if (c == cmd) {
        std::string n = xs::demo::KeyName(key);
        for (char& ch : n) ch = (char)std::toupper((unsigned char)ch);  // the list shows "W"
        out += (out.empty() ? "" : ", ") + n;
      }
    return out;
  };
  openOptions = [&]() {
    optionsDlg = vg::Dialog{};
    optionsDlg.title = uiLoc.Find("#GameUI_Options");
    optionsDlg.w = 512;
    optionsDlg.h = 406;
    optionsDlg.okCancelApply = true;
    struct PageDef { const char* tab; const char* res; };
    for (const PageDef& pd : {PageDef{"#GameUI_Keyboard", "resource/optionssubkeyboard.res"},
                              PageDef{"#GameUI_Mouse", "resource/optionssubmouse.res"},
                              PageDef{"#GameUI_Audio", "resource/optionssubaudio.res"},
                              PageDef{"#GameUI_Video", "resource/optionssubvideo.res"}}) {
      std::vector<vg::Control> ctl;
      vg::LoadControls(menuMaterials.Files(), pd.res, uiLoc, ctl);
      for (vg::Control& c : ctl) {
        // the cvar bindings of the pages (COptionsSub* constructors)
        if (c.name == "ReverseMouse") { c.cvar = "m_invert"; }
        if (c.name == "MouseFilter") c.cvar = "m_filter";
        if (c.name == "MouseRaw") c.cvar = "m_rawinput";
        if (c.name == "HudQuickInfo") c.cvar = "hud_quickinfo";
        if (c.name == "Slider") { c.cvar = "sensitivity"; c.vmin = 0.1f; c.vmax = 6.f; }
        if (c.name == "MouseAccelerationSlider") { c.cvar = "m_customaccel_exponent"; c.vmin = 1.f; c.vmax = 1.4f; }
        if (c.name == "SFXSlider") { c.cvar = "snd_volume"; c.vmin = 0.f; c.vmax = 1.f; c.scale = 100.f; }
        if (c.name == "MusicSlider") { c.cvar = "snd_musicvolume"; c.vmin = 0.f; c.vmax = 1.f; }
        if (c.name == "snd_mute_losefocus") c.cvar = "snd_mute_losefocus";
        // the combo boxes' items (filled in code by GameUI)
        if (c.name == "Resolution") for (const char* r : kResolutions) c.items.push_back(r);
        if (c.name == "DisplayModeCombo")
          c.items = {uiLoc.Find("#GameUI_Fullscreen"), uiLoc.Find("#GameUI_Windowed")};
        if (c.name == "AspectRatio" || c.name == "HudAspectRatio") {
          c.items = {uiLoc.Find("#GameUI_AspectNormal"), uiLoc.Find("#GameUI_AspectWide16x9"),
                     uiLoc.Find("#GameUI_AspectWide16x10")};
          c.sel = 1;
        }
        if (c.name == "Renderer") {
          c.items = {uiLoc.Find("#GameUI_Renderer") + ": OpenGL"};
          if (vulkanUsable)
            c.items.push_back(uiLoc.Find("#GameUI_Renderer") + ": Vulkan");
          c.visible = true;
        }
        if (c.name == "Label2") c.visible = false;  // the renderer row of other builds
        if (c.name == "AdvancedButton") c.command = "OpenAdvanced";      // COptionsSubVideo
        if (c.name == "GammaButton") c.command = "OpenGammaDialog";
        if (c.name == "HDR") { c.items = {uiLoc.Find("#GameUI_hdr_level0"), uiLoc.Find("#GameUI_hdr_level1"),
                                          uiLoc.Find("#GameUI_hdr_level2")}; c.sel = 0; }
        if (c.name == "SpeakerSetup") { c.items = {uiLoc.Find("#GameUI_Headphones"), uiLoc.Find("#GameUI_2Speakers"),
                                                   uiLoc.Find("#GameUI_4Speakers"), uiLoc.Find("#GameUI_5Speakers")}; c.sel = 1; }
        if (c.name == "SoundQuality") { c.items = {uiLoc.Find("#GameUI_High"), uiLoc.Find("#GameUI_Medium"),
                                                   uiLoc.Find("#GameUI_Low")}; c.sel = 0; }
        if (c.name == "CloseCaptionCheck") { c.items = {uiLoc.Find("#GameUI_NoClosedCaptions"),
                                                        uiLoc.Find("#GameUI_SubtitlesAndSoundEffects"),
                                                        uiLoc.Find("#GameUI_Subtitles")}; c.sel = 0; }
        if (c.name == "AudioSpokenLanguage") { c.items = {"English"}; c.sel = 0; }
      }
      // the Renderer combo stands where the resolution row of another build is:
      // keep the game's own resolution controls, the renderer goes under HDR
      if (vg::Control* r = vg::FindControl(ctl, "Renderer")) { r->x = 254; r->y = 154; r->w = 214; }
      optionsDlg.tabs.push_back(uiLoc.Find(pd.tab));
      optionsDlg.pages.push_back(std::move(ctl));
    }
    // The language page: Source's own language names (#GameUI_Language_*) in a
    // combo; changing it restarts the client with -language (the original
    // engine also restarts when the language changes).
    {
      std::vector<vg::Control> page;
      vg::Control label;
      label.kind = vg::Kind::Label;
      label.name = "LanguageLabel";
      label.text = "LANGUAGE";
      label.x = 36; label.y = 30; label.w = 300; label.h = 24;
      vg::Control combo;
      combo.kind = vg::Kind::Combo;
      combo.name = "Language";
      combo.x = 36; combo.y = 58; combo.w = 300; combo.h = 24;
      for (const std::string& lang : availableLanguages)
        combo.items.push_back(uiLoc.Find(xs::demo::LanguageToken(lang)));
      combo.sel = 0;
      for (size_t i = 0; i < availableLanguages.size(); i++)
        if (availableLanguages[i] == languageName) combo.sel = (int)i;
      page.push_back(label);
      page.push_back(combo);
      optionsDlg.tabs.push_back("LANGUAGE");
      optionsDlg.pages.push_back(std::move(page));
    }
    loadKeyRows();
    loadOptionValues();
    if (const char* t = std::getenv("XS_OPTIONS_TAB"))  // test hook: the page shown first
      optionsDlg.active = std::clamp(std::atoi(t), 0, (int)optionsDlg.tabs.size() - 1);
    optionsDlg.Center((float)winW, (float)winH);
    optionsDlg.open = true;
  };
  openNewGame = [&]() {
    newGameDlg = vg::Dialog{};
    newGameDlg.title = uiLoc.Find("#GameUI_NewGame");
    std::vector<vg::Control> ctl;
    vg::LoadControls(menuMaterials.Files(), "resource/newgamedialog.res", uiLoc, ctl);
    for (vg::Control& c : ctl)
      if (c.type == "CNewGameDialog") { newGameDlg.w = c.w; newGameDlg.h = c.h; c.visible = false; }
    newGameDlg.frame = std::move(ctl);
    newGameFirst = newGameSel = 0;
    newGameDlg.Center((float)winW, (float)winH);
    newGameDlg.open = true;
  };
  openQuit = [&]() {
    quitDlg = vg::Dialog{};
    quitDlg.title = uiLoc.Find("#GameUI_QuitConfirmationTitle");
    quitDlg.w = 360;
    quitDlg.h = 130;
    vg::Control msg;
    msg.kind = vg::Kind::Label;
    msg.text = uiLoc.Find("#GameUI_QuitConfirmationText");
    msg.x = 20; msg.y = 44; msg.w = 320; msg.h = 24;
    vg::Control ok;
    ok.kind = vg::Kind::Button;
    ok.text = uiLoc.Find("#GameUI_Quit");
    ok.command = "quitok";
    ok.x = 360 - 2 * (96 + 8) - 4; ok.y = 130 - 24 - 12; ok.w = 96; ok.h = 24;
    vg::Control cancel = ok;
    cancel.text = uiLoc.Find("#GameUI_Cancel");
    cancel.command = "close";
    cancel.x = 360 - (96 + 8) - 4;
    quitDlg.frame = {msg, ok, cancel};
    quitDlg.Center((float)winW, (float)winH);
    quitDlg.open = true;
  };
  std::string pendingGameDir, pendingGameLabel;
  openChangeGame = [&](const std::string& dir, const std::string& label) {
    pendingGameDir = dir;
    pendingGameLabel = label;
    changeGameDlg = vg::Dialog{};
    changeGameDlg.title = uiLoc.Find("#GameUI_ChangeGame");
    changeGameDlg.w = 430;
    changeGameDlg.h = 170;
    vg::Control warn;
    warn.kind = vg::Kind::Label;
    warn.text = uiLoc.Find("#GameUI_ForceGameRestart");
    warn.x = 20; warn.y = 40; warn.w = 390; warn.h = 24;
    vg::Control target;
    target.kind = vg::Kind::Label;
    target.text = label;
    target.x = 20; target.y = 68; target.w = 390; target.h = 24;
    vg::Control ok;
    ok.kind = vg::Kind::Button;
    ok.text = uiLoc.Find("#GameUI_OK");
    ok.command = "changegameok";
    ok.x = 430 - 2 * (96 + 8) - 4; ok.y = 170 - 24 - 12; ok.w = 96; ok.h = 24;
    vg::Control cancel = ok;
    cancel.text = uiLoc.Find("#GameUI_Cancel");
    cancel.command = "close";
    cancel.x = 430 - (96 + 8) - 4;
    changeGameDlg.frame = {warn, target, ok, cancel};
    changeGameDlg.Center((float)winW, (float)winH);
    changeGameDlg.open = true;
  };
  std::string pendingLanguage;
  requestLanguageChange = [&](const std::string& language) {
    pendingLanguage = language;
    languageDlg = vg::Dialog{};
    languageDlg.title = uiLoc.Find("#GameUI_ChangeLanguageRestart_Title");
    languageDlg.w = 430;
    languageDlg.h = 190;
    std::vector<vg::Control> frame;
    // The localization carries a two-paragraph message; draw each line as a
    // label (the Canvas has no wrapped-label widget).
    std::string info = uiLoc.Find("#GameUI_ChangeLanguageRestart_Info");
    float y = 40.f;
    while (!info.empty() && y < 110.f) {
      const size_t nl = info.find('\n');
      std::string line = info.substr(0, nl);
      if (!line.empty()) {
        vg::Control c;
        c.kind = vg::Kind::Label;
        c.text = line;
        c.x = 20; c.y = y; c.w = 390; c.h = 24;
        frame.push_back(c);
        y += 24.f;
      }
      if (nl == std::string::npos) break;
      info.erase(0, nl + 1);
    }
    vg::Control ok;
    ok.kind = vg::Kind::Button;
    ok.text = uiLoc.Find("#GameUI_ChangeLanguageRestart_OkButton");
    ok.command = "languageok";
    ok.x = 430 - 2 * (96 + 8) - 4; ok.y = 190 - 24 - 12; ok.w = 96; ok.h = 24;
    vg::Control cancel = ok;
    cancel.text = uiLoc.Find("#GameUI_ChangeLanguageRestart_CancelButton");
    cancel.command = "close";
    cancel.x = 430 - (96 + 8) - 4;
    frame.push_back(ok);
    frame.push_back(cancel);
    languageDlg.frame = std::move(frame);
    languageDlg.Center((float)winW, (float)winH);
    languageDlg.open = true;
  };
  openMenuForDialog = [&]() {
    if (!menuOpen) {
      menuOpen = true;
      menuInGame = player != nullptr;
      menuPage = MenuPage::Main;
      xs::platform::SetMouseCapture(false);
    }
  };
  resumeGame = [&]() {
    if (menuOpen && player && !inBackgroundLevel) {
      menuOpen = false;
      xs::platform::SetMouseCapture(true);
    }
  };
  // Source changes games/languages by restarting the client with a different
  // -game / -language. The whole engine starts over, so nothing from the old
  // game's filesystem, sound tables, fonts or localization can leak into the
  // new one. The new process opens straight into that game's main menu.
  auto relaunch = [&](const std::string& game, const std::string& language) {
    std::vector<std::string> a = {exePath.string(), "--game", game, "--menu"};
    if (!language.empty()) { a.push_back("-language"); a.push_back(language); }
    if (!fontFile.empty()) { a.push_back("--font"); a.push_back(fontFile); }
    a.push_back("--width"); a.push_back(std::to_string(winW));
    a.push_back("--height"); a.push_back(std::to_string(winH));
    a.push_back("--api"); a.push_back(apiName);
    std::vector<char*> av;
    for (std::string& x : a) av.push_back(x.data());
    av.push_back(nullptr);
    std::printf("[demo] restarting with game %s, language %s\n", game.c_str(),
                language.c_str());
    std::fflush(stdout);
    xs::platform::ShutdownWindow();
    ExecSelf(exePath.string().c_str(), av.data());
    std::printf("[demo] cannot restart the client\n");
  };
  restartWithGame = [&](const std::string& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path root(dir);
    if (root.is_relative()) root = executableDir / root;
    root = fs::absolute(root, ec);
    const bool hasProfile = fs::is_regular_file(root / "gameinfo.txt", ec) ||
                            fs::is_regular_file(root / "liblist.gam", ec) ||
                            (root.filename() == "hl2" && fs::is_directory(root / "maps", ec));
    if (!hasProfile) {
      console.Print("game directory not found: " + dir);
      std::printf("[demo] game directory not found: %s\n", dir.c_str());
      return;
    }
    if (!gameDir.empty()) {
      std::error_code sameEc;
      if (fs::equivalent(root, fs::path(gameDir), sameEc)) {
        console.Print(root.filename().string() + " already active");
        std::printf("[demo] game already active: %s\n", root.filename().string().c_str());
        return;
      }
    }
    relaunch(root.string(), languageName);
  };
  restartWithLanguage = [&](const std::string& language) {
    relaunch(gameDir, xs::demo::NormalizeLanguage(language));
  };
  // the dialog on top (quit over new game over options)
  auto topDialog = [&]() -> vg::Dialog* {
    if (languageDlg.open) return &languageDlg;
    if (changeGameDlg.open) return &changeGameDlg;
    if (quitDlg.open) return &quitDlg;
    if (gammaDlg.open) return &gammaDlg;
    if (keyAdvDlg.open) return &keyAdvDlg;
    if (advDlg.open) return &advDlg;
    if (newGameDlg.open) return &newGameDlg;
    if (optionsDlg.open) return &optionsDlg;
    return nullptr;
  };
  // the chapter panels of the New Game dialog: three visible, 172 wide
  auto chapterCount = [&]() { return chapters.empty() ? (int)chapterMaps.size() : (int)chapters.size(); };
  auto startChapter = [&](int i) {
    if (i < 0 || i >= chapterCount()) return;
    playMode = true;
    const std::string map = chapters.empty() ? chapterMaps[(size_t)i] : chapters[(size_t)i].map;
    newGameDlg.open = false;
    changeLevel(map);
    pendingLandmark.clear();
    menuOpen = false;
    menuInGame = true;
    xs::platform::SetMouseCapture(true);
  };
  // the visible chapter panels: three in a row between the dividers
  auto chapterPanel = [&](int slot, float r[4]) {
    r[0] = newGameDlg.x + 24.f + (float)slot * 188.f;
    r[1] = newGameDlg.y + 40.f;
    r[2] = 172.f;
    r[3] = 150.f;
  };
  // COptionsSubVideoAdvancedDlg: the combo boxes <-> the material system cvars
  auto openAdvanced = [&]() {
    advDlg = vg::Dialog{};
    advDlg.title = uiLoc.Find("#GameUI_VideoAdvanced_Title");
    std::vector<vg::Control> ctl;
    vg::LoadControls(menuMaterials.Files(), "resource/optionssubvideoadvanceddlg.res", uiLoc, ctl);
    auto L = [&](const char* t) { return uiLoc.Find(t); };
    const std::vector<std::string> lmh = {L("#gameui_low"), L("#gameui_medium"), L("#gameui_high")};
    const std::vector<std::string> onoff = {L("#gameui_disabled"), L("#gameui_enabled")};
    const std::string api = cvars.Find("r_api") ? cvars.Find("r_api")->value : "opengl";
    for (vg::Control& c : ctl) {
      if (c.type == "COptionsSubVideoAdvancedDlg") { advDlg.w = c.w; advDlg.h = c.h; c.visible = false; }
      if (c.name == "dxlabel") { c.items = {api == "vulkan" ? "Vulkan" : "OpenGL"}; c.sel = 0; }
      if (c.name == "dxinstalledlabel") c.text = api == "vulkan" ? "Vulkan" : "OpenGL";
      if (c.name == "ModelDetail") { c.items = lmh; c.sel = 2 - std::clamp(cvars.Int("r_rootlod"), 0, 2); }
      if (c.name == "TextureDetail") {
        c.items = lmh;
        c.items.push_back(L("#gameui_ultra"));
        c.sel = 2 - std::clamp(cvars.Int("mat_picmip"), -1, 2);
      }
      // MSAA is not implemented; the first temporal AA option is, so it lives
      // in the game's own AntialiasingMode combo instead of a hidden cvar.
      if (c.name == "AntialiasingMode") {
        c.items = {L("#GameUI_None"), "TAA"};
        c.sel = cvars.Int("r_taa") ? 1 : 0;
      }
      if (c.name == "FilteringMode") {
        c.items = {L("#GameUI_Bilinear"), L("#GameUI_Trilinear"), L("#GameUI_Anisotropic2X"),
                   L("#GameUI_Anisotropic4X"), L("#GameUI_Anisotropic8X"), L("#GameUI_Anisotropic16X")};
        const int a = cvars.Int("mat_forceaniso");
        c.sel = a >= 16 ? 5 : a >= 8 ? 4 : a >= 4 ? 3 : a >= 2 ? 2 : (cvars.Int("mat_trilinear") ? 1 : 0);
      }
      if (c.name == "ShadowDetail") {
        c.items = lmh;
        c.sel = cvars.Int("r_flashlightdepthtexture") ? 2 : cvars.Int("r_shadowrendertotexture") ? 1 : 0;
      }
      if (c.name == "WaterDetail") {
        c.items = {L("#gameui_noreflections"), L("#gameui_reflectonlyworld"), L("#gameui_reflectall")};
        c.sel = cvars.Int("r_waterforcereflectentities") ? 2 : cvars.Int("r_waterforceexpensive") ? 1 : 0;
      }
      if (c.name == "VSync") { c.items = onoff; c.sel = cvars.Int("r_vsync") ? 1 : 0; }
      if (c.name == "Multicore") { c.items = onoff; c.sel = cvars.Int("mat_queue_mode") != 0 ? 1 : 0; }
      if (c.name == "ShaderDetail") { c.items = {L("#gameui_low"), L("#gameui_high")}; c.sel = cvars.Int("mat_reducefillrate") ? 0 : 1; }
      if (c.name == "ColorCorrection") { c.items = onoff; c.sel = cvars.Int("mat_colorcorrection") ? 1 : 0; }
      if (c.name == "MotionBlur") { c.items = onoff; c.sel = cvars.Int("mat_motion_blur_enabled") ? 1 : 0; }
      if (c.name == "ClassicEffects") { c.items = onoff; c.sel = 0; }
      // Direct3D 9Ex and the HD content switch are Windows / Steam content options
      if (c.name == "D3D9Ex" || c.name == "D3D9ExLabel" || c.name == "HDContentButton") c.visible = false;
      if (c.name == "FovSlider") { c.cvar = "fov_desired"; c.vmin = 75.f; c.vmax = 90.f; c.value = cvars.Float("fov_desired"); }
      if (c.name == "FOVValueLabel") c.text = std::to_string(cvars.Int("fov_desired"));
    }
    // The .res layout already has its OK/Cancel buttons (Button1/Button2); the
    // parent Options dialog's buttons are hidden while this one is open.
    advDlg.frame = std::move(ctl);
    advDlg.Center((float)winW, (float)winH);
    advDlg.open = true;
  };
  auto advSel = [&](const char* name) {
    const vg::Control* c = vg::FindControl(advDlg.frame, name);
    return c ? c->sel : 0;
  };
  // COptionsSubVideoAdvancedDlg::ApplyChanges
  auto applyAdvanced = [&]() {
    cvars.Set("r_rootlod", std::to_string(2 - advSel("ModelDetail")));
    cvars.Set("mat_picmip", std::to_string(2 - advSel("TextureDetail")));
    const int f = advSel("FilteringMode");
    cvars.Set("mat_trilinear", f == 1 ? "1" : "0");
    cvars.Set("mat_forceaniso", f >= 2 ? std::to_string(1 << (f - 1)) : "1");
    cvars.Set("mat_antialias", "0");
    cvars.Set("r_taa", advSel("AntialiasingMode") == 1 ? "1" : "0");
    const int sh = advSel("ShadowDetail");
    cvars.Set("r_shadowrendertotexture", sh >= 1 ? "1" : "0");
    cvars.Set("r_flashlightdepthtexture", sh >= 2 ? "1" : "0");
    cvars.Set("mat_reducefillrate", advSel("ShaderDetail") > 0 ? "0" : "1");
    const int wd = advSel("WaterDetail");
    cvars.Set("r_waterforceexpensive", wd >= 1 ? "1" : "0");
    cvars.Set("r_waterforcereflectentities", wd >= 2 ? "1" : "0");
    cvars.Set("r_vsync", std::to_string(advSel("VSync")));
    cvars.Set("mat_queue_mode", advSel("Multicore") == 0 ? "0" : "-1");
    cvars.Set("mat_colorcorrection", std::to_string(advSel("ColorCorrection")));
    cvars.Set("mat_motion_blur_enabled", std::to_string(advSel("MotionBlur")));
    if (const vg::Control* fov = vg::FindControl(advDlg.frame, "FovSlider")) {
      char b[16];
      std::snprintf(b, sizeof b, "%d", (int)std::lround(fov->value));
      cvars.Set("fov_desired", b);
    }
    writeConfig();
  };
  // CGammaDialog: the slider applies as it moves; OK keeps it, Close restores
  auto updateGammaLabel = [&]() {
    const vg::Control* g = vg::FindControl(gammaDlg.frame, "Gamma");
    if (vg::Control* e = vg::FindControl(gammaDlg.frame, "GammaEntry"); e && g) {
      char b[16];
      std::snprintf(b, sizeof b, "%.1f", g->value);
      e->text = b;
    }
  };
  auto openGamma = [&]() {
    gammaDlg = vg::Dialog{};
    gammaDlg.title = uiLoc.Find("#GameUI_AdjustGamma_Title");
    gammaDlg.w = 400;
    gammaDlg.h = 260;
    std::vector<vg::Control> ctl;
    vg::LoadControls(menuMaterials.Files(), "resource/optionssubvideogammadlg.res", uiLoc, ctl);
    for (vg::Control& c : ctl) {
      if (c.type == "CGammaDialog") { gammaDlg.w = c.w; gammaDlg.h = c.h; c.visible = false; }
      if (c.name == "Gamma") { c.cvar = "mat_monitorgamma"; c.vmin = 1.6f; c.vmax = 2.6f; c.value = cvars.Float("mat_monitorgamma"); }
      if (c.name == "OKButton") c.command = "OK";
    }
    gammaDlg.frame = std::move(ctl);
    gammaBefore = cvars.Float("mat_monitorgamma");
    updateGammaLabel();
    gammaDlg.Center((float)winW, (float)winH);
    gammaDlg.open = true;
  };
  // COptionsSubKeyboardAdvancedDlg: the quick weapon switch and the console key
  auto openKeyAdvanced = [&]() {
    keyAdvDlg = vg::Dialog{};
    keyAdvDlg.title = uiLoc.Find("#GameUI_KeyboardAdvanced_Title");
    keyAdvDlg.w = 280;
    keyAdvDlg.h = 140;
    std::vector<vg::Control> ctl;
    vg::LoadControls(menuMaterials.Files(), "resource/optionssubkeyboardadvanceddlg.res", uiLoc, ctl);
    for (vg::Control& c : ctl) {
      if (c.name == "OptionsSubKeyboardAdvancedDlg") { keyAdvDlg.w = c.w; keyAdvDlg.h = c.h; c.visible = false; }
      if (c.name == "FastSwitchCheck") c.checked = cvars.Int("hud_fastswitch") != 0;
      if (c.name == "ConsoleCheck") c.checked = cvars.Int("con_enable") != 0;
    }
    keyAdvDlg.frame = std::move(ctl);
    keyAdvDlg.Center((float)winW, (float)winH);
    keyAdvDlg.open = true;
  };
  // a dialog's command (a button, OK/Cancel/Apply, the close box)
  auto dialogCommand = [&](vg::Dialog& d, const std::string& cmd) {
    const std::string c = xs::kv::ToLower(cmd);
    if (c.empty()) return;
    if (&d == &gammaDlg) {
      if (c == "changed") {
        if (const vg::Control* g = vg::FindControl(gammaDlg.frame, "Gamma")) {
          char b[16];
          std::snprintf(b, sizeof b, "%.2f", g->value);
          cvars.Set("mat_monitorgamma", b);
        }
        updateGammaLabel();
      } else if (c == "ok") {
        writeConfig();
        d.open = false;
      } else if (c == "close" || c == "cancel") {
        char b[16];
        std::snprintf(b, sizeof b, "%.2f", gammaBefore);
        cvars.Set("mat_monitorgamma", b);
        d.open = false;
      }
      return;
    }
    if (&d == &keyAdvDlg) {  // OnApplyData: the two checks to their variables
      if (c == "ok") {
        if (const vg::Control* f = vg::FindControl(d.frame, "FastSwitchCheck"))
          cvars.Set("hud_fastswitch", f->checked ? "1" : "0");
        if (const vg::Control* k = vg::FindControl(d.frame, "ConsoleCheck"))
          cvars.Set("con_enable", k->checked ? "1" : "0");
        writeConfig();
        d.open = false;
      } else if (c == "close" || c == "cancel") {
        d.open = false;
      }
      return;
    }
    if (&d == &advDlg) {
      if (c == "ok") { applyAdvanced(); d.open = false; }
      else if (c == "apply") { applyAdvanced(); d.dirty = false; }
      else if (c == "close" || c == "cancel") d.open = false;
      else if (c == "changed") {
        d.dirty = true;
        const vg::Control* fov = vg::FindControl(advDlg.frame, "FovSlider");
        if (vg::Control* l = vg::FindControl(advDlg.frame, "FOVValueLabel"); l && fov)
          l->text = std::to_string((int)std::lround(fov->value));
      }
      return;
    }
    if (&d == &changeGameDlg) {
      if (c == "changegameok") {
        d.open = false;
        if (restartWithGame) restartWithGame(pendingGameDir);
      } else if (c == "close" || c == "cancel") {
        d.open = false;
      }
      return;
    }
    if (&d == &languageDlg) {
      if (c == "languageok") {
        d.open = false;
        cvars.Set("cl_language", pendingLanguage);
        writeConfig();
        if (restartWithLanguage) restartWithLanguage(pendingLanguage);
      } else if (c == "close" || c == "cancel") {
        d.open = false;
      }
      return;
    }
    if (c == "close" || c == "cancel") { d.open = false; return; }
    if (&d == &quitDlg && c == "quitok") { running = false; return; }
    if (&d == &optionsDlg) {
      if (c == "ok") { applyOptions(); d.open = false; }
      else if (c == "apply") { applyOptions(); d.dirty = false; }
      else if (c == "changekey") { if (d.keyRow >= 0) d.waitingKey = true; }
      else if (c == "openadvanced") openAdvanced();
      else if (c == "advanced") openKeyAdvanced();  // the keyboard page's Advanced... button
      else if (c == "opengammadialog") openGamma();
      else if (c == "clearkey") {
        if (d.keyRow >= 0 && d.keyRow < (int)d.keyRows.size()) {
          std::vector<int> drop;
          for (const auto& [key, bc] : binds.All()) if (bc == d.keyRows[(size_t)d.keyRow].command) drop.push_back(key);
          for (int k : drop) binds.Unbind(k);
        }
      } else if (c == "defaults") {
        std::vector<uint8_t> bytes;
        if (menuMaterials.Files().ReadFile("cfg/config_default.cfg", bytes)) {
          std::istringstream in(std::string(bytes.begin(), bytes.end()));
          for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string cc;
            std::vector<std::string> aa;
            xs::demo::ParseLine(line, cc, aa);
            if (cc.empty() || cc.compare(0, 2, "//") == 0 || cc == "bind_mac" || cc == "unbind_mac") continue;
            runCommand(cc, aa);
          }
        }
      } else if (c == "changed") {
        updateOptionLabels();  // the dragged values stay until Apply/OK
      } else {
        console.Print(cmd + ": not available yet");
      }
      return;
    }
    if (&d == &newGameDlg) {
      const int n = chapterCount();
      if (c == "next") { newGameSel = std::min(newGameSel + 1, n - 1); }
      else if (c == "prev") { newGameSel = std::max(newGameSel - 1, 0); }
      else if (c == "play") startChapter(newGameSel);
      if (newGameSel < newGameFirst) newGameFirst = newGameSel;
      if (newGameSel > newGameFirst + 2) newGameFirst = newGameSel - 2;
      return;
    }
  };
  xs::ui::Canvas uiCanvas;
  xs::demo::ConsoleWindow consoleWindow;

  // the frame budget (Source's vprof budget): `vprof_print 1` or XS_PROF=1 report
  // the average ms per phase every 2 seconds
  auto& vprofCpu = xs::prof::Main();
  double vprofLast = 0.0;
  // XS_GPUPROF=1: the same phases timed on the GPU (timestamps, Vulkan)
  static const bool gpuProf = std::getenv("XS_GPUPROF") != nullptr;
  if (gpuProf) renderer->EnableGpuTiming(true);
  struct VprofBoth {
    xs::prof::Phases& cpu;
    xs::rhi::IRenderer* r;
    void Begin(const char* name) {
      cpu.Begin(name);
      if (gpuProf) r->GpuMarker(name);
    }
    void EndFrame() { cpu.EndFrame(); }
    bool Report(std::string& out) { return cpu.Report(out); }
  } vprof{vprofCpu, renderer.get()};
  while (running) {
    // xsource_mcore: the worker pool follows the console variable without a
    // restart (a config line, the console command, a bind)
    {
      static int mcoreLast = -1;
      const int mode = cvars.Int("xsource_mcore");
      if (mode != mcoreLast) {
        mcoreLast = mode;
        xs::threads::Pool().SetEnabled(mode != 0);
        if (mode > 0) {
          const unsigned n = mode == 1 ? xs::threads::HardwareWorkers() : (unsigned)std::min(mode, 31);
          xs::threads::Pool().SetWorkers(n);
          std::printf("[mcore] mode %d: %u render/engine workers\n", mode,
                      xs::threads::Pool().Workers());
        } else {
          std::printf("[mcore] disabled: everything runs on the main thread\n");
        }
      }
    }
    vprof.Begin("input+menu");
    if (!runBuffer()) break;  // the frame's commands (a quit ends the loop)
    double tNow = xs::platform::TimeSeconds();
    // the headless test clock starts with the first game frame, not with the
    // map/asset load, so XS_CMDS/XS_QUIT_AFTER are deterministic
    static bool testClockStarted = false;
    if (!testClockStarted) { testClockStarted = true; tStart = tNow; }
    applyVideo();
    mixer.SetLevel(cvars.Float("snd_volume") / 100.f, cvars.Int("snd_mute") != 0);
    float dt = (float)(tNow - tPrev);
    tPrev = tNow;
    if (dt > 0.1f) dt = 0.1f;
    if (quitLimit > 0.0 && tNow - tStart > quitLimit) {
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[demo] quit limit %.1f reached (now %.1f, start %.1f)\n", quitLimit, tNow, tStart);
      break;
    }

    xs::platform::FrameEvents ev;
    ev.mouseCaptured = !menuOpen && !console.open;  // the overlays hold the free mouse
    xs::platform::PollEvents(ev);
    // snd_mute_losefocus: the sound stops while the window is out of focus
    if (ev.focusGained) windowFocused = true;
    if (ev.focusLost) windowFocused = false;
    focusMuted = cvars.Int("snd_mute_losefocus") != 0 && !windowFocused;
    // headless menu test: XS_MENU="DOWN ENTER ..." injects a menu key every
    // 1.2 s (DOWN=200, UP=201, ENTER, BACK=ESC)
    static const char* menuSeq = std::getenv("XS_MENU");
    if (menuSeq && *menuSeq) {
      static std::vector<std::string> menuKeys;
      if (menuKeys.empty()) {
        const char* p = menuSeq;
        while (*p) {
          while (*p == ' ') p++;
          const char* s = p;
          while (*p && *p != ' ') p++;
          menuKeys.push_back(std::string(s, p - s));
        }
      }
      static int menuKeyIdx = 0;
      static double menuKeyNext = tStart + 1.5;
      if (tNow >= menuKeyNext && menuKeyIdx < (int)menuKeys.size() &&
          menuKeyIdx < (int)(sizeof(ev.keys) / sizeof(ev.keys[0]))) {
        const std::string& tok = menuKeys[menuKeyIdx++];
        menuKeyNext = tNow + 1.2;
        xs::platform::KeyEvent mk;
        mk.down = true;
        // The loop below converts SDL key codes to engine codes, so the hook
        // must inject SDL codes (SDLK_UP/DOWN carry SDLK_SCANCODE_MASK).
        if (tok == "UP") mk.key = 0x40000052;       // SDLK_UP
        else if (tok == "DOWN") mk.key = 0x40000051;  // SDLK_DOWN
        else if (tok == "BACK") mk.key = 27;
        else if (tok == "TILDE") mk.key = '`';
        else mk.key = 13;  // ENTER
        ev.keys[ev.keyCount++] = mk;
      }
    }
    // headless tap test: XS_TAP="<key>@<t>[,<key>@<t>...]" presses and
    // releases a key at the given times (spaces stay literal, e.g. " @1, @2",
    // checked on the next frame); taps model fresh presses for the edge tests
    // headless test hook: XS_CMDS="<t> <command>|<t> <command>..." runs console
    // commands at the given seconds after the start
    {
      static std::vector<std::pair<double, std::string>> timed;
      static bool timedInit = false;
      if (!timedInit) {
        timedInit = true;
        if (const char* cs = std::getenv("XS_CMDS")) {
          std::string all = cs;
          size_t pos = 0;
          while (pos <= all.size()) {
            size_t bar = all.find('|', pos);
            if (bar == std::string::npos) bar = all.size();
            const std::string tok = all.substr(pos, bar - pos);
            const size_t sp = tok.find(' ');
            if (sp != std::string::npos) timed.push_back({std::atof(tok.c_str()), tok.substr(sp + 1)});
            pos = bar + 1;
          }
        }
      }
      for (auto& [t, line] : timed) {
        if (line.empty() || tNow - tStart < t) continue;
        std::string c;
        std::vector<std::string> a;
        xs::demo::ParseLine(line, c, a);
        std::printf("[demo] XS_CMDS: %s\n", line.c_str());
        cbuf.AddText(line);
        line.clear();
      }
    }
    // headless test hook: XS_KEYS="<keycode>@<seconds>,..." presses a key (an
    // engine keycode: 27 Esc, 96 the tilde, 13 Enter) and releases it 0.1 s later
    {
      static std::vector<std::pair<int, double>> presses, releases;
      static bool keysInit = false;
      if (!keysInit) {
        keysInit = true;
        if (const char* ks = std::getenv("XS_KEYS")) {
          std::string all = ks;
          size_t pos = 0;
          while (pos < all.size()) {
            size_t comma = all.find(',', pos);
            if (comma == std::string::npos) comma = all.size();
            const std::string tok = all.substr(pos, comma - pos);
            pos = comma + 1;
            const size_t at = tok.find('@');
            if (at != std::string::npos) presses.push_back({std::atoi(tok.substr(0, at).c_str()), std::atof(tok.c_str() + at + 1)});
          }
        }
      }
      for (size_t i = 0; i < presses.size();) {
        if (tNow - tStart >= presses[i].second && ev.keyCount < 60) {
          xs::platform::KeyEvent dk;
          dk.key = presses[i].first;
          dk.down = true;
          ev.keys[ev.keyCount++] = dk;
          releases.push_back({presses[i].first, tNow + 0.1});
          presses.erase(presses.begin() + (long)i);
        } else {
          i++;
        }
      }
      for (size_t i = 0; i < releases.size();) {
        if (tNow >= releases[i].second && ev.keyCount < 60) {
          xs::platform::KeyEvent uk;
          uk.key = releases[i].first;
          uk.down = false;
          ev.keys[ev.keyCount++] = uk;
          releases.erase(releases.begin() + (long)i);
        } else {
          i++;
        }
      }
    }
    static const char* tapSeq = std::getenv("XS_TAP");
    if (tapSeq && *tapSeq && ev.keyCount < (int)(sizeof(ev.keys) / sizeof(ev.keys[0]))) {
      // " @1, @2": the token between the commas, a literal space is the key
      std::string seq = tapSeq;
      static std::vector<std::pair<char, double>> taps;
      static bool tapsInit = false;
      if (!tapsInit) {
        tapsInit = true;
        size_t pos = 0;
        while (pos < seq.size()) {
          size_t comma = seq.find(',', pos);
          if (comma == std::string::npos) comma = seq.size();
          const std::string tok = seq.substr(pos, comma - pos);
          pos = comma + 1;
          const size_t at = tok.find('@');
          if (at == std::string::npos || at == 0) continue;
          taps.push_back({tok[0], std::atof(tok.c_str() + at + 1)});
        }
      }
      static size_t tapIdx = 0;
      bool pendingRelease = false;
      static bool tapReleaseQueued = false;
      if (tapReleaseQueued) {
        // release on the next frame: both edges in one frame would let the
        // simulation tick see nothing (the ready tick reads keysDown once)
        xs::platform::KeyEvent uk;
        uk.key = taps[tapIdx - 1].first;
        uk.down = false;
        ev.keys[ev.keyCount++] = uk;
        tapReleaseQueued = false;
        pendingRelease = true;
      }
      while (tapIdx < taps.size() && tNow - tStart >= taps[tapIdx].second && !pendingRelease) {
        xs::platform::KeyEvent dk;
        dk.key = (unsigned char)taps[tapIdx].first;
        dk.down = true;
        ev.keys[ev.keyCount++] = dk;
        std::printf("[tap] %c down at %.2f\n", taps[tapIdx].first, tNow - tStart);
        tapIdx++;
        tapReleaseQueued = true;
        pendingRelease = true;  // one tap per frame
      }
    }
    if (ev.quit) { std::printf("[demo] SDL quit event\n"); break; }
    // headless test hook: XS_DRAG="<t> <x0> <y0> <x1> <y1> <seconds>" holds the
    // left button from (x0,y0) and moves it to (x1,y1)
    if (const char* dg = std::getenv("XS_DRAG")) {
      static float t0 = -1, x0, y0, x1, y1, dur;
      static bool parsed = false, started = false, done = false;
      if (!parsed) { parsed = true; std::sscanf(dg, "%f %f %f %f %f %f", &t0, &x0, &y0, &x1, &y1, &dur); }
      const float t = (float)(tNow - tStart);
      if (!done && t0 >= 0.f && t >= t0) {
        const float f = std::clamp((t - t0) / std::max(dur, 0.01f), 0.f, 1.f);
        ev.cursorX = (int)(x0 + (x1 - x0) * f);
        ev.cursorY = (int)(y0 + (y1 - y0) * f);
        ev.leftDown = f < 1.f;
        if (!started) { ev.leftPressed = true; started = true; }
        if (f >= 1.f) done = true;
      }
    }
    // headless test hook: XS_CLICKS="<t> <x> <y>|..." clicks the left button there
    {
      static std::vector<std::array<float, 3>> clicks;
      static bool clicksInit = false;
      if (!clicksInit) {
        clicksInit = true;
        if (const char* cs = std::getenv("XS_CLICKS")) {
          std::string all = cs;
          size_t pos = 0;
          while (pos < all.size()) {
            size_t bar = all.find('|', pos);
            if (bar == std::string::npos) bar = all.size();
            std::array<float, 3> c{};
            if (std::sscanf(all.substr(pos, bar - pos).c_str(), "%f %f %f", &c[0], &c[1], &c[2]) == 3)
              clicks.push_back(c);
            pos = bar + 1;
          }
        }
      }
      for (auto& c : clicks) {
        if (c[0] < 0.f || tNow - tStart < c[0]) continue;
        ev.cursorX = (int)c[1];
        ev.cursorY = (int)c[2];
        ev.leftPressed = true;
        ev.leftDown = true;
        c[0] = -1.f;
        break;  // one click per frame
      }
    }
    // the mouse cursor's absolute position (the menu rows and the console
    // window both work off it)
    if (ev.cursorX >= 0) {
      menuCursorX = ev.cursorX;
      menuCursorY = ev.cursorY;
    }
    // the console window: the caption strip drags, the close button closes,
    // the Submit button runs the line, a completion row picks the command;
    // the highest layer, so its controls eat the cursor from the menu
    std::vector<std::string> completions;
    bool consoleEatsMouse = false;
    static std::string compPrefix, compNavText;  // the typed word; the text the arrows put in
    static int compSel = -1;
    static std::vector<std::string> compDisplay;
    if (console.open) {
      if (!consoleWindow.placed) consoleWindow.Default((float)winW, (float)winH);
      // CConsolePanel's completion list: the commands and variables starting
      // with the typed word (kept while the arrows walk the list), up to 64
      if (console.input != compNavText) {
        compPrefix = console.input;
        compSel = -1;
        compNavText.clear();
      }
      if (!compPrefix.empty() && compPrefix.find(' ') == std::string::npos) {
        const std::string pre = xs::kv::ToLower(compPrefix);
        std::vector<std::string> names = commandNames();
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        for (const std::string& n : names)
          if (n.size() >= pre.size() && xs::kv::ToLower(n).compare(0, pre.size(), pre) == 0) {
            completions.push_back(n);
            if (completions.size() >= 64) break;
          }
      }
      compDisplay.clear();
      for (const std::string& n : completions) {
        const xs::demo::CVar* v = cvars.Find(n);
        compDisplay.push_back(v ? n + " " + v->value : n);
      }
      const int hit = consoleWindow.HitTest((float)menuCursorX, (float)menuCursorY,
                                            text.LineHeight(), completions);
      // the whole window hides the menu part of it: a point over the log's
      // body is "none" for the controls but must not click the menu under it
      const bool inside = menuCursorX >= consoleWindow.x &&
                          menuCursorX < consoleWindow.x + consoleWindow.w &&
                          menuCursorY >= consoleWindow.y &&
                          menuCursorY < consoleWindow.y + consoleWindow.h;
      consoleEatsMouse = hit != 0 || inside || consoleWindow.dragging;
      if (ev.leftPressed) {
        if (hit == 2) {
          console.open = false;
        } else if (hit == 3) {
          { cbuf.AddText(console.SubmitLine()); saveConsoleHistory(); }
        } else if (hit >= 5) {
          console.input = completions[(size_t)(hit - 5)];
        } else if (hit == 1) {
          consoleWindow.dragging = true;
          consoleWindow.dragDx = consoleWindow.x - menuCursorX;
          consoleWindow.dragDy = consoleWindow.y - menuCursorY;
        } else if (hit == -1) {
          consoleWindow.resizing = true;
        } else if (hit == -2) {
          consoleWindow.scroll += 1;
        } else if (hit == -3) {
          consoleWindow.scroll -= 1;
        } else if (hit == 0) {  // the history's text: the selection starts here
          int r = 0, c = 0;
          if (consoleWindow.LogPoint((float)menuCursorX, (float)menuCursorY,
                                     [&](const std::string& t) { return consoleText.Width(t); }, &r, &c)) {
            consoleWindow.selecting = true;
            consoleWindow.hasSel = false;
            consoleWindow.selAR = consoleWindow.selBR = r;
            consoleWindow.selAC = consoleWindow.selBC = c;
            console.inputSelected = false;
          }
        } else if (hit == -4) {  // the track: a page towards the click
          float lx, ly, lw, lh;
          consoleWindow.LogRect(&lx, &ly, &lw, &lh);
          consoleWindow.scroll += (menuCursorY < ly + lh * 0.5f ? 1 : -1) * std::max(1, consoleWindow.visibleRows - 1);
        }
      }
      if (consoleWindow.selecting) {
        int r = 0, c = 0;
        if (consoleWindow.LogPoint((float)menuCursorX, (float)menuCursorY,
                                   [&](const std::string& t) { return consoleText.Width(t); }, &r, &c)) {
          consoleWindow.selBR = r;
          consoleWindow.selBC = c;
          consoleWindow.hasSel = r != consoleWindow.selAR || c != consoleWindow.selAC;
        }
        if (!ev.leftDown) consoleWindow.selecting = false;
      }
      // the wheel over the console scrolls its history (3 rows a notch)
      for (int k = 0; k < ev.keyCount; k++)
        if (inside && ev.keys[k].down && (ev.keys[k].key == 335 || ev.keys[k].key == 336))
          consoleWindow.scroll += ev.keys[k].key == 335 ? 3 : -3;
      if (consoleWindow.resizing) {
        if (ev.leftDown) {
          consoleWindow.w = std::max(300, menuCursorX - consoleWindow.x);
          consoleWindow.h = std::max(200, menuCursorY - consoleWindow.y);
        } else {
          consoleWindow.resizing = false;
        }
      }
      if (consoleWindow.dragging) {
        // the grip keeps the window until the left button is released, even
        // when the cursor leaves the strip mid-drag (the VGUI frame's grab)
        if (ev.leftDown) {
          consoleWindow.x = menuCursorX + consoleWindow.dragDx;
          consoleWindow.y = menuCursorY + consoleWindow.dragDy;
        } else {
          consoleWindow.dragging = false;
        }
      }
    }
    // menu mouse: hover picks the row, the left click activates it (VGUI);
    // the geometry is the MenuLayout the drawing pass shares. The console
    // window on top hides the menu part under itself: no hover, no clicks
    // through it ("the selection stays on New Game while the cursor drags
    // the console" was exactly this missing layering)
    // the GameUI dialogs over the menu take the mouse (the top one)
    bool dialogEatsMouse = false;
    if (vg::Dialog* d = topDialog(); d && !consoleEatsMouse) {
      dialogEatsMouse = true;
      float wheel = 0.f;
      for (int k = 0; k < ev.keyCount; k++)
        if (ev.keys[k].down && (ev.keys[k].key == 335 || ev.keys[k].key == 336))
          wheel += ev.keys[k].key == 335 ? 1.f : -1.f;
      const float mx = (float)menuCursorX, my = (float)menuCursorY;
      const int tab = vg::TabHit(*d, mx, my, uiMeasure);
      if (ev.leftPressed && tab >= 0) {
        d->active = tab;
        d->comboOpen = -1;
      } else {
        // the chapter panels of New Game: a click selects, a second one plays
        bool chapterHit = false;
        if (d == &newGameDlg && ev.leftPressed) {
          for (int slot = 0; slot < 3; slot++) {
            float r[4];
            chapterPanel(slot, r);
            const int idx = newGameFirst + slot;
            if (idx < chapterCount() && vg::Inside(mx, my, r)) {
              chapterHit = true;
              if (idx == newGameSel) startChapter(idx);
              else newGameSel = idx;
            }
          }
        }
        if (!chapterHit) {
          const std::string cmd = vg::Mouse(*d, mx, my, ev.leftPressed, ev.leftDown, text.LineHeight(), wheel);
          if (ev.leftPressed) gameSound.PlayLocal("ui/buttonclick.wav");
          if (cmd == "changed") d->dirty = true;
          if (!cmd.empty()) dialogCommand(*d, cmd);
        }
      }
    }
    if (menuOpen && !consoleEatsMouse && !dialogEatsMouse) {
      const int nRows = (int)menuItems().size();
      if (menuText.LineHeight() > 0.f && nRows > 0) {
        const xs::ui::MenuLayout lay = xs::ui::MenuLayout::Make(
            (float)winW, (float)winH, menuText.LineHeight(), menuPage != MenuPage::Main);
        // the same placement as the drawing (Main.Menu.X/Y, raised above the border)
        xs::ui::MenuLayout lay2 = lay;
        {
          const float s2 = (float)winH / 480.f;
          lay2.left = clientNum("Main.Menu.X", 76.f) * s2;
          float idealY = clientNum("Main.Menu.Y", 240.f) * s2;
          const float tall = lay2.rowH * (float)nRows;
          const float inset = clientNum("Main.BottomBorder", 32.f) * s2;
          if (idealY + tall + inset > (float)winH) idealY = (float)winH - tall - inset;
          lay2.top = idealY + (menuPage != MenuPage::Main ? lay2.rowH : 0.f);
        }
        const int hitRow = lay2.RowAt((float)menuCursorX, (float)menuCursorY, nRows,
                                      lay2.FirstRow(nRows, menuSel));
        static int lastMx = -1, lastMy = -1;
        const bool moved = menuCursorX != lastMx || menuCursorY != lastMy;
        lastMx = menuCursorX;
        lastMy = menuCursorY;
        if (hitRow >= 0) { menuSel = hitRow; menuArmed = true; }
        else if (moved) menuArmed = false;  // the mouse left the items: nothing armed
        menuMouseDown = ev.leftDown && hitRow >= 0;
        if (ev.leftPressed && hitRow >= 0) menuActivate();
      }
    }
    if (ev.resized) {
      winW = ev.width;
      winH = ev.height;
      renderer->Resize(winW, winH);
    }
    if (winH != fontsForH) {
      loadUiFonts();
      fontsForH = winH;
    }
    bool consoleToggled = false;
    // the wheel has no held state: a notch holds MWHEELUP / MWHEELDOWN down for this
    // frame only, so a "+button" bound to it (bind MWHEELDOWN +jump) works like a tap
    keysDown[xs::demo::keys::kWheelUp] = keysDown[xs::demo::keys::kWheelDown] = false;
    for (int k = 0; k < ev.keyCount; k++) {
      xs::platform::KeyEvent ke = ev.keys[k];
      // SDL key codes to the engine's (console.hpp keys::): arrows, modifiers,
      // F-keys, keypad; the mouse buttons and the wheel come as 330..336
      ke.key = xs::demo::EngineKeyFromSdl(ke.key);
      if (ke.key < 0 || ke.key >= 512) continue;
      // the tilde key toggles the console; typing goes to it while it is open
      if (ke.down && (ke.key == '`' || ke.key == '~') && (cvars.Int("con_enable") != 0 || console.open)) {
        setConsole(!console.open);
        consoleToggled = true;
        std::fill(keysDown, keysDown + 512, false);
        continue;
      }
      if (console.open) {
        if (ke.down && xs::platform::CtrlDown() && (ke.key == 'a' || ke.key == 'c' || ke.key == 'x' || ke.key == 'v')) {
          if (ke.key == 'a') {  // the whole entry
            console.SelectAll();
            consoleWindow.hasSel = false;
          } else if (ke.key == 'c' || ke.key == 'x') {
            // the history's selection first, else the selected entry
            const std::string t = consoleWindow.hasSel ? consoleWindow.SelectedText()
                                  : console.inputSelected ? console.input : std::string();
            if (!t.empty()) xs::platform::SetClipboardText(t);
            if (ke.key == 'x' && !consoleWindow.hasSel && console.inputSelected) console.Backspace();
          } else {
            console.Paste(xs::platform::GetClipboardText());
          }
          continue;
        }
        if (!ke.down) {
          keysDown[ke.key] = false;
        } else if (ke.key == 27) {
          // Esc hides the whole GameUI in a game (the console with it); on the
          // main menu only the console closes
          console.open = false;
          consoleOpenedUI = false;
          if (!inBackgroundLevel && player) {
            menuOpen = false;
            xs::platform::SetMouseCapture(true);
          }
        } else if (ke.key == 13) {
          { cbuf.AddText(console.SubmitLine()); saveConsoleHistory(); }
        } else if (ke.key == xs::demo::keys::kPgUp || ke.key == xs::demo::keys::kPgDn) {
          consoleWindow.scroll += (ke.key == xs::demo::keys::kPgUp ? 1 : -1) * std::max(1, consoleWindow.visibleRows - 1);
        } else if (ke.key == 8) {
          console.Backspace();
        } else if ((ke.key == 200 || ke.key == 201) && (console.InHistory() || console.input.empty())) {
          // the history: Up the older lines, Down the newer ones
          if (ke.key == 200) console.HistoryPrev();
          else console.HistoryNext();
        } else if ((ke.key == 200 || ke.key == 201 || ke.key == 9) && !completions.empty()) {
          // the arrows and Tab walk the completion list; the entry takes the item
          const int n = (int)completions.size();
          compSel = ke.key == 200 ? (compSel <= 0 ? n - 1 : compSel - 1) : (compSel + 1) % n;
          console.input = completions[(size_t)compSel] + " ";
          compNavText = console.input;
        } else if (ke.key == 9) {
          console.Complete(commandNames, argCompleter);  // an argument (map names, keys, cfgs)
        }
        continue;
      }
      // a GameUI dialog on top takes the keys: Esc closes, Enter is its default
      // button, the key list waits for the new key of a binding
      if (vg::Dialog* d = topDialog(); d && menuOpen) {
        if (ke.down) {
          if (d == &optionsDlg && d->waitingKey) {
            if (ke.key != 27 && ke.key != xs::demo::keys::kMouse1 && d->keyRow >= 0 &&
                d->keyRow < (int)d->keyRows.size()) {
              binds.Bind(ke.key, d->keyRows[(size_t)d->keyRow].command);  // the key's old binding goes
            }
            if (ke.key != xs::demo::keys::kMouse1) { d->waitingKey = false; d->dirty = true; }
          } else if (ke.key == 27) {
            if (d == &gammaDlg) dialogCommand(*d, "close");  // Close restores the gamma
            else d->open = false;
          } else if (ke.key == 13) {
            dialogCommand(*d, d == &optionsDlg || d == &advDlg || d == &gammaDlg || d == &keyAdvDlg ? "ok"
                              : d == &quitDlg ? "quitok"
                              : d == &changeGameDlg ? "changegameok"
                              : d == &languageDlg ? "languageok" : "play");
          } else if (d == &newGameDlg && (ke.key == 202 || ke.key == 203)) {
            dialogCommand(*d, ke.key == 203 ? "next" : "prev");
          }
        }
        continue;
      }
      if (menuOpen) {
        if (ke.down) {
          const int n = (int)menuItems().size();
          const std::vector<xs::demo::SettingRow> rows =
              settingsPage() ? xs::demo::SettingsPage(pageKey(), vulkanUsable)
                             : std::vector<xs::demo::SettingRow>();
          if (ke.key == 200) {
            menuSel = menuArmed ? (menuSel + n - 1) % n : n - 1;
            menuArmed = true;
          } else if (ke.key == 201) {
            menuSel = menuArmed ? (menuSel + 1) % n : 0;
            menuArmed = true;
          } else if (settingsPage() && menuSel < (int)rows.size() &&
                     (ke.key == 202 || ke.key == 203 || ke.key == 13)) {
            // Left, Right and Enter change the row; a page row opens its page
            std::string action;
            const int dir = ke.key == 202 ? -1 : (ke.key == 203 ? 1 : 0);
            const xs::demo::SettingRow& row = rows[(size_t)menuSel];
            const xs::demo::CVar* apiVar = cvars.Find("r_api");
            const std::string before = apiVar ? apiVar->value : std::string();
            xs::demo::ApplyRow(row, cvars, dir, &action);
            if (row.cvar == "r_api") {
              // skip the APIs this build cannot create, in the direction of the change
              const std::string tried = cvars.Find("r_api")->value;
              for (int k = 0; k < 3 && !rendererAvailable(cvars.Find("r_api")->value); k++)
                xs::demo::ApplyRow(row, cvars, dir, &action);
              if (!rendererAvailable(tried))
                console.Print(tried + " is not built into this version");
              const std::string now = cvars.Find("r_api")->value;
              if (now != before) {
                // an API picked here is a manual choice: the next start keeps it
                // instead of the analyzer picking Vulkan again
                const std::string autoBefore =
                    cvars.Find("r_api_auto") ? cvars.Find("r_api_auto")->value : "1";
                cvars.Set("r_api_auto", "0");
                writeConfig();
                // the window and the renderer are created again on the same map
                changeLevelWith(std::filesystem::path(mapPath).stem().string(),
                                {"--api", now, "--menu"});
                // only reached when the restart did not happen
                cvars.Set("r_api", before);
                cvars.Set("r_api_auto", autoBefore);
                writeConfig();
              }
            }
            runSettingsAction(action);
          } else if (ke.key == 13) {
            if (menuArmed) menuActivate();
          } else if (ke.key == 27) {
            if (menuPage != MenuPage::Main) { menuPage = parentPage(); menuSel = 0; }
            else if (!inBackgroundLevel && player) {  // the main menu has no game to return to
              menuOpen = false;
              xs::platform::SetMouseCapture(true);  // back to the game's mouse
            }
          }
        }
        continue;
      }
      // Esc closes the weapon selection panel before anything else
      if (ke.down && ke.key == 27 && weapons.SelectionOpen()) {
        weapons.Cancel();
        continue;
      }
      // only the press opens the menu: the release of the same key must not reopen it
      if (ke.down && ke.key == 27) {
        // Esc in the game opens the start menu with the in-game entries
        menuOpen = true;
        menuInGame = true;
        menuPage = MenuPage::Main;
        menuSel = 0;
        xs::platform::SetMouseCapture(false);  // the menu cursor is free
        std::fill(keysDown, keysDown + 512, false);
        continue;
      }
      // dead: after a moment any key restarts the map (no saved game to load yet)
      // PlayerDeathThink: once dead, every button has to be up first
      // (LIFE_RESPAWNABLE), then any press respawns (single player: the map)
      if (dead && ke.down && deathReleased) {
        pendingMap = std::filesystem::path(mapPath).stem().string();
        continue;
      }
      // the game's bindings (Source semantics): a press runs the bound commands;
      // "+name" commands are buttons, held while their key is down (the button
      // state is read from the held keys, see buttonDown), so the release needs
      // no "-name". The menu and the console eat their keys earlier in this loop.
      // GMod's physgun owns the wheel while it carries an object: scrolling
      // moves the object along the beam, it must not also open the weapon
      // selection and switch away (which dropped the beam).
      const bool wheelForPhysgun =
          (ke.key == xs::demo::keys::kWheelUp || ke.key == xs::demo::keys::kWheelDown) &&
          app.physProps.Holding() && weapons.Current() &&
          weapons.Current()->kind == xs::demo::WeaponDef::Kind::Physgun;
      if (ke.down && !keysDown[ke.key] && !wheelForPhysgun) {
        if (const std::string* bound = binds.Find(ke.key)) {
          for (const std::string& part : xs::demo::SplitCommands(*bound)) {
            std::string c2;
            std::vector<std::string> a2;
            xs::demo::ParseLine(part, c2, a2);
            if (c2.empty() || c2[0] == '+' || c2[0] == '-') continue;  // buttons: the held state
            cbuf.AddText(part);
          }
        }
      }
      // the wheel's release comes in the same frame as its press: it is dropped
      if (!ke.down && (ke.key == xs::demo::keys::kWheelUp || ke.key == xs::demo::keys::kWheelDown)) continue;
      keysDown[ke.key] = ke.down;
    }
    // (a Ctrl combination types nothing)
    if (console.open && !consoleToggled && !xs::platform::CtrlDown()) console.Type(ev.text);
    consoleWindow.inputSelected = console.inputSelected;
    if (console.open) ev.mouseX = ev.mouseY = 0;  // no mouse look while typing
    if (menuOpen) {
      std::fill(keysDown, keysDown + 512, false);  // the world is paused behind the menu
      ev.mouseX = ev.mouseY = 0;
    }

    // headless test hook: XS_NOMOUSE ignores the mouse look (repeatable views)
    static const bool noMouse = std::getenv("XS_NOMOUSE") != nullptr;
    if (noMouse) ev.mouseX = ev.mouseY = 0;
    // the dead keep the angles they died with (CGameMovement::PlayerMove:
    // IsDead -> m_vecAngles = m_vecOldAngles): no mouse look
    if (dead && player && !flyMode) ev.mouseX = ev.mouseY = 0;
    // mouse look
    const float mouseScale = 0.12f * cvars.Float("sensitivity");
    yaw -= ev.mouseX * mouseScale;
    pitch -= ev.mouseY * mouseScale * (cvars.Int("m_invert") ? -1.f : 1.f);
    if (pitch > 89.f) pitch = 89.f;
    if (pitch < -89.f) pitch = -89.f;
    float rad = 3.14159265f / 180.f;
    float sy = std::sinf(yaw * rad), cy = std::cosf(yaw * rad);
    float sp = std::sinf(pitch * rad), cp = std::cosf(pitch * rad);
    xs::Vec3 fwd(cy * cp, sy * cp, sp);
    // right = forward x up (right-handed, Z-up); the reverse made A and D swap
    xs::Vec3 right = fwd.Cross(xs::Vec3(0, 0, 1));
    float rl = right.Length();
    right = rl > 1e-5f ? right * (1.f / rl) : xs::Vec3(1, 0, 0);
    xs::Vec3 up(0, 0, 1);
    // the view punch (m_vecPunchAngle, Source pitch/yaw/roll degrees): a damped
    // torsional spring (CGameMovement::DecayPunchAngle: damping 9, spring 65);
    // the drawn view and the shots look along the eye angles plus the punch
    // (CalcPlayerView, GetAutoaimVector), the movement along the eye angles alone
    static float punch[3] = {0.f, 0.f, 0.f}, punchVel[3] = {0.f, 0.f, 0.f};
    {
      const float pdt = (player && (menuOpen || console.open || userPaused)) ? 0.f : std::min(dt, 0.1f);
      const float l2 = punch[0] * punch[0] + punch[1] * punch[1] + punch[2] * punch[2];
      const float v2 = punchVel[0] * punchVel[0] + punchVel[1] * punchVel[1] + punchVel[2] * punchVel[2];
      if (l2 > 0.001f || v2 > 0.001f) {
        const float damping = std::max(0.f, 1.f - 9.f * pdt);
        const float spring = std::clamp(65.f * pdt, 0.f, 2.f);
        for (int k = 0; k < 3; k++) {
          punch[k] += punchVel[k] * pdt;
          punchVel[k] *= damping;
          punchVel[k] -= punch[k] * spring;
        }
        punch[0] = std::clamp(punch[0], -89.f, 89.f);
        punch[1] = std::clamp(punch[1], -179.f, 179.f);
        punch[2] = std::clamp(punch[2], -89.f, 89.f);
      } else {
        punch[0] = punch[1] = punch[2] = punchVel[0] = punchVel[1] = punchVel[2] = 0.f;
      }
    }
    // the punched view: Source's pitch is positive down, this one positive up
    const float vpPitch = std::clamp(pitch - punch[0], -89.f, 89.f), vpYaw = yaw + punch[1];
    const xs::Vec3 viewFwd(std::cos(vpYaw * rad) * std::cos(vpPitch * rad), std::sin(vpYaw * rad) * std::cos(vpPitch * rad),
                           std::sin(vpPitch * rad));
    xs::Vec3 viewUp = up;
    if (std::fabs(punch[2]) > 1e-4f) {  // the roll turns the up vector about the view
      xs::Vec3 r = viewFwd.Cross(xs::Vec3(0, 0, 1));
      r = r * (1.f / std::max(1e-5f, r.Length()));
      const xs::Vec3 u = r.Cross(viewFwd);
      viewUp = u * std::cos(punch[2] * rad) + r * std::sin(punch[2] * rad);
    }
    // the same env_fog_controller block the world shader uses, given to the
    // lit (prop/model) shader too: without it the props stay bright inside a
    // fog volume while the world dissolves (SDK common_ps_fxc.h CalcRangeFog)
    {
      float fc[3] = {app.fog.color1[0], app.fog.color1[1], app.fog.color1[2]};
      if (app.fog.blend) {
        const xs::Vec3 d(app.fog.dir[0], app.fog.dir[1], app.fog.dir[2]);
        const float len = d.Length();
        float t = 0.5f;
        if (len > 1e-6f) t = 0.5f + 0.5f * (viewFwd.Dot(d) / len);
        for (int c = 0; c < 3; c++) fc[c] += (app.fog.color2[c] - fc[c]) * t;
      }
      if (app.fog.on && cvars.Int("r_fog") != 0) {
        const xs::demo::CVar* fogCvar = cvars.Find("r_fogcolor");
        const std::string fcol = fogCvar ? fogCvar->value : std::string();
        if (!fcol.empty() && std::sscanf(fcol.c_str(), "%f %f %f", &fc[0], &fc[1], &fc[2]) != 3)
          fc[0] = app.fog.color1[0];
        const float fs = cvars.Float("r_fogstart"), fe = cvars.Float("r_fogend");
        renderer->SetWorldFog(fc, fs >= 0.f ? fs : app.fog.start,
                              fe >= 0.f ? fe : app.fog.end, app.fog.maxDensity, camPos);
      }
      else
        renderer->SetWorldFog(fc, 1e9f, 2e9f, 0.f, camPos);
    }

    // the buttons of this frame (+forward, +jump, ...: Source's in_* state)
    const bool inForward = buttonDown("+forward"), inBack = buttonDown("+back");
    const bool inLeft = buttonDown("+moveleft"), inRight = buttonDown("+moveright");
    const bool inJump = buttonDown("+jump"), inDuck = buttonDown("+duck");
    const bool inSpeed = buttonDown("+speed");
    const bool inUp = buttonDown("+moveup"), inDownMove = buttonDown("+movedown");
    vprof.Begin("simulation");
    // the simulation time follows host_timescale (slow motion, fast forward);
    // the mouse look and the fps counter stay in real time
    // single player stops while the GameUI or the console is up, or after `pause`
    const bool simPaused = player && !inBackgroundLevel && (menuOpen || console.open || userPaused);
    const float simDt = simPaused ? 0.f : dt * cvars.Float("host_timescale");
    if (player && !flyMode) {
      // walk: map-space wish direction from yaw; the eye sits at standing height
      const float cyaw = std::cos(yaw * rad), syaw = std::sin(yaw * rad);
      float wx = 0.f, wy = 0.f;
      if (inForward) { wx += cyaw; wy += syaw; }
      if (inBack) { wx -= cyaw; wy -= syaw; }
      if (inRight) { wx += syaw; wy -= cyaw; }   // right = forward x up
      if (inLeft) { wx -= syaw; wy += cyaw; }
      // the walk input each tick: the duck key (LCTRL or C) and the held jump
      // (the SDK's CheckJumpButton reads the button state every tick)
      player->SetDuck(inDuck);
      player->SetGravity(cvars.Float("sv_gravity"));
      player->SetJumpHeld(inJump);
      // the suit's power lives in the player (SuitPower_Update per tick): the
      // sprint drains 12.5/s while moving, the flashlight 2.222/s; the
      // flashlight goes off when the power runs out
      player->SetSuit(hasSuit);
      player->SetWalkHeld(buttonDown("+walk"));
      player->SetOtherDrain(flashlightOn ? 2.222f : 0.f);
      const bool wantSprint = inSpeed;
      player->SetForwardMove(cyaw, syaw, sp, ((inForward ? 1.f : 0.f) - (inBack ? 1.f : 0.f)) *
                                             cvars.Float("cl_forwardspeed"));
      player->SetWish(wx, wy, wantSprint);
      if (dead) {
        player->SetWish(0.f, 0.f, false);  // the dead do not move
        player->SetForwardMove(0.f, 0.f, 0.f, 0.f);
      }
      if (dead && !deathReleased && tNow - deathTime > 1.0) {
        bool any = false;
        for (int k = 0; k < 512 && !any; k++) any = keysDown[k];
        deathReleased = !any;
      }
      if (player && !flyMode && !dead) {
        // Source's player shadow pushes props out of the hull before the
        // movement trace, so the trace sees a solid, not a pass-through
        const bool propPush = cvars.Int("r_proppush") != 0;
        player->SetPropSolid(propPush);
        if (propPush) {
          float ff[3], vv[3];
          player->Feet(ff);
          player->Velocity(vv);
          app.physProps.PlayerPush(xs::Vec3(ff[0], ff[1], ff[2]),
                                   player->IsDucked() ? 36.f : 72.f,
                                   xs::Vec3(vv[0], vv[1], vv[2]), simDt);
        }
      }
      player->Tick(simDt);
      auxPower = player->AuxPower();
      if (auxPower <= 0.f && flashlightOn) setFlashlight(false);
      if (const int ss = player->TakeSprintSound())
        gameSound.PlayLocal(ss == 1 ? "HL2Player.SprintStart" : "HL2Player.SprintNoPower");
      // item_suit (CItemSuit::MyTouch): touching it equips the suit
      if (!hasSuit && !flyMode && !dead) {
        float f[3];
        player->Feet(f);
        for (const xs::Vec3& at : suitItems)
          if (std::fabs(at.x - f[0]) < 32.f && std::fabs(at.y - f[1]) < 32.f && at.z > f[2] - 24.f &&
              at.z < f[2] + 80.f) {
            hasSuit = true;
            // (HL2 speaks the HEV sentence !HEV_AAx here: the sentence system is not in yet)
            console.Print("HEV suit equipped");
            break;
          }
      }
      // fall damage (CheckFalling + CSingleplayRules::FlPlayerFallDamage): a
      // landing faster than PLAYER_MAX_SAFE_FALL_SPEED 526.5 hurts by the excess
      // times 100 / (PLAYER_FATAL_FALL_SPEED 922.5 - 526.5); noclip lands nothing
      {
        const float land = player->TakeLandSpeed();
        if (land > 526.5f && !flyMode) {
          damagePlayer((land - 526.5f) * 100.f / (922.5f - 526.5f));
          std::vector<std::string> snd = {"player/pl_fallpain3.wav"};
          runCommand("play", snd);
        }
      }
      // trigger_hurt: the touching player takes damage * 0.5 every half second
      if (!flyMode) {
        float f[3];
        player->Feet(f);
        const xs::Vec3 at(f[0], f[1], f[2]);
        for (HurtTrigger& h : hurtTriggers) {
          const bool touch = xs::BoxTouchesModel(app.world, h.model, at - app.world.modelOffset[(size_t)h.model],
                                                 xs::Vec3(-16, -16, 0), xs::Vec3(16, 16, 72));
          if (touch && (!h.touching || tNow >= h.next)) {
            damagePlayer(h.damage * 0.5f);
            h.next = tNow + 0.5;
          }
          h.touching = touch;
        }
      }
      // the map's entity I/O: the logic entities and the triggers run on the simulation clock
      if (app.ioWorld) {
        ioClock += simDt;
        ioPlayerValid = player != nullptr && !flyMode;
        if (ioPlayerValid) {
          float f[3];
          player->Feet(f);
          ioFeet = xs::Vec3(f[0], f[1], f[2]);
        }
        app.ioWorld->Update(ioClock);
        SyncBrushEntities(player && !flyMode ? player.get() : nullptr);
      }
      if (std::getenv("XS_DEBUGJUMP") != nullptr) {
        static int dbgTick = 0;
        if (dbgTick++ % 30 == 0 || inJump || !player->OnGround()) {
          float f[3];
          player->Feet(f);
          float v[3];
          player->Velocity(v);
          const bool inWater = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                              xs::Vec3(f[0], f[1], f[2] + 2.f), xs::Vec3(f[0], f[1], f[2] + 2.f),
                                                              0x20).startSolid;
          std::printf("[jump] t=%.3f x=%.1f y=%.1f water=%d held=%d ground=%d vel=%.1f z=%.2f speed2d=%.1f aux=%.1f spr=%d\n", tNow,
                      f[0], f[1], (int)inWater, (int)inJump, (int)player->OnGround(), player->DebugVerticalSpeed(), f[2],
                      std::hypot(v[0], v[1]), player->AuxPower(), (int)player->IsSprinting());
        }
      }
      float feet[3];
      player->Feet(feet);
      camPos[0] = feet[0];
      camPos[1] = feet[1];
      // the dead player's view offset is VEC_DEAD_VIEWHEIGHT 14 (Event_Killed
      // sets it at once; the client's interpolation of the networked view
      // offset spreads the drop over its 0.1 s window)
      float eye = player->EyeHeight();  // 64 standing, 28 ducked
      if (dead) {
        if (deathEye < 0.f) deathEye = eye;
        const float k = std::min(1.f, (float)(tNow - deathTime) / 0.1f);
        eye = deathEye + (14.f - deathEye) * k;
      } else {
        deathEye = -1.f;
      }
      camPos[2] = feet[2] + eye;
      static const bool printCam = std::getenv("XS_PRINTCAM") != nullptr;
      static double lastPrintT = 0;
      if (printCam && tNow - lastPrintT >= 1.0) {
        lastPrintT = tNow;
        std::printf("[cam] %.1f %.1f %.1f\n", camPos[0], camPos[1], camPos[2]);
      }
    } else {
      // noclip (Source CGameMovement::FullNoClipMove): the wish velocity along
      // the view (pitch included) from cl_forwardspeed/cl_sidespeed times
      // sv_noclipspeed, +speed halves it; capped at sv_maxspeed * sv_noclipspeed;
      // accelerated by sv_noclipaccelerate, then the sv_friction bleed
      float factor = cvars.Float("sv_noclipspeed");
      const float maxspeed = cvars.Float("sv_maxspeed") * factor;
      if (inSpeed) factor *= 0.5f;
      const float fmove = ((inForward ? 1.f : 0.f) - (inBack ? 1.f : 0.f)) *
                          cvars.Float("cl_forwardspeed") * factor;
      const float smove = ((inRight ? 1.f : 0.f) - (inLeft ? 1.f : 0.f)) *
                          cvars.Float("cl_sidespeed") * factor;
      const float umove = ((inUp ? 1.f : 0.f) - (inDownMove ? 1.f : 0.f)) *
                          cvars.Float("cl_upspeed") * factor;
      xs::Vec3 wish = fwd * fmove + right * smove;
      wish.z += umove;
      float wishspeed = wish.Length();
      xs::Vec3 wishdir = wishspeed > 1e-4f ? wish * (1.f / wishspeed) : xs::Vec3(0, 0, 0);
      if (wishspeed > maxspeed) wishspeed = maxspeed;
      const float accel = cvars.Float("sv_noclipaccelerate");
      if (accel > 0.f && simDt > 0.f) {
        const float add = wishspeed - noclipVel.Dot(wishdir);
        if (add > 0.f) noclipVel = noclipVel + wishdir * std::min(accel * simDt * wishspeed, add);
        const float spd = noclipVel.Length();
        if (spd < 1.f) {
          noclipVel = xs::Vec3(0, 0, 0);
        } else {
          const float control = spd < maxspeed / 4.f ? maxspeed / 4.f : spd;
          const float drop = control * cvars.Float("sv_friction") * simDt;
          noclipVel = noclipVel * (std::max(spd - drop, 0.f) / spd);
        }
      } else {
        noclipVel = wishdir * wishspeed;
      }
      camPos[0] += noclipVel.x * simDt;
      camPos[1] += noclipVel.y * simDt;
      camPos[2] += noclipVel.z * simDt;
    }
    // previous eye position, for the cl_showpos velocity of the fly mode
    float camVel[3] = {0.f, 0.f, 0.f};
    if (hasPrevCam && dt > 1e-6f) {
      camVel[0] = (camPos[0] - prevCam[0]) / dt;
      camVel[1] = (camPos[1] - prevCam[1]) / dt;
      camVel[2] = (camPos[2] - prevCam[2]) / dt;
    }
    std::memcpy(prevCam, camPos, sizeof prevCam);
    hasPrevCam = true;

    xs::Vec3 eye(camPos[0], camPos[1], camPos[2]);
    // thirdperson: the camera is pulled back along the view (sv_cheats only);
    // the eye position itself stays where the player is for cl_showpos
    if (thirdPerson && player) {
      const float dist = cvars.Float("cam_idealdist");
      eye = eye - fwd * dist;  // TODO: a collision sweep so the camera never enters a wall
    }
    xs::Mat4 view = xs::Mat4::LookAt(eye, eye + viewFwd, viewUp);
    // fov_desired is the horizontal angle at 4:3: the vertical one stays for any width.
    // The crossbow's scope (CWeaponCrossbow::ToggleZoom) sets 20 degrees in 0.1 s
    // and returns in 0.2 s.
    const float baseFov = cvars.Float("fov_desired");
    static float zoomFovCur = 0.f;
    if (zoomFovCur <= 0.f) zoomFovCur = baseFov;
    const float zoomWanted = weapons.Zoomed() ? weapons.ZoomFov() : baseFov;
    {
      const float span = std::max(1.f, std::abs(baseFov - weapons.ZoomFov()));
      const float rate = span / (weapons.Zoomed() ? 0.1f : 0.2f);
      const float step = rate * std::max(0.f, dt);
      const float delta = zoomWanted - zoomFovCur;
      zoomFovCur += std::clamp(delta, -step, step);
    }
    const float vfov = 2.f * std::atan(std::tan(zoomFovCur * 0.5f * 3.14159265f / 180.f) * 0.75f) *
                       180.f / 3.14159265f;
    // Source's view.cpp: env_fog_controller's "farz" is the view's far plane
    const float viewFar = app.fog.farz > 1024.f ? std::min(app.fog.farz, 131072.f) : 65536.f;
    xs::Mat4 proj = xs::Mat4::Perspective(vfov, (float)winW / (float)winH, 4.f, viewFar);
    // Temporal AA: Halton(2,3) subpixel jitter on the 3D projection. The shadow
    // and camera-feed passes keep their unjittered matrices; the view model is
    // jittered with the main view. History is reset on a map change/resize.
    static xs::Mat4 taaPrevVP;
    static float taaPrevJitter[2] = {0.f, 0.f};
    static uint64_t taaFrame = 0;
    static bool taaHavePrev = false;
    static std::string taaMap;
    const bool taaOn = cvars.Int("r_taa") != 0 && !xs::build::kLegacy;
    bool taaReset = false;
    if (!taaOn) {
      taaHavePrev = false;
    } else {
      if (!taaHavePrev || mapPath != taaMap) taaReset = true;
      taaMap = mapPath;
    }
    float taaJitterX = 0.f, taaJitterY = 0.f;
    const xs::Mat4 vpUnjittered = proj * view;
    xs::Mat4 vp = vpUnjittered;
    if (taaOn) {
      auto halton = [](uint32_t i, uint32_t base) {
        float f = 1.f, r = 0.f;
        while (i) { f /= (float)base; r += f * (float)(i % base); i /= base; }
        return r;
      };
      const uint32_t i = (uint32_t)(taaFrame % 16) + 1;
      taaJitterX = halton(i, 2) - 0.5f;
      taaJitterY = halton(i, 3) - 0.5f;
      xs::Mat4 jittered = proj;
      jittered.m[8] += 2.f * taaJitterX / (float)winW;
      jittered.m[9] += 2.f * taaJitterY / (float)winH;
      vp = jittered * view;
    }

    // the menu's rollover sound when another row is armed
    {
      static int lastSel = -1;
      static bool lastArmed = false;
      const bool armedNow = menuOpen && menuArmed && !optionsDlg.open && !newGameDlg.open && !quitDlg.open &&
                            !advDlg.open && !gammaDlg.open && !keyAdvDlg.open;
      if (armedNow && (!lastArmed || menuSel != lastSel)) gameSound.PlayLocal("ui/buttonrollover.wav");
      lastArmed = armedNow;
      lastSel = menuSel;
    }
    // +use picks a physics prop up or drops it; +attack throws it
    static bool useCarry = false;      // the hands carry a prop (+use): the weapon is holstered
    static double carryHideAt = 0.0;   // the holster animation is over: the view model hides
    static int carryWeapon = -1;       // the weapon the pickup controller holstered
    static bool carryWaitRelease = false;  // the drop click must not fire the weapon
    bool carryDroppedThisFrame = false;  // the drop click is not a weapon attack
    {
      static bool useWas = false, attackWas = false;
      const bool useNow = buttonDown("+use"), attackNow = buttonDown("+attack");
      if (!simPaused && player && !flyMode && !dead && !menuOpen) {
        const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
        if (useNow && !useWas) {
          if (app.physProps.Holding()) app.physProps.Drop();
          else if (UseBrushEntity(eyeV, fwd)) {
            // a door or a button took the use
          } else if (app.physProps.Pickup(eyeV, fwd, yaw)) {
            gameSound.PlayLocal("common/wpn_select.wav");
            // CPlayerPickupController::Init: the active weapon is holstered
            // while the hands carry the object (ACT_VM_HOLSTER, then hidden)
            useCarry = true;
            carryWeapon = weapons.CurrentIndex();
            if (const xs::demo::WeaponDef* w = weapons.Current()) {
              viewModel.Play(w->viewModel, "ACT_VM_HOLSTER", tNow, true);
              carryHideAt = tNow + std::max(0.05f, viewModel.Duration(w->viewModel, "ACT_VM_HOLSTER"));
            } else {
              carryHideAt = tNow;
            }
          }
        }
        // +attack (LMB) lets a carried prop go, as in the game (the weapons do not fire meanwhile)
        const bool gravGun = weapons.Current() && weapons.Current()->kind == xs::demo::WeaponDef::Kind::Physcannon;
        if (attackNow && !attackWas && app.physProps.Holding() && !gravGun) {
          app.physProps.Drop();
          carryDroppedThisFrame = true;
          carryWaitRelease = true;
        }
      }
      if (menuOpen || dead || !player) app.physProps.Drop();
      // the carried object is gone (dropped, thrown, torn away): Deploy, the
      // weapon comes back with ACT_VM_DRAW
      if (useCarry && !app.physProps.Holding()) {
        useCarry = false;
        // CPlayerPickupController::Deploy: the weapon that was active when the
        // hands took the object comes back, not a slot the player tried to
        // choose while both hands were full
        if (carryWeapon >= 0 && carryWeapon < (int)weapons.All().size()) {
          if (weapons.CurrentIndex() != carryWeapon) weapons.Select(carryWeapon);
          else weapons.CancelPendingSwitch();
          const xs::demo::WeaponDef& w = weapons.All()[(size_t)carryWeapon];
          if (!dead) viewModel.Play(w.viewModel, "ACT_VM_DRAW", tNow);
        } else if (const xs::demo::WeaponDef* w = weapons.Current()) {
          if (!dead) viewModel.Play(w->viewModel, "ACT_VM_DRAW", tNow);
        }
        carryWeapon = -1;
      }
      if (!attackNow) carryWaitRelease = false;
      useWas = useNow;
      attackWas = attackNow;
    }
    // the weapons: the selection panel (+attack takes the highlighted weapon and the
    // panel eats the attack), the trigger (+attack, held for the automatic guns), +reload
    // the physgun beam is handed to the view-model pass: it has to be drawn
    // after the gun has written depth, with the world projection.
    static bool physgunBeamOn = false;
    static xs::Vec3 physgunBeamFrom, physgunBeamTo;
    xs::demo::WeaponEvents wev;
    if (!weaponsLoaded && app.sourceMaterials) {
      std::string missing;
      weapons.Load(app.sourceMaterials->Files(), &missing, hl2Game);
      weaponsLoaded = true;
      if (!missing.empty()) std::printf("[weapons] scripts missing: %s\n", missing.c_str());
      std::printf("[weapon] loaded %zu definitions (scripts/fallbacks, physgun %s)\n",
                  weapons.All().size(), hl2Game ? "enabled" : "off");
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[weapon] loaded %zu definitions (scripts/fallbacks)\n", weapons.All().size());
    }
    if (!captionsLoaded && app.sourceMaterials) {
      captionsLoaded = true;
      std::string capFile;
      bool capOk = false, capCompiled = false;
      // Source's runtime path first: the compiled CRC dictionary/UTF-16 blocks.
      auto tryDat = [&](const std::string& lang) {
        if (capOk) return;
        const std::string path = "resource/closecaption_" + lang + ".dat";
        std::vector<uint8_t> d;
        if (!app.sourceMaterials->Files().ReadFile(path, d) || d.empty()) return;
        if (captionTable.LoadCompiled(d)) {
          capOk = true;
          capCompiled = true;
          capFile = path;
        }
      };
      auto tryTxt = [&](const std::string& lang) {
        if (capOk) return;
        const std::string path = "resource/closecaption_" + lang + ".txt";
        std::vector<uint8_t> t;
        if (!app.sourceMaterials->Files().ReadFile(path, t) || t.empty()) return;
        if (captionTable.Load(t)) {
          capOk = true;
          capFile = path;
        }
      };
      tryDat(languageName);
      if (!capOk && languageName != "english") tryDat("english");
      if (!capOk) {
        tryTxt(languageName);
        if (!capOk && languageName != "english") tryTxt("english");
      }
      std::vector<uint8_t> s;
      const bool sentOk = app.sourceMaterials->Files().ReadFile("scripts/sentences.txt", s) &&
                          sentenceTable.Load(s);
      std::printf("[caption] %zu closecaption tokens%s, %zu sentences\n", captionTable.Size(),
                  capCompiled ? " (compiled .dat)" : "", sentenceTable.Size());
      if (std::getenv("XS_WPNDIAG") || cvars.Int("cc_captiontrace"))
        std::printf("[caption] %s: %s%s, sentences: %s\n", capFile.c_str(),
                    capOk ? "loaded" : "missing", capCompiled ? " (compiled)" : "",
                    sentOk ? "loaded" : "missing");
    }
    // logic_choreographed_scene requests from map I/O
    for (const std::string& file : pendingScenes) {
      if (!app.sourceMaterials) continue;
      std::vector<uint8_t> b;
      std::string path = file;
      if (path.find('/') == std::string::npos) path = "scenes/" + path + ".vcd";
      if (!app.sourceMaterials->Files().ReadFile(path, b) || b.empty()) {
        console.Print("scene not found: " + path);
        continue;
      }
      std::string text(b.begin(), b.end());
      if (text.size() >= 2 && (uint8_t)text[0] == 0xFF && (uint8_t)text[1] == 0xFE)
        text = xs::demo::DecodeCaptionText(b);
      xs::demo::Scene sc;
      if (!xs::demo::ParseScene(text, sc)) {
        console.Print("cannot parse " + path);
        continue;
      }
      scenePlayer.Start(std::move(sc), xs::platform::TimeSeconds());
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[scene] map entity start %s (%zu events)\n", path.c_str(),
                    scenePlayer.Current().events.size());
    }
    pendingScenes.clear();
    // text-VCD / choreo scene clock: a speak event resolves its sentence sound
    // and closecaption token; the other event types are reported for now.
    if (scenePlayer.Running()) {
      for (const xs::demo::SceneEvent& e : scenePlayer.Tick(tNow)) {
        if (e.type == "speak") {
          const std::string speaker = e.actor.empty() ? "scene" : e.actor;
          dialogue.Enqueue({speaker, e.param, std::max(0.4f, e.end - e.start), 0, false}, tNow);
          if (std::getenv("XS_WPNDIAG") || cvars.Int("cc_captiontrace"))
            std::printf("[scene] queue speak %s actor=%s param=%s\n", e.name.c_str(),
                        speaker.c_str(), e.param.c_str());
        } else if (std::getenv("XS_WPNDIAG")) {
          std::printf("[scene] event %s %s actor=%s channel=%s at %.2f\n", e.type.c_str(),
                      e.name.c_str(), e.actor.c_str(), e.channel.c_str(), e.start);
        }
      }
    }
    // model-side facial mapping: a scene actor with the same name as an NPC
    // sends its gesture/expression/phoneme weights to the agent's model state
    if (scenePlayer.Running()) {
      for (xs::npc::Agent& a : npcAgents) {
        const xs::demo::ActorState* st = scenePlayer.Actor(a.name);
        if (!st) continue;
        xs::demo::FacialController& face = npcFaces[a.name];
        face.Apply(*st);
        const bool changed = a.gesture != st->gesture || a.expression != st->expression ||
                             a.sequence != st->sequence || a.speaking != st->speaking ||
                             a.flex != st->flex;
        a.gesture = st->gesture;
        a.expression = st->expression;
        a.sequence = st->sequence;
        a.speaking = st->speaking;
        a.flex = face.State().flex;
        if (changed && std::getenv("XS_WPNDIAG"))
          std::printf("[facial] %s gesture=%s expression=%s sequence=%s speaking=%d flex=%zu\n",
                      a.name.c_str(), a.gesture.c_str(), a.expression.c_str(), a.sequence.c_str(),
                      (int)a.speaking, a.flex.size());
      }
    }
    // the per-speaker dialogue queue: overlapping actors start together, the
    // same actor waits unless interrupted by a higher priority
    for (const xs::demo::DialogueLine& line : dialogue.Tick(tNow)) {
      std::string token = sentenceTable.CaptionFor(line.sentence);
      if (token.empty() && captionTable.Has(line.sentence)) token = line.sentence;
      std::string text = captionTable.Get(token);
      if (text.empty()) text = line.sentence;
      if (cvars.Int("cc_subtitles") != 0) captions.Show(text, tNow, line.duration);
      std::string sound = sentenceTable.SoundFor(line.sentence);
      if (!sound.empty()) {
        if (sound.size() < 4 || sound.substr(sound.size() - 4) != ".wav") sound += ".wav";
        gameSound.Emit(sound, xs::Vec3(camPos[0], camPos[1], camPos[2]), 1.f);
      }
      if (std::getenv("XS_WPNDIAG") || cvars.Int("cc_captiontrace"))
        std::printf("[dialogue] start %s sentence=%s caption=%s sound=%s\n", line.speaker.c_str(),
                    line.sentence.c_str(), token.c_str(), sound.c_str());
    }
    // the map's weapon_* entities: a physics prop on the floor and a touch pickup
    if (weaponsLoaded && !weaponPickupsSpawned && app.sourceMaterials) {
      weaponPickupsSpawned = true;
      const std::vector<xs::Entity> mapEnts = xs::ParseEntityBlock(app.world.entityBlock);
      for (const xs::Entity& e : mapEnts) {
        const std::string* cls = e.GetClassname();
        if (!cls || cls->rfind("weapon_", 0) != 0) continue;
        const int wi = weapons.IndexOf(*cls);
        if (wi < 0) continue;
        const xs::demo::WeaponDef& def = weapons.All()[(size_t)wi];
        float org[3] = {0.f, 0.f, 0.f}, ang[3] = {0.f, 0.f, 0.f};
        const std::string* o = e.Get("origin");
        const std::string* a = e.Get("angles");
        if (!o || std::sscanf(o->c_str(), "%f %f %f", &org[0], &org[1], &org[2]) != 3) continue;
        if (a) std::sscanf(a->c_str(), "%f %f %f", &ang[0], &ang[1], &ang[2]);
        int prop = -1;
        if (!def.worldModel.empty())
          prop = app.physProps.AddNamedProp(renderer.get(), app.sourceMaterials->Files(), def.worldModel,
                                            xs::Vec3(org[0], org[1], org[2]), xs::Vec3(ang[0], ang[1], ang[2]), "");
        WorldWeaponPickup wp;
        wp.cls = *cls;
        wp.prop = prop;
        wp.id = app.physProps.PropId(prop);
        wp.clip = std::max(0, def.clip);
        wp.reserve = std::max(1, def.clip);
        wp.pos = xs::Vec3(org[0], org[1], org[2]);
        wp.pickupAt = 0.0;
        if (prop >= 0) app.physProps.SetPropNoGrab(prop);
        weaponPickups.push_back(wp);
        if (std::getenv("XS_WPNDIAG"))
          std::printf("[weapon] map pickup %s at %.0f %.0f %.0f (prop %d)\n", cls->c_str(), org[0], org[1],
                      org[2], prop);
      }
      if (!weaponPickups.empty())
        std::printf("[weapon] %zu weapon pickups in the map\n", weaponPickups.size());

      // HL2's item_* pickups (health, HEV power, ammunition): the same world
      // props the map places, touched by the player's hull. The amounts are the
      // SDK's item constants; health comes from the skill table.
      auto itemDesc = [](const std::string& cls, std::string& model, std::string& ammo, int& amount,
                         bool& health, bool& battery) {
        health = battery = false;
        model.clear();
        ammo.clear();
        amount = 0;
        const xs::demo::Skill& sk = xs::demo::GameSkill();
        if (cls == "item_healthkit") { health = true; amount = (int)sk.Get("sk_healthkit", 25.f); model = "models/items/healthkit.mdl"; }
        else if (cls == "item_healthvial") { health = true; amount = (int)sk.Get("sk_healthvial", 10.f); model = "models/healthvial.mdl"; }
        else if (cls == "item_battery") { battery = true; amount = (int)sk.Get("sk_battery", 15.f); model = "models/items/battery.mdl"; }
        else if (cls == "item_ammo_pistol" || cls == "item_box_srounds") { ammo = "Pistol"; amount = 20; model = "models/items/boxsrounds.mdl"; }
        else if (cls == "item_ammo_pistol_large" || cls == "item_large_box_srounds") { ammo = "Pistol"; amount = 100; model = "models/items/boxsrounds.mdl"; }
        else if (cls == "item_ammo_smg1" || cls == "item_box_mrounds") { ammo = "SMG1"; amount = 45; model = "models/items/boxmrounds.mdl"; }
        else if (cls == "item_ammo_smg1_large" || cls == "item_large_box_mrounds") { ammo = "SMG1"; amount = 225; model = "models/items/boxmrounds.mdl"; }
        else if (cls == "item_ammo_ar2" || cls == "item_box_lrounds") { ammo = "AR2"; amount = 20; model = "models/items/combine_rifle_cartridge01.mdl"; }
        else if (cls == "item_ammo_ar2_large" || cls == "item_large_box_lrounds") { ammo = "AR2"; amount = 100; model = "models/items/combine_rifle_cartridge01.mdl"; }
        else if (cls == "item_ammo_smg1_grenade" || cls == "item_ar2_grenade") { ammo = "SMG1_Grenade"; amount = 1; model = "models/items/ar2_grenade.mdl"; }
        else if (cls == "item_ammo_ar2_altfire") { ammo = "AR2AltFire"; amount = 1; model = "models/items/combine_rifle_ammo01.mdl"; }
        else if (cls == "item_ammo_357" || cls == "item_box_357") { ammo = "357"; amount = 6; model = "models/items/357ammo.mdl"; }
        else if (cls == "item_ammo_357_large" || cls == "item_large_box_357") { ammo = "357"; amount = 20; model = "models/items/357ammobox.mdl"; }
        else if (cls == "item_ammo_crossbow") { ammo = "XBowBolt"; amount = 6; model = "models/items/crossbowrounds.mdl"; }
        else if (cls == "item_box_buckshot") { ammo = "Buckshot"; amount = 20; model = "models/items/boxbuckshot.mdl"; }
        else if (cls == "item_rpg_round" || cls == "item_ml_grenade") { ammo = "rpg_round"; amount = 1; model = "models/weapons/w_missile_closed.mdl"; }
        else return false;
        return true;
      };
      int itemCount = 0;
      for (const xs::Entity& e : mapEnts) {
        const std::string* cls = e.GetClassname();
        if (!cls || cls->rfind("item_", 0) != 0) continue;
        std::string model, ammo;
        int amount = 0;
        bool health = false, battery = false;
        if (!itemDesc(*cls, model, ammo, amount, health, battery)) continue;
        const std::string* o = e.Get("origin");
        if (!o) continue;
        float org[3] = {0.f, 0.f, 0.f}, ang[3] = {0.f, 0.f, 0.f};
        if (std::sscanf(o->c_str(), "%f %f %f", &org[0], &org[1], &org[2]) != 3) continue;
        if (const std::string* a = e.Get("angles")) std::sscanf(a->c_str(), "%f %f %f", &ang[0], &ang[1], &ang[2]);
        int prop = -1;
        if (app.sourceMaterials)
          prop = app.physProps.AddNamedProp(renderer.get(), app.sourceMaterials->Files(), model,
                                            xs::Vec3(org[0], org[1], org[2]),
                                            xs::Vec3(ang[0], ang[1], ang[2]), "");
        if (prop >= 0) app.physProps.SetPropNoGrab(prop);
        WorldItemPickup it;
        it.cls = *cls;
        it.ammo = ammo;
        it.amount = amount;
        it.prop = prop;
        it.id = app.physProps.PropId(prop);
        it.pos = xs::Vec3(org[0], org[1], org[2]);
        it.health = health;
        it.battery = battery;
        itemPickups.push_back(std::move(it));
        itemCount++;
        if (std::getenv("XS_WPNDIAG"))
          std::printf("[item] map %s at %.0f %.0f %.0f (prop %d)\n", cls->c_str(), org[0], org[1],
                      org[2], prop);
      }
      if (itemCount)
        std::printf("[item] %d map item pickups (health/battery/ammo)\n", itemCount);
      // the wall chargers are point entities whose model Source assigns in code
      int chargerModels = 0;
      for (Charger& c : chargers) {
        const char* mdl = c.suit ? "models/props_combine/suit_charger001.mdl"
                                 : "models/props_combine/health_charger001.mdl";
        c.prop = app.sourceMaterials
                     ? app.physProps.AddNamedProp(renderer.get(), app.sourceMaterials->Files(), mdl,
                                                  c.origin, c.angles, "", 8)
                     : -1;
        c.id = app.physProps.PropId(c.prop);
        if (c.prop >= 0) {
          app.physProps.SetPropNoGrab(c.prop);
          chargerModels++;
        }
      }
      if (!chargers.empty())
        std::printf("[charger] %zu wall chargers (%d world models)\n", chargers.size(), chargerModels);

      // The first story step: spawn the map's NPCs as the generic AI agents.
      // They keep their targetname (so VCD scenes can address them), model,
      // health and additionalequipment. Special scripted classes (makers,
      // scanners, striders, ...) stay out of this first pass.
      if (!mapNpcsSpawned && !std::getenv("XS_NOMAPNPCS")) {
        mapNpcsSpawned = true;
        static const char* const kMapNpcs[] = {
            "npc_combine_s", "npc_metropolice", "npc_zombie", "npc_fastzombie",
            "npc_poisonzombie", "npc_headcrab", "npc_headcrab_fast", "npc_headcrab_poison",
            "npc_antlion", "npc_vortigaunt", "npc_citizen", "npc_alyx", "npc_barney",
            "npc_kleiner", "npc_eli", "npc_mossman", "npc_gman", "npc_manhack",
            "npc_turret_floor"};
        auto knownNpc = [&](const std::string& c) {
          for (const char* k : kMapNpcs)
            if (c == k) return true;
          return false;
        };
        int spawned = 0, skipped = 0;
        for (const xs::Entity& e : mapEnts) {
          const std::string* cls = e.GetClassname();
          if (!cls || cls->rfind("npc_", 0) != 0 || !knownNpc(*cls)) continue;
          if (spawned >= 64) { skipped++; continue; }
          const std::string* o = e.Get("origin");
          if (!o) continue;
          float org[3] = {0.f, 0.f, 0.f}, ang[3] = {0.f, 0.f, 0.f};
          if (std::sscanf(o->c_str(), "%f %f %f", &org[0], &org[1], &org[2]) != 3) continue;
          if (const std::string* a = e.Get("angles")) std::sscanf(a->c_str(), "%f %f %f", &ang[0], &ang[1], &ang[2]);
          xs::npc::Agent a;
          if (const std::string* tn = e.Get("targetname"); tn && !tn->empty())
            a.name = *tn;
          else
            a.name = *cls + "_" + std::to_string(spawned);
          a.feet = xs::Vec3(org[0], org[1], org[2]);
          a.feet.z = NpcFloorZ(app.world, a.feet);
          a.eye = a.feet + xs::Vec3(0.f, 0.f, 36.f);
          a.bodyYaw = ang[1];
          a.model = xs::demo::NpcVisual::PreferredModel(*cls);
          if (const std::string* m = e.Get("model"); m && m->size() > 4) a.model = *m;
          a.model = ExistingNpcModel(app.sourceMaterials ? &app.sourceMaterials->Files() : nullptr, a.model);
          int hp = 100;
          if (const std::string* h = e.Get("health")) hp = std::max(1, std::atoi(h->c_str()));
          else if (*cls == "npc_zombie" || *cls == "npc_poisonzombie") hp = 50;
          else if (*cls == "npc_headcrab" || *cls == "npc_headcrab_fast" || *cls == "npc_headcrab_poison") hp = 10;
          else if (*cls == "npc_antlion") hp = 30;
          else if (*cls == "npc_metropolice") hp = 60;
          else if (*cls == "npc_citizen") hp = 40;
          a.health = a.maxHealth = (float)hp;
          std::string weaponClass;
          if (const std::string* eq = e.Get("additionalequipment");
              eq && eq->rfind("weapon_", 0) == 0 && weapons.IndexOf(*eq) >= 0)
            weaponClass = *eq;
          else if (*cls == "npc_combine_s" || *cls == "npc_metropolice") weaponClass = "weapon_smg1";
          else if (*cls == "npc_alyx" || *cls == "npc_barney") weaponClass = "weapon_pistol";
          if (!weaponClass.empty()) {
            const int wi = weapons.IndexOf(weaponClass);
            if (wi >= 0) {
              const xs::demo::WeaponDef& d = weapons.All()[(size_t)wi];
              a.weapon = d.cls;
              a.clip = std::max(0, d.clip);
              a.reserve = !d.ammo.empty() && d.ammo != "None" ? xs::demo::AmmoMax(d.ammo) : 0;
              a.ammo2 = d.ammo2.empty() ? 0 : xs::demo::AmmoMax(d.ammo2);
            }
          }
          a.prop = -1;
          a.propId = nullptr;
          a.squad = -1;
          a.moveSpeed = *cls == "npc_zombie" ? 90.f : 120.f;
          npcAgents.push_back(std::move(a));
          spawned++;
        }
        if (spawned || skipped)
          std::printf("[npc] %d map NPCs spawned%s\n", spawned,
                      skipped ? (" (" + std::to_string(skipped) + " over the cap)").c_str() : "");
        if (spawned) buildNavMesh();
      }
    }
    static bool effectsReady = false;
    if (!effectsReady && app.sourceMaterials) {
      effectsReady = true;
      app.effects.SetSources(
          [&](const std::string& path, std::vector<uint8_t>& out) {
            return app.sourceMaterials && app.sourceMaterials->Files().ReadFile(path, out);
          },
          [&](const std::string& m, xs::ImageRgba& img) {
            std::string e;
            return app.sourceMaterials && app.sourceMaterials->LoadTexture(m, img, &e);
          },
          [&](const xs::Vec3& at) {
            xs::Vec3 cube[6];
            if (!xs::AmbientCubeAt(app.world, at, cube)) return xs::Vec3(1, 1, 1);
            xs::Vec3 sum(0, 0, 0);
            for (const xs::Vec3& c : cube) sum = sum + c;
            auto g = [](float v) { return std::min(std::pow(std::max(v / 6.f, 0.f), 1.f / 2.2f), 2.f); };
            return xs::Vec3(g(sum.x), g(sum.y), g(sum.z));
          });
    }
    // a bullet or a blow along dir: the nearer of the map and the props; a decal,
    // the impact particles and sound, the prop pushed (damage * ImpulseScale(75, 4))
    auto shoot = [&](const xs::Vec3& from, const xs::Vec3& dir, float range, float damage,
                     float hull = 0.f) -> bool {
      const xs::Vec3 end = from + dir * range;
      const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(-hull, -hull, -hull),
                                                    xs::Vec3(hull, hull, hull), from, end, 0x1 | 0x2 | 0x8);
      const float tw = tr.hit ? tr.fraction * range : range;
      float tp = 0.f;
      // a ragdoll body nearer than the map: pushed, the flesh impact
      {
        float td = 0.f;
        int doll = -1, part = -1;
        if (app.physProps.RayHitRagdoll(from, dir, tw, &td, &doll, &part)) {
          float tp2 = 0.f;
          if (app.physProps.RayHit(from, dir, td, &tp2, false) < 0) {
            const xs::Vec3 pt = from + dir * td;
            app.physProps.PushRagdoll(doll, part, dir, damage * 300.f, pt);
            app.effects.Impact(renderer.get(), pt, dir * -1.f, "flesh", false);
            gameSound.BulletImpact("flesh", pt);
            return true;
          }
        }
      }
      const int pi = app.physProps.RayHit(from, dir, tw, &tp, false);
      if (pi >= 0) {
        const xs::Vec3 pt = from + dir * tp;
        app.physProps.Push(pi, dir, damage * 300.f, pt);
        const std::string surf = app.physProps.SurfaceName(pi);
        app.effects.Impact(renderer.get(), pt, dir * -1.f, surf, false);
        gameSound.BulletImpact(surf, pt);
        return true;
      }
      if (tr.hit && !tr.startSolid) {
        bool decal = true;
        if (tr.texinfo >= 0 && (size_t)tr.texinfo < app.world.texinfos.size())
          decal = (app.world.texinfos[(size_t)tr.texinfo].flags & (0x4 | 0x2000)) == 0;  // SURF_SKY, SURF_NODECALS
        if (!decal) return true;
        const std::string surf = gameSound.SurfaceOfTexinfo(app.world, tr.texinfo);
        // A hull trace reports the centre of the hull at contact; a crowbar's
        // ±16 hull would put the decal 16 units into the air. Pull it back to
        // the plane the hull touched (a line trace needs no correction).
        const xs::Vec3 hit = hull > 0.f ? tr.endPos - tr.planeNormal * hull : tr.endPos;
        app.effects.Impact(renderer.get(), hit, tr.planeNormal, surf);
        gameSound.BulletImpact(surf, hit);
        return true;
      }
      return false;
    };
    // the flying projectiles: the RPG's rocket, the crossbow's bolt, the bug
    // bait, and the two energy secondary shots (the SMG1's grenade_ar2 and the
    // AR2's combine ball)
    struct Projectile {
      enum class Kind { Rocket, Bolt, Bait, SmgGrenade, CombineBall, Flare, Concussive, Molotov, Brick, Manhack };
      Kind kind = Kind::Rocket;
      xs::Vec3 pos, vel;
      float life = 10.f, damage = 100.f, trail = 0.f;
      float radius = 250.f;  // the explosion radius of the secondary shots
    };
    static std::vector<Projectile> projectiles;
    // the live frag grenades (npc_grenade_frag on vphysics): the prop, the
    // detonation time and the next blip (simulation seconds)
    struct LiveGrenade {
      int prop = -1;
      const void* id = nullptr;  // the body (a map change leaves a stale index)
      double detonate = 0.0, nextBlip = 0.0;
      float damage = 125.f;
    };
    static std::vector<LiveGrenade> grenades;
    // placed SLAM/tripwire mines and portable thumpers: the visible prop and the
    // world position; the SLAM secondary detonates the mines
    struct LiveMine {
      int prop = -1;
      const void* id = nullptr;
      xs::Vec3 pos;
      float radius = 200.f, damage = 150.f;
      bool thumper = false;
      double nextPulse = 0.0;
    };
    static std::vector<LiveMine> mines;
    // CWeaponImmolator / CFlare / CGrenade_Molotov fires: a world position, a
    // growing radius and a remaining life; the extinguisher removes them
    using FireField = xs::npc::FireField;
    static std::vector<FireField> fires;
    static double simClock = 0.0;
    simClock += simDt;
    static bool pendingMuzzle = false;
    static bool meleeHit = false;
    static bool meleeHit2 = false;
    {
      static bool attackWasW = false, reloadWas = false, attack2Was = false;
      const bool atk = buttonDown("+attack"), rld = buttonDown("+reload"), atk2 = buttonDown("+attack2");
      const bool atkPressed = atk && !attackWasW;
      const bool atk2Pressed = atk2 && !attack2Was;
      // the gravity gun (CWeaponPhysCannon): LMB punts the object ahead or throws the
      // held one, RMB pulls an object (250 units, 250 kg) or lets it go
      const xs::demo::WeaponDef* gg = weapons.Current();
      if (gg && gg->kind == xs::demo::WeaponDef::Kind::Physcannon && player && !flyMode && !dead && !simPaused &&
          !menuOpen && !weapons.SelectionOpen() && weapons.Lowered() == 0.f) {
        const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
        if (atkPressed) {
          if (app.physProps.Holding()) {
            // CWeaponPhysCannon::PrimaryAttack: a held object farther than
            // physcannon_tracelength (250) cannot be launched yet
            xs::Vec3 heldAt;
            const bool inRange = app.physProps.HeldPosition(heldAt) && (heldAt - eyeV).Length() <= 250.f;
            if (inRange) {
              app.physProps.Launch(fwd);
              gameSound.PlayLocal("Weapon_PhysCannon.Launch");
              viewModel.Play(gg->viewModel, "ACT_VM_PRIMARYATTACK", tNow);
            } else {
              gameSound.PlayLocal("Weapon_PhysCannon.DryFire");
            }
          } else if (app.physProps.Punt(eyeV, fwd, 250.f)) {
            gameSound.PlayLocal("Weapon_PhysCannon.Launch");
            viewModel.Play(gg->viewModel, "ACT_VM_PRIMARYATTACK", tNow);
            // CWeaponPhysCannon::PuntVPhysics: ViewPunch(random(1,2), random(-1,1), 0)
            punchVel[0] += 1.5f * 20.f;
            punchVel[1] += 0.5f * 20.f;
          } else {
            gameSound.PlayLocal("Weapon_PhysCannon.DryFire");
          }
        }
        bool droppedThisFrame = false;
        if (atk2 && !attack2Was) {
          if (app.physProps.Holding()) {
            app.physProps.Drop();
            gameSound.PlayLocal("Weapon_PhysCannon.Drop");
            droppedThisFrame = true;
          }
        }
        // Source's secondary repeats: a target too heavy to grab is pulled
        // towards the player every 0.2 s while the button is held. Do not
        // immediately re-grab the object that RMB just released.
        if (atk2 && !app.physProps.Holding() && !droppedThisFrame) {
          static float lastPull = -1.f;
          const bool pressed = atk2 && !attack2Was;
          if (pressed || tNow - lastPull > 0.2f) {
            // CWeaponPhysCannon::FindObject: attach within 25 % of
            // physcannon_tracelength (62.5 units), otherwise pull
            float hitT = 0.f;
            const int hit = app.physProps.RayHit(eyeV, fwd, 250.f, &hitT);
            const bool attach = hit >= 0 && hitT <= 250.f * 0.25f;
            if (attach && app.physProps.Pickup(eyeV, fwd, yaw, 250.f, 250.f, 1e9f)) {
              gameSound.PlayLocal("Weapon_PhysCannon.Pickup");
              lastPull = -1.f;
            } else if (app.physProps.Pull(eyeV, fwd, 250.f)) {
              gameSound.PlayLocal("Weapon_PhysCannon.Pickup");
              lastPull = tNow;
            } else if (pressed) {
              gameSound.PlayLocal("Weapon_PhysCannon.DryFire");
            }
          }
        }
        // the held object's zero-point glow (the blue-white flare in HL2)
        xs::Vec3 heldAt;
        if (app.physProps.Holding() && app.physProps.HeldPosition(heldAt)) {
          app.effects.Glow(heldAt, 7.f, 0.04f);
          app.effects.Glow(eyeV + fwd * 18.f, 4.f, 0.04f);
        }
      }
      // weapon_physgun (the Garry's Mod easter egg): hold primary to keep the
      // beam on an object, release to let go, secondary freezes/unfreezes it
      // (GMod's physgun), reload turns the carried object in 45-degree steps.
      {
        static bool physgunHeldWas = false, physgunReloadWas = false, physgunBlockGrab = false;
        static double physgunTryAt = -1.0;
        const xs::demo::WeaponDef* pg = weapons.Current();
        const bool active = pg && pg->kind == xs::demo::WeaponDef::Kind::Physgun && player && !flyMode &&
                            !dead && !simPaused && !menuOpen && !weapons.SelectionOpen() &&
                            weapons.Lowered() == 0.f;
        const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
        physgunBeamOn = false;
        if (active) {
          if (!atk) physgunBlockGrab = false;  // a fresh press may grab again
          // GMod's beam grabs whatever the crosshair reaches while primary is
          // held; retry while it is up (the object may enter the beam later)
          if (atk && !physgunBlockGrab && !app.physProps.Holding() &&
              (atkPressed || physgunTryAt < 0.0 || tNow - physgunTryAt > 0.15)) {
            physgunTryAt = tNow;
            if (std::getenv("XS_PHYSDIAG"))
              std::printf("[phys] physgun try at %.1f eye %.0f %.0f %.0f fwd %.2f %.2f %.2f\n", tNow,
                          eyeV.x, eyeV.y, eyeV.z, fwd.x, fwd.y, fwd.z);
            if (app.physProps.Pickup(eyeV, fwd, yaw, 1000.f, 1024.f, 1e9f, 600.f, 1000.f)) {
              if (!gameSound.PlayLocal("Weapon_Physgun.On"))
                gameSound.PlayLocal("Weapon_PhysCannon.Pickup");
              viewModel.Play(pg->viewModel, "ACT_VM_PRIMARYATTACK", tNow);
            } else if (atkPressed) {
              gameSound.PlayLocal("Weapon_PhysCannon.DryFire");
            }
          }
          if (!atk && physgunHeldWas && app.physProps.Holding()) {
            app.physProps.Drop();
            if (!gameSound.PlayLocal("Weapon_Physgun.Off"))
              gameSound.PlayLocal("Weapon_PhysCannon.Drop");
          }
          if (atk2Pressed) {
            const bool wasHolding = app.physProps.Holding();
            if (app.physProps.FreezeToggle(eyeV, fwd, 1024.f)) {
              if (wasHolding) physgunBlockGrab = true;  // do not catch it again while LMB stays down
              if (!gameSound.PlayLocal("Weapon_Physgun.Special1"))
                gameSound.PlayLocal("Weapon_PhysCannon.CloseClaws");
              viewModel.Play(pg->viewModel, "ACT_VM_SECONDARYATTACK", tNow);
            }
          }
          if (rld && !physgunReloadWas && app.physProps.RotateHeld(45.f)) {
            if (!gameSound.PlayLocal("Weapon_Physgun.Special1"))
              gameSound.PlayLocal("Weapon_PhysCannon.OpenClaws");
            viewModel.Play(pg->viewModel, "ACT_VM_RELOAD", tNow);
          }
          // GMod's physgun wheel: pull the object closer / push it away
          if (app.physProps.Holding()) {
            if (keysDown[xs::demo::keys::kWheelUp]) app.physProps.AdjustHoldDistance(-6.f);
            if (keysDown[xs::demo::keys::kWheelDown]) app.physProps.AdjustHoldDistance(6.f);
          }
          xs::Vec3 heldAt;
          if (app.physProps.Holding() && app.physProps.HeldPosition(heldAt)) {
            // the beam leaves the physgun's own muzzle attachment (the view
            // model is posed later in the frame; last frame's muzzle is close
            // enough and, unlike the eye, it is where GMod draws it)
            xs::Vec3 muzzle = eyeV + fwd * 18.f - xs::Vec3(0, 0, 4.f);
            xs::Vec3 vmMuzzle;
            if (viewModel.Muzzle(vmMuzzle)) muzzle = vmMuzzle;
            physgunBeamOn = true;
            physgunBeamFrom = muzzle;
            physgunBeamTo = heldAt;
            app.effects.Glow(heldAt, 4.f, 0.04f);
            app.effects.Glow(muzzle, 3.5f, 0.03f);
          }
        } else if (physgunHeldWas && app.physProps.Holding()) {
          app.physProps.Drop();  // switched away from the physgun: the beam ends
        }
        physgunHeldWas = active && atk;
        physgunReloadWas = rld;
      }
      attack2Was = atk2;
      const bool live = player && !flyMode && !dead && !simPaused && !menuOpen &&
                        !app.physProps.Holding() && !carryDroppedThisFrame;
      const int waterLevelNow = player ? (int)player->GetWaterLevel() : 0;
      // While a hand-held prop or the physgun beam owns +attack, the weapon's
      // switch timer must still advance: CBasePlayer::SwitchToNextBestWeapon /
      // SelectItem runs while the player carries an object, and switching away
      // drops it. Only the trigger inputs are withheld, so no gun fires.
      if (player && !flyMode && !dead && !simPaused && !menuOpen && app.physProps.Holding() &&
          !carryDroppedThisFrame)
        weapons.Update(simDt > 0.f ? dt : 0.f, false, false, false, wev, false, waterLevelNow, false);
      if (live) {
        bool confirmed = false;
        if (weapons.SelectionOpen() && atkPressed) {
          weapons.Confirm();
          confirmed = true;
        }
        const bool open = weapons.SelectionOpen();
        const bool trigger = atk && !open && !carryWaitRelease;
        weapons.Update(simDt > 0.f ? dt : 0.f, trigger,
                       trigger && atkPressed && !confirmed, rld && !reloadWas,
                       wev, atk2 && !open, waterLevelNow, atk2Pressed && !open);
        // Close captions for the player's own actions (Source's
        // "all subtitles" mode): weapon switch, fire, reload and footsteps.
        if (cvars.Int("cc_subtitles") != 0) {
          static std::string lastWeaponClass;
          static double lastActionCaption = -1.0, lastStepCaption = -1.0;
          const auto sayAction = [&](const char* key, float duration) {
            std::string text = captionTable.Get(std::string("Player.") + key);
            if (text.empty()) text = xs::demo::ActionCaption(languageName, key);
            captions.Show(text, tNow, duration);
          };
          const xs::demo::WeaponDef* wd = weapons.Current();
          const std::string cls = wd ? wd->cls : std::string();
          if (!cls.empty() && cls != lastWeaponClass) {
            lastWeaponClass = cls;
            sayAction("switch", 0.7f);
            lastActionCaption = tNow;
          }
          if (wev.dryFire || wev.secondaryDry) {
            sayAction("empty", 0.35f);
            lastActionCaption = tNow;
          } else if (wev.reloadStart || wev.reloadShell) {
            sayAction("reload", 0.5f);
            lastActionCaption = tNow;
          } else if ((wev.fired || wev.firedSecondary) && tNow - lastActionCaption > 0.22) {
            sayAction(wev.firedSecondary ? "secondary" : "fire", 0.35f);
            lastActionCaption = tNow;
          }
          float vel[3] = {0, 0, 0};
          player->Velocity(vel);
          const float speed2d = std::hypot(vel[0], vel[1]);
          if (player->OnGround() && speed2d > 80.f && tNow - lastStepCaption > 0.55) {
            lastStepCaption = tNow;
            const bool sprint = player->IsSprinting();
            sayAction(sprint ? "sprint" : "step", sprint ? 0.5f : 0.3f);
          }
        }
        if (wev.zoomChanged && std::getenv("XS_WPNDIAG"))
          std::printf("[weapon] %s scope %s (fov %.0f)\n",
                      wev.def ? wev.def->cls.c_str() : "weapon", wev.zoomed ? "on" : "off",
                      weapons.ZoomFov());
        if (std::getenv("XS_WPNDIAG")) {
          static float lastWeaponDiag = -1.f;
          if (tNow - lastWeaponDiag >= 0.5f) {
            lastWeaponDiag = tNow;
            const xs::demo::WeaponDef* wd = weapons.Current();
            std::printf("[weapon] t=%.2f %s water=%d fired=%d shots=%d clip=%d/%d sec=%d reload=%.2f vm=%s\n",
                        tNow, wd ? wd->cls.c_str() : "(none)", waterLevelNow, (int)wev.fired, wev.shots,
                        weapons.HudClip(), weapons.HudReserve(), weapons.HudSecondary(), weapons.ReloadLeft(),
                        wd ? viewModel.CurrentActivity(wd->viewModel).c_str() : "");
          }
        }
        // the thrown weapons: the grenade or the bait leaves the hand on the release
        if (wev.thrown && wev.def && player && app.sourceMaterials) {
          const xs::demo::WeaponDef& d = *wev.def;
          const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
          xs::Vec3 f2 = viewFwd;
          xs::Vec3 rt = f2.Cross(xs::Vec3(0, 0, 1));
          rt = rt * (1.f / std::max(1e-5f, rt.Length()));
          float pv[3];
          player->Velocity(pv);
          const xs::Vec3 pvel(pv[0], pv[1], pv[2]);
          static std::mt19937 trng(777);
          auto ri = [&](int a, int b) { return (float)std::uniform_int_distribution<int>(a, b)(trng); };
          // CheckThrowPosition: a hull of the grenade radius + 2 from the eye
          auto checkThrow = [&](const xs::Vec3& from, xs::Vec3 src) {
            const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(-6, -6, -6), xs::Vec3(6, 6, 6), from, src);
            return tr.hit ? tr.endPos : src;
          };
          if (d.cls == "weapon_frag") {
            xs::Vec3 src, vel, angImp;
            if (wev.thrown == 1) {  // ThrowGrenade
              src = checkThrow(eyeV, eyeV + f2 * 18.f + rt * 8.f);
              xs::Vec3 fz = f2;
              fz.z += 0.1f;
              vel = pvel + fz * 1200.f;
              angImp = xs::Vec3(600.f, ri(-1200, 1200), 0.f);
            } else if (!player->IsDucked()) {  // LobGrenade
              src = checkThrow(eyeV, eyeV + f2 * 18.f + rt * 8.f + xs::Vec3(0, 0, -8));
              vel = pvel + f2 * 350.f + xs::Vec3(0, 0, 50);
              angImp = xs::Vec3(200.f, ri(-600, 600), 0.f);
            } else {  // RollGrenade: along the floor
              float ft[3];
              player->Feet(ft);
              xs::Vec3 facing(std::cos(yaw * rad), std::sin(yaw * rad), 0.f);
              src = checkThrow(xs::Vec3(ft[0], ft[1], ft[2] + 18.f), xs::Vec3(ft[0], ft[1], ft[2] + 4.f) + facing * 18.f);
              vel = pvel + facing * 700.f;
              angImp = xs::Vec3(0.f, 0.f, 720.f);
            }
            const int idx = app.physProps.Throw(renderer.get(), app.sourceMaterials->Files(),
                                                "models/weapons/w_grenade.mdl", src, xs::Vec3(0.f, yaw, 0.f), vel, angImp);
            if (idx >= 0) {
              LiveGrenade g;
              g.prop = idx;
              g.id = app.physProps.PropId(idx);
              g.detonate = simClock + 3.0;  // GRENADE_TIMER
              g.nextBlip = simClock + 1.0;  // FRAG_GRENADE_BLIP_FREQUENCY (one blip at once)
              g.damage = d.damage;
              grenades.push_back(g);
              gameSound.Emit("Grenade.Blip", src, 1.f);
            }
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] frag thrown (%d) prop %d at %.0f %.0f %.0f\n", wev.thrown, idx, src.x, src.y, src.z);
          } else {  // the bug bait: CWeaponBugBait::ThrowGrenade, 1000 forward
            Projectile pr;
            pr.kind = Projectile::Kind::Bait;
            pr.pos = checkThrow(eyeV, eyeV + f2 * 18.f + rt * 8.f);
            pr.vel = pvel + f2 * 1000.f;
            pr.damage = 0.f;
            projectiles.push_back(pr);
          }
        }
        // the shot itself
        if (wev.fired && wev.def && wev.def->kind != xs::demo::WeaponDef::Kind::Thrown) {
          const xs::demo::WeaponDef& d = *wev.def;
          const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
          const xs::Vec3 aim = viewFwd;  // the eye angles plus the punch (GetAutoaimVector)
          const xs::Vec3 r0 = aim.Cross(xs::Vec3(0, 0, 1)) * (1.f / std::max(1e-5f, aim.Cross(xs::Vec3(0, 0, 1)).Length()));
          const xs::Vec3 u0 = r0.Cross(aim);
          static std::mt19937 rng(4242);
          std::uniform_real_distribution<float> uni(-1.f, 1.f);
          // ViewPunch adds 20 times the angle to the punch's speed
          auto viewPunch = [&](float px, float py, float pz) {
            punchVel[0] += px * 20.f;
            punchVel[1] += py * 20.f;
            punchVel[2] += pz * 20.f;
          };
          auto viewPunchReset = [&](float tolerance) {
            if (tolerance != 0.f) {
              const float check = punchVel[0] * punchVel[0] + punchVel[1] * punchVel[1] + punchVel[2] * punchVel[2] +
                                  punch[0] * punch[0] + punch[1] * punch[1] + punch[2] * punch[2];
              if (check > tolerance * tolerance) return;
            }
            punch[0] = punch[1] = punch[2] = punchVel[0] = punchVel[1] = punchVel[2] = 0.f;
          };
          auto randf = [&](float lo, float hi) { return lo + (hi - lo) * (uni(rng) * 0.5f + 0.5f); };
          if (d.kind == xs::demo::WeaponDef::Kind::Gun) {
            // CShotManipulator::ApplySpread with the player's bias 1: x and y are the
            // mean of two uniform numbers in -1..1 (inside the unit circle), the
            // direction forward + x * spread * right + y * spread * up, not normalised
            // before the trace (the trace normalises it)
            const int bullets = d.pellets * std::max(1, wev.shots);
            for (int k = 0; k < bullets; k++) {
              xs::Vec3 dir = aim;
              // FireBullets: the first pellet of the buckshot's primary attack
              // is bang on target (FIRE_BULLETS_FIRST_SHOT_ACCURATE)
              if (!(k == 0 && wev.firstAccurate)) {
                float a, b;
                do {
                  a = uni(rng) * 0.5f + uni(rng) * 0.5f;
                  b = uni(rng) * 0.5f + uni(rng) * 0.5f;
                } while (a * a + b * b > 1.f);
                dir = dir + r0 * (a * wev.coneSin) + u0 * (b * wev.coneSin);
              }
              dir = dir * (1.f / dir.Length());
              // half of a player's multi-shot pellets are hull traces ±3,
              // making it easier to hit targets with the shotgun
              shoot(eyeV, dir, 8192.f, d.damage, wev.hullPellets && (k % 2) ? 3.f : 0.f);
            }
            pendingMuzzle = true;
            // AddViewKick of the weapon
            using KK = xs::demo::WeaponDef::Kick;
            if (d.kick == KK::Pistol) {
              viewPunchReset(0.f);  // CWeaponPistol::PrimaryAttack: no drift when clicking fast
              viewPunch(randf(0.25f, 0.5f), randf(-0.6f, 0.6f), 0.f);
            } else if (d.kick == KK::Revolver) {
              viewPunch(-8.f, randf(-2.f, 2.f), 0.f);
            } else if (d.kick == KK::Shotgun) {
              viewPunch(randf(-2.f, -1.f), randf(-2.f, 2.f), 0.f);
            } else if (d.kick == KK::MachineGun) {
              // CHLMachineGun::DoMachineGunKick (normal skill: no easy dampening)
              const float kickPerc = std::min(wev.holdTime, d.kickSlide) / d.kickSlide;
              viewPunchReset(10.f);
              float kx = -(0.2f + d.kickMax * kickPerc);
              float ky = -(0.2f + d.kickMax * kickPerc) / 3.f;
              float kz = 0.1f + d.kickMax * kickPerc / 8.f;
              if (uni(rng) >= -1.f / 3.f) ky = -ky;  // RandomInt(-1, 1) >= 0: two chances in three
              if (uni(rng) >= -1.f / 3.f) kz = -kz;
              // UTIL_ClipPunchAngleOffset: the punch plus this stays within 24, 3, 1
              const float lim[3] = {24.f, 3.f, 1.f};
              float add[3] = {kx, ky, kz};
              for (int a = 0; a < 3; a++) {
                const float fin = std::clamp(punch[a] + add[a], -lim[a], lim[a]);
                add[a] = fin - punch[a];
              }
              viewPunch(add[0] * 0.5f, add[1] * 0.5f, add[2] * 0.5f);
            }
          } else if (d.kind == xs::demo::WeaponDef::Kind::Melee) {
            // CBaseHLBludgeonWeapon::Swing: a ±16 hull over the 75-unit reach
            meleeHit = shoot(eyeV, fwd, d.range, d.damage, 16.f);
            if (meleeHit)
              gameSound.PlayLocal(d.sndMeleeHitWorld.empty() ? "Weapon_Crowbar.Melee_HitWorld"
                                                             : d.sndMeleeHitWorld);
            if (d.cls == "weapon_crowbar") {  // CWeaponCrowbar::AddViewKick
              punchVel[0] += randf(1.f, 2.f) * 20.f;
              punchVel[1] += randf(-2.f, -1.f) * 20.f;
            }
          } else if (d.kind == xs::demo::WeaponDef::Kind::Projectile) {
            Projectile pr;
            using WP = xs::demo::WeaponDef::Proj;
            const WP kind = d.projectile != WP::None ? d.projectile
                               : (d.cls == "weapon_rpg" ? WP::Rocket : WP::Bolt);
            if (kind == WP::Mine || kind == WP::Thumper) {
              xs::Vec3 at;
              if (kind == WP::Thumper && player) {
                // CPortableThumper: 64 units ahead of the player, traced down
                float ft[3];
                player->Feet(ft);
                const xs::Vec3 start(ft[0] + fwd.x * 64.f, ft[1] + fwd.y * 64.f, ft[2] + 36.f);
                const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                                start, start - xs::Vec3(0, 0, 128), 0x1 | 0x2 | 0x8);
                at = tr.hit ? tr.endPos + tr.planeNormal * 3.f : start - xs::Vec3(0, 0, 36);
              } else {
                // CWeapon_SLAM / CWeapon_Tripwire: attach to the surface in
                // front (a 128-unit trace), then arm
                const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                                eyeV, eyeV + fwd * 128.f, 0x1 | 0x2 | 0x8);
                // the SDK attaches to the traced surface; when the trace is clear
                // (aiming into the open) drop it just ahead of the eye instead of
                // losing the round
                at = tr.hit ? tr.endPos + tr.planeNormal * 3.f : eyeV + fwd * 64.f;
              }
              int prop = -1;
              const std::string model = kind == WP::Thumper ? "models/props_c17/oildrum001.mdl" : d.worldModel;
              if (!model.empty() && app.sourceMaterials)
                prop = app.physProps.AddNamedProp(renderer.get(), app.sourceMaterials->Files(), model,
                                                  at, xs::Vec3(0, 0, 0), "");
              LiveMine mine;
              mine.prop = prop;
              mine.id = app.physProps.PropId(prop);
              mine.pos = at;
              mine.radius = d.projectileRadius > 0.f ? d.projectileRadius : 200.f;
              mine.damage = d.damage;
              mine.thumper = kind == WP::Thumper;
              mine.nextPulse = simClock + 2.0;  // thumpfrequency
              mines.push_back(mine);
              gameSound.Emit(kind == WP::Thumper ? "PortableThumper.ThumpSound" : "Weapon_SLAM.TripMineAttach", at, 1.f);
              if (std::getenv("XS_WPNDIAG"))
                std::printf("[weapon] %s placed at %.0f %.0f %.0f (prop %d)\n", d.cls.c_str(), at.x, at.y,
                            at.z, prop);
            } else {
              switch (kind) {
                case WP::Rocket:
                  pr.kind = Projectile::Kind::Rocket;
                  pr.pos = eyeV + fwd * 20.f - u0 * 6.f + r0 * 6.f;
                  pr.vel = fwd * 1500.f;  // RPG_SPEED
                  break;
                case WP::Flare:
                  pr.kind = Projectile::Kind::Flare;
                  pr.pos = eyeV + fwd * 20.f;
                  pr.vel = fwd * d.projectileSpeed;
                  break;
                case WP::Concussive:
                  pr.kind = Projectile::Kind::Concussive;
                  pr.pos = eyeV + fwd * 20.f;
                  pr.vel = fwd * d.projectileSpeed;
                  break;
                case WP::Molotov:
                  pr.kind = Projectile::Kind::Molotov;
                  pr.pos = eyeV + fwd * 20.f;
                  pr.vel = fwd * d.projectileSpeed;
                  break;
                case WP::Brick:
                  pr.kind = Projectile::Kind::Brick;
                  pr.pos = eyeV + fwd * 20.f;
                  pr.vel = fwd * d.projectileSpeed;
                  break;
                case WP::Manhack:
                  pr.kind = Projectile::Kind::Manhack;
                  pr.pos = eyeV + fwd * 20.f;
                  pr.vel = fwd * 1000.f;
                  break;
                case WP::Orb:
                  pr.kind = Projectile::Kind::CombineBall;
                  pr.pos = eyeV + fwd * 20.f;
                  pr.vel = fwd * 1000.f;
                  break;
                case WP::Grenade:
                  pr.kind = Projectile::Kind::SmgGrenade;
                  pr.pos = eyeV + fwd * 16.f;
                  pr.vel = fwd * 1000.f;
                  break;
                case WP::Bolt:
                case WP::None:
                default:
                  pr.kind = Projectile::Kind::Bolt;
                  pr.pos = eyeV + fwd * 20.f - u0 * 6.f + r0 * 3.f;
                  // CWeaponCrossbow::FireBolt: slower under water
                  pr.vel = fwd * (player && (int)player->GetWaterLevel() >= 3 ? 1500.f : 2500.f);
                  break;
              }
              pr.damage = d.damage;
              pr.radius = d.projectileRadius > 0.f ? d.projectileRadius : 250.f;
              projectiles.push_back(pr);
              if (std::getenv("XS_WPNDIAG"))
                std::printf("[weapon] %s projectile spawned (kind %d)\n", d.cls.c_str(), (int)kind);
            }
          }
        }
        // the secondary attack itself: an SMG1 grenade, the AR2 combine ball,
        // the shotgun's double load, or a melee weapon's +attack2 swing
        if (wev.firedSecondary && wev.def && wev.def->kind != xs::demo::WeaponDef::Kind::Thrown) {
          const xs::demo::WeaponDef& d = *wev.def;
          const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
          const xs::Vec3 aim = viewFwd;
          xs::Vec3 r0 = aim.Cross(xs::Vec3(0, 0, 1));
          r0 = r0 * (1.f / std::max(1e-5f, r0.Length()));
          const xs::Vec3 u0 = r0.Cross(aim);
          static std::mt19937 rng2(9127);
          std::uniform_real_distribution<float> uni2(-1.f, 1.f);
          auto randf2 = [&](float lo, float hi) { return lo + (hi - lo) * (uni2(rng2) * 0.5f + 0.5f); };
          if (wev.slamDetonate) {
            // CSatchelCharge::SatchelDetonate: every placed charge explodes
            std::vector<int> props;
            for (const LiveMine& m : mines) {
              app.effects.Explosion(m.pos + xs::Vec3(0, 0, 8));
              app.physProps.Explode(m.pos, m.radius, 25000.f);
              gameSound.Emit("BaseGrenade.Explode", m.pos, 1.f);
              if (m.prop >= 0) props.push_back(m.prop);
              if (player && !godMode) {
                float f[3];
                player->Feet(f);
                const float d2 = (xs::Vec3(f[0], f[1], f[2] + 36.f) - m.pos).Length();
                if (d2 < m.radius) damagePlayer(m.damage * (1.f - d2 / m.radius));
              }
            }
            std::sort(props.begin(), props.end(), std::greater<int>());
            for (int p : props) {
              app.physProps.RemoveProp(renderer.get(), p);
              for (WorldWeaponPickup& wp : weaponPickups)
                if (wp.prop > p) wp.prop--;
              for (LiveGrenade& g : grenades)
                if (g.prop > p) g.prop--;
              for (LiveMine& m : mines)
                if (m.prop > p) m.prop--;
              for (Charger& c : chargers)
                if (c.prop > p) c.prop--;
            }
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] satchel detonate: %zu charges\n", mines.size());
            mines.clear();
          } else if (wev.secondaryMelee) {
            meleeHit2 = shoot(eyeV, fwd, d.range, d.damage, 16.f);
            if (meleeHit2)
              gameSound.PlayLocal(d.sndMeleeHitWorld.empty() ? "Weapon_Crowbar.Melee_HitWorld"
                                                             : d.sndMeleeHitWorld);
            if (d.cls == "weapon_crowbar") {
              punchVel[0] += randf2(1.f, 2.f) * 20.f;
              punchVel[1] += randf2(-2.f, -1.f) * 20.f;
            }
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] %s secondary swing hit=%d\n", d.cls.c_str(), (int)meleeHit2);
          } else if (wev.secondaryKind == (int)xs::demo::WeaponDef::Secondary::ShotgunDouble) {
            // CWeaponShotgun::SecondaryAttack: 12 pellets, no first-shot bonus
            const int bullets = std::max(1, wev.secondaryPellets);
            for (int k = 0; k < bullets; k++) {
              float a, b;
              do {
                a = uni2(rng2) * 0.5f + uni2(rng2) * 0.5f;
                b = uni2(rng2) * 0.5f + uni2(rng2) * 0.5f;
              } while (a * a + b * b > 1.f);
              xs::Vec3 dir = aim + r0 * (a * wev.secondaryConeSin) + u0 * (b * wev.secondaryConeSin);
              dir = dir * (1.f / dir.Length());
              shoot(eyeV, dir, 8192.f, d.damage, (k % 2) ? 3.f : 0.f);
            }
            pendingMuzzle = true;
            punchVel[0] += randf2(-5.f, 5.f) * 20.f;  // ViewPunch(QAngle(random(-5,5),0,0))
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] shotgun double: %d pellets, clip %d\n", bullets, weapons.Clip());
          } else if (wev.secondaryKind == (int)xs::demo::WeaponDef::Secondary::SmgGrenade) {
            // CWeaponSMG1::SecondaryAttack: grenade_ar2 at 1000 u/s along the eyes
            Projectile pr;
            pr.kind = Projectile::Kind::SmgGrenade;
            pr.pos = eyeV + aim * 16.f;
            pr.vel = aim * 1000.f;
            pr.damage = xs::demo::GameSkill().Get("sk_plr_dmg_smg1_grenade", 100.f);
            pr.radius = xs::demo::GameSkill().Get("sk_smg1_grenade_radius", 250.f);
            pr.life = 5.f;
            projectiles.push_back(pr);
            pendingMuzzle = true;
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] SMG1 grenade spawned, secondary ammo %d\n", weapons.HudSecondary());
          } else if (wev.secondaryKind == (int)xs::demo::WeaponDef::Secondary::Ar2Orb) {
            // CWeaponAR2::DelayedAttack: the combine ball at 1000 u/s, 2 s life
            Projectile pr;
            pr.kind = Projectile::Kind::CombineBall;
            pr.pos = eyeV + aim * 20.f;
            pr.vel = aim * 1000.f;
            pr.damage = 100.f;
            pr.radius = 250.f;
            pr.life = 2.f;
            projectiles.push_back(pr);
            pendingMuzzle = true;
            punchVel[0] += randf2(-12.f, -8.f) * 20.f;
            punchVel[1] += randf2(1.f, 2.f) * 20.f;
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] AR2 orb spawned, secondary ammo %d\n", weapons.HudSecondary());
          }
        }
        // CWeaponExtinguisher / CWeaponImmolator: the jet cone. The
        // extinguisher removes the fires in fire_extinguisher_radius (45); the
        // immolator starts/refreshes a growing fire cloud (MAX_BURN_RADIUS 256).
        if (wev.spray && wev.def) {
          const xs::demo::WeaponDef& d = *wev.def;
          const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
          const xs::Vec3 aim = viewFwd;
          const auto jetTr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                            eyeV, eyeV + aim * d.range, 0x1 | 0x2 | 0x8);
          float jetT = 0.f;
          const int jetProp = app.physProps.RayHit(eyeV, aim, jetTr.hit ? jetTr.fraction * d.range : d.range,
                                                   &jetT, false);
          const xs::Vec3 at = jetProp >= 0 ? eyeV + aim * jetT
                                           : (jetTr.hit ? jetTr.endPos : eyeV + aim * d.range);
          app.effects.Glow(eyeV + aim * 16.f, 5.f);
          if (d.cls == "weapon_extinguisher") {
            const int n = xs::npc::Extinguish(fires, at, 45.f);
            // a burning NPC in the jet's radius stops burning immediately
            for (xs::npc::Agent& a : npcAgents)
              if ((a.feet - at).Length() < 45.f) a.burning = false;
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[weapon] extinguisher jet at %.0f %.0f %.0f: %d fires out\n", at.x, at.y, at.z, n);
          } else {
            FireField* near = nullptr;
            for (FireField& f : fires)
              if ((f.pos - at).Length() < 64.f) { near = &f; break; }
            if (!near) {
              fires.push_back(FireField{at, 32.f, 256.f, 5.f});
              if (std::getenv("XS_WPNDIAG"))
                std::printf("[weapon] immolator ignited a fire at %.0f %.0f %.0f\n", at.x, at.y, at.z);
            } else {
              near->life = 5.f;
              near->maxRadius = 256.f;
              if (std::getenv("XS_WPNDIAG"))
                std::printf("[weapon] immolator fed the fire at %.0f %.0f %.0f\n", at.x, at.y, at.z);
            }
          }
        }
      }
      for (const std::string& snd : weapons.TakeSounds()) gameSound.PlayLocal(snd);
      // CBasePlayer::BumpWeapon: touching a weapon_* pickup gives it and removes
      // the world prop. A weapon already owned only adds its ammunition.
      if (player && !dead && !flyMode && !menuOpen) {
        float feet[3];
        player->Feet(feet);
        const xs::Vec3 centre(feet[0], feet[1], feet[2] + 36.f);
        for (size_t i = 0; i < weaponPickups.size();) {
          WorldWeaponPickup& wp = weaponPickups[i];
          if (wp.pickupAt > tNow) { i++; continue; }
          xs::Vec3 at = wp.pos;
          if (wp.prop >= 0) {
            if (app.physProps.PropId(wp.prop) != wp.id || !app.physProps.PropPosition(wp.prop, at)) {
              weaponPickups.erase(weaponPickups.begin() + (long)i);
              continue;
            }
            wp.pos = at;
          }
          if ((at - centre).Length() > 56.f) { i++; continue; }
          const std::string cls = wp.cls;
          const int wi = weapons.IndexOf(cls);
          if (wi < 0) { weaponPickups.erase(weaponPickups.begin() + (long)i); continue; }
          const bool owned = weapons.Owns(wi);
          const int clip = owned ? std::max(weapons.ClipOf(cls), wp.clip) : wp.clip;
          const int reserve = (owned ? weapons.ReserveOf(cls) : 0) + wp.reserve;
          weapons.GiveWeapon(cls, clip, reserve, false);
          const int removed = wp.prop;
          if (removed >= 0) app.physProps.RemoveProp(renderer.get(), removed);
          weaponPickups.erase(weaponPickups.begin() + (long)i);
          if (removed >= 0) {
            for (WorldWeaponPickup& other : weaponPickups)
              if (other.prop > removed) other.prop--;
            for (LiveGrenade& g : grenades)
              if (g.prop > removed) g.prop--;
            for (LiveMine& m : mines)
              if (m.prop > removed) m.prop--;
            for (Charger& c : chargers)
              if (c.prop > removed) c.prop--;
          }
          gameSound.PlayLocal("HL2Player.PickupWeapon");
          if (std::getenv("XS_WPNDIAG"))
            std::printf("[weapon] picked up %s (clip %d reserve %d)\n", cls.c_str(), clip, reserve);
          continue;
        }
        // item_healthkit / item_battery / item_ammo_*: CItem::MyTouch, the item
        // stays when the player is full (TakeHealth/GiveAmmo return 0)
        for (size_t i = 0; i < itemPickups.size();) {
          WorldItemPickup& it = itemPickups[i];
          xs::Vec3 at = it.pos;
          if (it.prop >= 0) {
            if (app.physProps.PropId(it.prop) != it.id || !app.physProps.PropPosition(it.prop, at)) {
              itemPickups.erase(itemPickups.begin() + (long)i);
              continue;
            }
            it.pos = at;
          }
          if ((at - centre).Length() > 56.f) { i++; continue; }
          bool taken = false;
          std::string sound;
          if (it.health) {
            if (health < 100) {
              health = std::min(100, health + std::max(1, it.amount));
              taken = true;
              sound = it.cls == "item_healthvial" ? "HealthVial.Touch" : "HealthKit.Touch";
            }
          } else if (it.battery) {
            if (auxPower < 100.f) {
              player->SetAuxPower(std::min(100.f, auxPower + (float)std::max(1, it.amount)));
              auxPower = player->AuxPower();
              taken = true;
              sound = "ItemBattery.Touch";
            }
          } else if (!it.ammo.empty()) {
            if (weapons.AddAmmo(it.ammo, it.amount) > 0) {
              taken = true;
              sound = "BaseCombatCharacter.AmmoPickup";
            }
          }
          if (!taken) { i++; continue; }
          const std::string itemClass = it.cls;
          const std::string itemAmmo = it.ammo;
          const bool itemHealth = it.health;
          const int itemAmount = it.amount;
          const int removed = it.prop;
          itemPickups.erase(itemPickups.begin() + (long)i);
          if (removed >= 0) {
            app.physProps.RemoveProp(renderer.get(), removed);
            for (WorldWeaponPickup& w : weaponPickups)
              if (w.prop > removed) w.prop--;
            for (LiveGrenade& g : grenades)
              if (g.prop > removed) g.prop--;
            for (LiveMine& m : mines)
              if (m.prop > removed) m.prop--;
            for (WorldItemPickup& other : itemPickups)
              if (other.prop > removed) other.prop--;
            for (Charger& c : chargers)
              if (c.prop > removed) c.prop--;
          }
          if (!sound.empty()) gameSound.PlayLocal(sound);
          if (std::getenv("XS_WPNDIAG"))
            std::printf("[item] picked up %s (+%d %s, health %d aux %.0f)\n", itemClass.c_str(),
                        itemAmount, itemAmmo.empty() ? (itemHealth ? "health" : "power") : itemAmmo.c_str(),
                        health, auxPower);
        }
        // item_healthcharger / item_suitcharger: continuous +use, 1 health or
        // suit point per 0.1 s, limited by sk_healthcharger/sk_suitcharger
        if (player && !dead && !flyMode && !menuOpen && buttonDown("+use")) {
          const xs::Vec3 eye(camPos[0], camPos[1], camPos[2]);
          for (Charger& c : chargers) {
            xs::Vec3 at = c.origin;
            if (c.prop >= 0) {
              if (app.physProps.PropId(c.prop) != c.id ||
                  !app.physProps.PropPosition(c.prop, at))
                continue;
            }
            const xs::Vec3 d = at - eye;
            const float len = d.Length();
            if (len > 96.f || len < 1e-3f || d.Dot(fwd) < len * 0.5f) continue;
            if (tNow < c.next) continue;
            bool deny = false, charge = false;
            if (c.juice <= 0.f) {
              deny = true;
            } else if (c.suit) {
              if (!hasSuit || auxPower >= 100.f) {
                deny = true;
              } else {
                const int inc = c.citadel ? 10 : 1;
                player->SetAuxPower(std::min(100.f, auxPower + (float)inc));
                auxPower = player->AuxPower();
                if (c.citadel && health < 100) health = std::min(100, health + 5);
                charge = true;
              }
            } else if (health >= 100) {
              deny = true;
            } else {
              health = std::min(100, health + 1);
              charge = true;
            }
            if (deny) {
              if (tNow >= c.denyAt) {
                c.denyAt = tNow + 0.7;
                gameSound.PlayLocal(c.suit ? "SuitRecharge.Deny" : "WallHealth.Deny");
              }
              continue;
            }
            if (!charge) continue;
            if (c.next == 0.0)
              gameSound.PlayLocal(c.suit ? "SuitRecharge.Start" : "WallHealth.Start");
            c.next = tNow + 0.1;
            c.juice -= 1.f;
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[charger] %s charge: health %d aux %.0f juice %.0f\n",
                          c.suit ? "suit" : "health", health, auxPower, c.juice);
          }
        }
      }
      // the view model's activities (the weapon's own animations)
      if (const xs::demo::WeaponDef* held = weapons.Current()) {
        const std::string& vm = held->viewModel;
        static double pumpAt = 0.0;  // CWeaponShotgun::Pump after the attack sequence
        static std::string pumpVm;
        if (pumpAt > 0.0 && (pumpVm != vm || wev.holster)) pumpAt = 0.0;
        if (wev.holster) viewModel.Play(vm, "ACT_VM_HOLSTER", tNow);
        if (wev.drawn) viewModel.Play(vm, "ACT_VM_DRAW", tNow);
        // the thrown weapons: the drawback holds its last frame while the
        // button is down (no WeaponIdle meanwhile), the throw leaves the hand
        // empty until its sequence is over, then ACT_VM_DRAW brings a new one
        if (wev.pullback) {
          const bool bait = held->cls == "weapon_bugbait";
          viewModel.Play(vm, wev.pullback == 1 ? (bait ? "ACT_VM_HAULBACK" : "ACT_VM_PULLBACK_HIGH") : "ACT_VM_PULLBACK_LOW",
                         tNow, true);
        }
        if (wev.squeezed) viewModel.Play(vm, "ACT_VM_SECONDARYATTACK", tNow);
        // CWeaponAR2::SecondaryAttack: ACT_VM_FIDGET while the ball charges
        if (wev.secondaryCharge) viewModel.Play(vm, "ACT_VM_FIDGET", tNow);
        if (wev.thrown) {
          const char* act = (wev.thrown == 1 || held->cls == "weapon_bugbait") ? "ACT_VM_THROW"
                            : (player && player->IsDucked()) ? "ACT_VM_SECONDARYATTACK"  // the roll
                                                             : "ACT_VM_HAULBACK";        // the lob
          if (!viewModel.Play(vm, act, tNow, true)) viewModel.Play(vm, "ACT_VM_THROW", tNow, true);
          weapons.SetRedraw(std::max(0.5f, viewModel.Duration(vm, act)));
        } else if (wev.fired) {
          if (held->kind == xs::demo::WeaponDef::Kind::Melee) {
            if (!viewModel.Play(vm, meleeHit ? "ACT_VM_HITCENTER" : "ACT_VM_MISSCENTER", tNow))
              viewModel.Play(vm, "ACT_VM_HITCENTER", tNow);
          } else if (held->clickRate > 0.f && wev.burst > 0) {
            // CWeaponPistol::GetPrimaryAttackActivity: the recoil sequences of a quick series
            const char* act = wev.burst < 2 ? "ACT_VM_RECOIL1" : wev.burst < 3 ? "ACT_VM_RECOIL2" : "ACT_VM_RECOIL3";
            if (!viewModel.Play(vm, act, tNow)) viewModel.Play(vm, "ACT_VM_PRIMARYATTACK", tNow);
          } else {
            viewModel.Play(vm, "ACT_VM_PRIMARYATTACK", tNow);
          }
        } else if (wev.firedSecondary) {
          if (wev.secondaryMelee) {
            if (!viewModel.Play(vm, meleeHit2 ? "ACT_VM_HITCENTER" : "ACT_VM_MISSCENTER2", tNow))
              viewModel.Play(vm, meleeHit2 ? "ACT_VM_HITCENTER2" : "ACT_VM_MISSCENTER", tNow);
          } else {
            // SMG1 grenade, AR2 orb and the shotgun's double load
            if (!viewModel.Play(vm, "ACT_VM_SECONDARYATTACK", tNow))
              viewModel.Play(vm, "ACT_VM_PRIMARYATTACK", tNow);
          }
        }
        if (wev.spray && viewModel.CurrentActivity(vm) != "ACT_VM_PRIMARYATTACK")
          viewModel.Play(vm, "ACT_VM_PRIMARYATTACK", tNow);
        if (wev.dryFire) viewModel.Play(vm, "ACT_VM_DRYFIRE", tNow);
        if (wev.secondaryDry) viewModel.Play(vm, "ACT_VM_DRYFIRE", tNow);
        if (wev.reloadStart) {
          // CWeaponShotgun::StartReload is ACT_SHOTGUN_RELOAD_START; the other
          // weapons' reloads are ACT_VM_RELOAD
          const char* act = nullptr;
          if (held->shellReload && viewModel.Has(vm, "ACT_SHOTGUN_RELOAD_START"))
            act = viewModel.Play(vm, "ACT_SHOTGUN_RELOAD_START", tNow) ? "ACT_SHOTGUN_RELOAD_START" : nullptr;
          if (!act) act = viewModel.Play(vm, "ACT_VM_RELOAD", tNow) ? "ACT_VM_RELOAD" : "ACT_SHOTGUN_RELOAD_START";
          if (std::strcmp(act, "ACT_SHOTGUN_RELOAD_START") == 0) viewModel.Play(vm, act, tNow);
          weapons.SetReloadFromAnim(viewModel.Duration(vm, act));
        }
        // CWeaponShotgun::Reload / FinishReload: one shell per ACT_VM_RELOAD,
        // then ACT_SHOTGUN_RELOAD_FINISH
        if (wev.reloadShell) {
          if (viewModel.Play(vm, "ACT_VM_RELOAD", tNow))
            weapons.SetReloadFromAnim(viewModel.Duration(vm, "ACT_VM_RELOAD"));
        }
        if (wev.reloadEnd) {
          if (viewModel.Play(vm, "ACT_SHOTGUN_RELOAD_FINISH", tNow))
            weapons.SetReloadFromAnim(viewModel.Duration(vm, "ACT_SHOTGUN_RELOAD_FINISH"));
        }
        // CWeaponShotgun::PrimaryAttack/SecondaryAttack set m_bNeedPump; the
        // pump follows the attack sequence and is its own ACT_SHOTGUN_PUMP
        if (wev.pump) {
          const char* attack = wev.firedSecondary ? "ACT_VM_SECONDARYATTACK" : "ACT_VM_PRIMARYATTACK";
          pumpAt = tNow + std::max(0.05f, viewModel.Duration(vm, attack));
          pumpVm = vm;
        }
        if (pumpAt > 0.0 && tNow >= pumpAt && pumpVm == vm) {
          viewModel.Play(vm, "ACT_SHOTGUN_PUMP", tNow);
          pumpAt = 0.0;
        }
        // CHL2MP_Player / CBaseViewModel: the lowered idle pose while sprinting
        // (ACT_VM_IDLE_LOWERED), back to ACT_VM_IDLE when the sprint stops
        if (!wev.fired && !wev.firedSecondary && !wev.secondaryCharge && !wev.reloadStart && !wev.reloadShell &&
            !wev.reloadEnd && !wev.thrown && !wev.dryFire && !wev.secondaryDry && weapons.Lowered() == 0.f) {
          const bool lower = inSpeed && player && !flyMode && !dead && !menuOpen && !weapons.SelectionOpen();
          const std::string act = viewModel.CurrentActivity(vm);
          if (lower && act != "ACT_VM_IDLE_LOWERED" && viewModel.Has(vm, "ACT_VM_IDLE_LOWERED"))
            viewModel.Play(vm, "ACT_VM_IDLE_LOWERED", tNow, true);
          else if (!lower && act == "ACT_VM_IDLE_LOWERED")
            viewModel.Play(vm, "ACT_VM_IDLE", tNow);
        }
      }
      attackWasW = atk;
      reloadWas = rld;
    }
    vprof.Begin("physics");
    // The props the player walks into or stands on are rebuilt as collision
    // brushes at 30 Hz (or after a 24-unit move), not every render frame: the
    // hull soup was rebuilt hundreds of times a second at high FPS.
    {
      static double nextDynamicBuild = -1.0;
      static xs::Vec3 lastDynamicAt(1e9f, 1e9f, 1e9f);
      const xs::Vec3 at(camPos[0], camPos[1], camPos[2]);
      if (player && (nextDynamicBuild < 0.0 || tNow >= nextDynamicBuild ||
                     (at - lastDynamicAt).Length() > 24.f)) {
        app.physProps.BuildDynamic(at, 260.f);
        nextDynamicBuild = tNow + 0.033;
        lastDynamicAt = at;
      }
    }
    // the physics props: the ticks of this frame, the player's hull pushing,
    // the impact sounds
    {
      float feet[3] = {0.f, 0.f, 0.f};
      const bool walking = player && !flyMode && !dead;
      if (player) player->Feet(feet);
      app.physProps.Step(simDt, cvars.Float("sv_gravity"), walking,
                         xs::Vec3(feet[0], feet[1], feet[2]),
                         player && player->IsDucked() ? 36.f : 72.f,
                         xs::Vec3(camPos[0], camPos[1], camPos[2]), fwd, yaw);
      // the projectiles: a swept trace each frame against the map and the props
      const xs::Vec3 projEye(camPos[0], camPos[1], camPos[2]);
      auto detonate = [&](const xs::Vec3& at, const xs::Vec3& n, float radius, float damage, const char* snd,
                          bool decal) {
        app.effects.Explosion(at + n * 8.f);
        if (decal) app.effects.Decal(renderer.get(), "Scorch", at, n);
        app.physProps.Explode(at, radius, 25000.f);
        gameSound.Emit(snd, at, 1.f);
        if (player && !godMode) {
          float f[3];
          player->Feet(f);
          const float d2 = (xs::Vec3(f[0], f[1], f[2] + 36.f) - at).Length();
          if (d2 < radius) damagePlayer(damage * (1.f - d2 / radius));
        }
      };
      for (Projectile& pr : projectiles) {
        if (simDt <= 0.f) break;
        using PK = Projectile::Kind;
        pr.life -= simDt;
        // the RPG's laser guidance: every think, 12.5% of the way to the dot
        // along the player's eye line (CMissile::MissileThink, RPG_HOMING_SPEED)
        if (pr.kind == PK::Rocket) {
          xs::Vec3 target = projEye + viewFwd * 8192.f;
          const auto dot = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                          projEye, target, 0x1 | 0x2 | 0x8);
          if (dot.hit) target = dot.endPos;
          const float sp = pr.vel.Length();
          if (sp > 1e-3f && (target - pr.pos).Length() > 1e-3f) {
            const xs::Vec3 vdir = pr.vel * (1.f / sp);
            xs::Vec3 tdir = target - pr.pos;
            tdir = tdir * (1.f / tdir.Length());
            xs::Vec3 nv = vdir * 0.875f + tdir * 0.125f;  // (1 - RPG_HOMING_SPEED) v + h t
            nv = nv * (1.f / std::max(1e-5f, nv.Length()));
            pr.vel = nv * sp;
          }
        }
        if (pr.kind == PK::Bait) pr.vel.z -= cvars.Float("sv_gravity") * simDt;  // MOVETYPE_FLYGRAVITY
        else if (pr.kind == PK::Bolt) pr.vel.z -= cvars.Float("sv_gravity") * 0.05f * simDt;  // the bolt's own gravity
        else if (pr.kind == PK::SmgGrenade) pr.vel.z -= cvars.Float("sv_gravity") * 0.66f * simDt;  // gravity 400
        else if (pr.kind == PK::Flare || pr.kind == PK::Molotov || pr.kind == PK::Brick)
          pr.vel.z -= cvars.Float("sv_gravity") * simDt;
        const xs::Vec3 next = pr.pos + pr.vel * simDt;
        const float len = (next - pr.pos).Length();
        const xs::Vec3 dir = (next - pr.pos) * (1.f / std::max(len, 1e-4f));
        const auto tr = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0), pr.pos, next, 0x1 | 0x2 | 0x8);
        const float tw = tr.hit ? tr.fraction * len : len;
        float tp = 0.f;
        const int pi = app.physProps.RayHit(pr.pos, dir, tw, &tp, false);
        const bool hit = pi >= 0 || tr.hit;
        const xs::Vec3 at = pi >= 0 ? pr.pos + dir * tp : (tr.hit ? tr.endPos : next);
        const xs::Vec3 n = pi >= 0 ? dir * -1.f : tr.planeNormal;
        if (pr.kind == PK::Rocket) {
          pr.trail -= simDt;
          if (pr.trail <= 0.f) { app.effects.Trail(pr.pos); pr.trail = 0.02f; }
          app.effects.Glow(pr.pos, 10.f);
        } else if (pr.kind == PK::Bolt) {
          app.effects.Streak(pr.pos - dir * 14.f, pr.pos, 0.001f);
        } else if (pr.kind == PK::SmgGrenade) {
          pr.trail -= simDt;
          if (pr.trail <= 0.f) { app.effects.Trail(pr.pos); pr.trail = 0.03f; }
          app.effects.Glow(pr.pos, 6.f);
        } else if (pr.kind == PK::CombineBall) {
          pr.trail -= simDt;
          if (pr.trail <= 0.f) { app.effects.Trail(pr.pos); pr.trail = 0.01f; }
          app.effects.Glow(pr.pos, 18.f);
        } else if (pr.kind == PK::Flare) {
          app.effects.Glow(pr.pos, 8.f);
        } else if (pr.kind == PK::Molotov) {
          pr.trail -= simDt;
          if (pr.trail <= 0.f) { app.effects.Trail(pr.pos); pr.trail = 0.03f; }
          app.effects.Glow(pr.pos, 7.f);
        } else if (pr.kind == PK::Concussive) {
          app.effects.Glow(pr.pos, 14.f);
        } else if (pr.kind == PK::Brick || pr.kind == PK::Manhack) {
          app.effects.Streak(pr.pos - dir * 10.f, pr.pos, 0.001f);
        }
        if (hit && pr.kind == PK::Bait) {  // CGrenadeBugBait::BugBaitTouch: the splat, then removed
          gameSound.Emit("GrenadeBugBait.Splat", at, 1.f);
          app.effects.Impact(renderer.get(), at, n, "antlion", false);
          pr.life = 0.f;
        } else if (hit) {
          if (pr.kind == PK::Rocket) {
            // the blast: fire, smoke, a scorch, the props thrown, the player hurt nearby
            detonate(at, n, 250.f, pr.damage, "BaseExplosionEffect.Sound", true);
          } else if (pr.kind == PK::SmgGrenade) {
            // CGrenadeAR2::Detonate: sk_smg1_grenade_radius and the skill damage
            detonate(at, n, pr.radius, pr.damage, "BaseExplosionEffect.Sound", true);
          } else if (pr.kind == PK::CombineBall) {
            // CPropCombineBall::DoExplosion plus the impact damage
            detonate(at, n, pr.radius, pr.damage, "NPC_CombineBall.Explosion", true);
          } else if (pr.kind == PK::Flare) {
            // CFlare::FlareTouch: a small burning impact
            detonate(at, n, 64.f, pr.damage, "BaseExplosionEffect.Sound", false);
            fires.push_back(FireField{at, 32.f, 64.f, 5.f});
          } else if (pr.kind == PK::Molotov) {
            detonate(at, n, pr.radius, pr.damage, "BaseGrenade.Explode", true);
            fires.push_back(FireField{at, 48.f, 180.f, 10.f});
          } else if (pr.kind == PK::Concussive) {
            // CWeaponCGuard::DelayedFire: a 200-damage concussive blast
            detonate(at, n, pr.radius, pr.damage, "BaseExplosionEffect.Sound", true);
          } else if (pr.kind == PK::Brick) {
            if (pi >= 0) app.physProps.Push(pi, dir, pr.damage * 300.f, at);
            else app.effects.Impact(renderer.get(), at, n, gameSound.SurfaceOfTexinfo(app.world, tr.texinfo));
            gameSound.BulletImpact("default", at);
          } else if (pr.kind == PK::Manhack) {
            app.effects.Impact(renderer.get(), at, n, "metal", false);
          } else {  // the bolt stays in the wall, or pushes the prop
            if (pi >= 0) app.physProps.Push(pi, dir, pr.damage * 300.f, at);
            else {
              app.effects.Streak(at - dir * 14.f, at + dir * 2.f, 20.f);
              app.effects.Impact(renderer.get(), at, n, gameSound.SurfaceOfTexinfo(app.world, tr.texinfo));
            }
            gameSound.Emit("Weapon_Crossbow.BoltHitWorld", at, 1.f);
          }
          pr.life = 0.f;
        } else if (pr.life <= 0.f && (pr.kind == PK::CombineBall || pr.kind == PK::SmgGrenade)) {
          // the combine ball's own 2 s timer, and a safety fuse for the grenade
          detonate(pr.pos, xs::Vec3(0, 0, 1), pr.radius, pr.damage,
                   pr.kind == PK::CombineBall ? "NPC_CombineBall.Explosion" : "BaseExplosionEffect.Sound", false);
        }
        pr.pos = next;
      }
      projectiles.erase(std::remove_if(projectiles.begin(), projectiles.end(),
                                       [](const Projectile& p) { return p.life <= 0.f; }),
                        projectiles.end());
      // the frag grenades: the blips (every second, every 0.3 s in the last 1.5),
      // the glow, then Detonate: the blast of the skill's damage over 250 units
      for (size_t gi = 0; gi < grenades.size();) {
        LiveGrenade& g = grenades[gi];
        xs::Vec3 at;
        if (app.physProps.PropId(g.prop) != g.id || !app.physProps.PropPosition(g.prop, at)) { grenades.erase(grenades.begin() + (long)gi); continue; }
        app.effects.Glow(at, 4.f);
        if (simClock >= g.nextBlip && simClock < g.detonate) {
          gameSound.Emit("Grenade.Blip", at, 1.f);
          g.nextBlip = simClock + (g.detonate - simClock <= 1.5 ? 0.3 : 1.0);
        }
        if (simClock < g.detonate) { gi++; continue; }
        const float radius = xs::demo::GameSkill().Get("sk_fraggrenade_radius", 250.f);
        app.effects.Explosion(at + xs::Vec3(0, 0, 8));
        const auto down = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0), at,
                                                         at - xs::Vec3(0, 0, 32), 0x1);
        if (down.hit) app.effects.Decal(renderer.get(), "Scorch", down.endPos, down.planeNormal);
        const int removed = g.prop;
        grenades.erase(grenades.begin() + (long)gi);
        app.physProps.RemoveProp(renderer.get(), removed);
        for (LiveGrenade& o : grenades)
          if (o.prop > removed) o.prop--;
        for (WorldWeaponPickup& wp : weaponPickups)
          if (wp.prop > removed) wp.prop--;
        for (LiveMine& m : mines)
          if (m.prop > removed) m.prop--;
        for (Charger& c : chargers)
          if (c.prop > removed) c.prop--;
        app.physProps.Explode(at, radius, 25000.f);
        gameSound.Emit("BaseGrenade.Explode", at, 1.f);
        if (std::getenv("XS_WPNDIAG")) std::printf("[weapon] frag detonated at %.0f %.0f %.0f\n", at.x, at.y, at.z);
        if (player && !godMode) {
          float f[3];
          player->Feet(f);
          const float d2 = (xs::Vec3(f[0], f[1], f[2] + 36.f) - at).Length();
          if (d2 < radius) damagePlayer(g.damage * (1.f - d2 / radius));
        }
      }
      // portable_thumper: a shock every thumpfrequency seconds (2 s); there is
      // no antlion AI yet, so it pushes the physics props in its radius
      for (LiveMine& m : mines) {
        if (!m.thumper || simClock < m.nextPulse) continue;
        m.nextPulse = simClock + 2.0;
        app.effects.Explosion(m.pos + xs::Vec3(0, 0, 4));
        app.physProps.Explode(m.pos, m.radius, 8000.f);
        gameSound.Emit("PortableThumper.ThumpSound", m.pos, 1.f);
        if (std::getenv("XS_WPNDIAG")) std::printf("[weapon] thumper pulse\n");
      }
      // the NPC AI layer: sight -> enemy memory -> squad -> schedule/task
      // (CAI_BaseNPC) -> navmesh movement -> weapon ItemPostFrame
      if (player && !dead) {
        // NPC thinking is 20 Hz by default; the render frame still draws and
        // the physics/projectiles run at full rate. The old every-frame pass
        // did a line-of-sight trace for all 23 map NPCs and was the largest
        // remaining CPU phase on town maps.
        static double nextNpcAi = -1.0, lastNpcAi = 0.0;
        const float aiHz = std::max(1.f, cvars.Float("npc_ai_hz"));
        const bool npcThink = nextNpcAi < 0.0 || tNow >= nextNpcAi;
        if (npcThink) nextNpcAi = tNow + 1.0 / aiHz;
        if (npcThink) {
        const float aiDt = std::clamp((float)(tNow - lastNpcAi), 0.001f, 0.1f);
        lastNpcAi = tNow;
        const xs::Vec3 playerEye(camPos[0], camPos[1], camPos[2]);
        // first pass: every seeing member updates its squad's shared memory
        for (xs::npc::Agent& a : npcAgents) {
          if (a.dead) continue;
          xs::Vec3 to = playerEye - a.eye;
          const float d = to.Length();
          if (d < 1.f) continue;
          const auto los = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                          a.eye, playerEye, 0x1 | 0x2 | 0x8);
          const bool vis = !los.hit || los.fraction > 0.98f;
          if (vis && a.squad >= 0) {
            xs::npc::EnemyMemory m;
            m.enemyId = 0;
            m.lastSeen = playerEye;
            m.lastSeenAt = tNow;
            m.visible = true;
            m.strength = 1.f;
            auto& sq = npcSquads[a.squad];
            sq.id = a.squad;
            sq.Add((int)(&a - npcAgents.data()));
            sq.Share(m);
          }
        }
        // second pass: brain + path + weapon
        for (size_t ai = 0; ai < npcAgents.size(); ai++) {
          xs::npc::Agent& a = npcAgents[ai];
          if (a.dead) continue;
          const int wi = weapons.IndexOf(a.weapon);
          if (wi < 0) continue;
          const xs::demo::WeaponDef& wd = weapons.All()[(size_t)wi];
          if (a.weapon != wd.cls) a.weapon = wd.cls;
          xs::Vec3 toPlayer = playerEye - a.eye;
          float dist = toPlayer.Length();
          if (dist < 1.f) continue;
          toPlayer = toPlayer * (1.f / dist);
          const auto los = xs::collision::TraceBoxBrushes(app.world, xs::Vec3(0, 0, 0), xs::Vec3(0, 0, 0),
                                                          a.eye, playerEye, 0x1 | 0x2 | 0x8);
          const bool visible = !los.hit || los.fraction > 0.98f;
          if (a.squad >= 0) {
            auto sq = npcSquads.find(a.squad);
            if (sq != npcSquads.end()) {
              sq->second.AssignRoles(npcAgents);
              sq->second.Apply(a);
            }
          }
          const xs::npc::BrainOutput brain =
              xs::npc::UpdateBrain(a, wd, playerEye, visible, true, dist, aiDt, tNow);
          if (brain.schedule != a.lastSchedule || brain.task != a.lastTask) {
            const bool interrupted =
                brain.schedule != a.lastSchedule && a.lastSchedule >= 0 &&
                xs::npc::SchedulePriority((xs::npc::Schedule)brain.schedule) >
                    xs::npc::SchedulePriority((xs::npc::Schedule)a.lastSchedule);
            a.lastSchedule = brain.schedule;
            a.lastTask = brain.task;
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[ai] %s schedule %s task %s role=%s squad %d memory %.2f "
                          "(dist %.0f visible %d%s)\n",
                          a.name.c_str(), xs::npc::ScheduleName(brain.schedule),
                          xs::npc::TaskName(brain.task), xs::npc::RoleName(a.squadRole), a.squad,
                          a.enemy.strength, dist, (int)visible, interrupted ? ", interrupt" : "");
          }
          if (a.task == (int)xs::npc::Task::FindCover && a.hasCover)
            xs::npc::CompleteTask(a);
          bool moved = false;
          const xs::Vec3 prevFeet = a.feet;
          if (brain.move) {
            const float stop = brain.schedule == (int)xs::npc::Schedule::Chase
                                   ? std::max(80.f, xs::npc::MaxRange(wd) * 0.75f)
                                   : 0.f;
            if (navReady && (brain.schedule == (int)xs::npc::Schedule::Chase ||
                             brain.schedule == (int)xs::npc::Schedule::Search)) {
              if (a.path.empty() || (a.pathGoal - brain.moveTarget).Length() > 128.f ||
                  a.pathIndex >= a.path.size()) {
                a.path = navMesh.FindPath(a.feet, brain.moveTarget);
                a.pathIndex = 0;
                a.pathGoal = brain.moveTarget;
                if (std::getenv("XS_WPNDIAG"))
                  std::printf("[nav] %s path %zu points to %.0f %.0f\n", a.name.c_str(), a.path.size(),
                              brain.moveTarget.x, brain.moveTarget.y);
              }
              if (!a.path.empty())
                moved = xs::nav::MoveAlongPath(a.feet, a.eye, a.path, a.pathIndex, a.moveSpeed, aiDt, navClear);
            } else {
              moved = xs::npc::MoveTowards(a, brain.moveTarget, aiDt, stop);
            }
          }
          // the host completes the schedule's non-timed tasks: a path request
          // ends when a path exists, a move when it stopped moving
          if (a.task == (int)xs::npc::Task::GetPath) xs::npc::CompleteTask(a);
          if (a.task == (int)xs::npc::Task::Move && (!brain.move || !moved))
            xs::npc::CompleteTask(a);
          if (moved) {
            const float oldZ = a.feet.z;
            a.feet.z = NpcFloorZ(app.world, a.feet);
            a.eye.z += a.feet.z - oldZ;
            if (a.prop >= 0) app.physProps.SetPropPosition(a.prop, a.propId, a.feet);
            toPlayer = playerEye - a.eye;
            dist = toPlayer.Length();
            if (dist > 1.f) toPlayer = toPlayer * (1.f / dist);
            const xs::Vec3 step = a.feet - prevFeet;
            if (step.Length() > 1e-3f)  // the character turns into its movement
              a.bodyYaw = std::atan2(step.y, step.x) * (180.f / 3.14159265f);
          }
          // visible NPCs face the enemy (backpedalling when moving away)
          if (visible) a.bodyYaw = std::atan2(toPlayer.y, toPlayer.x) * (180.f / 3.14159265f);
          if (a.task == (int)xs::npc::Task::FaceEnemy) xs::npc::CompleteTask(a);
          // every frame runs reload even without sight; weapon attack uses the
          // current visibility and range condition
          const xs::npc::Shot shot = xs::npc::Update(a, wd, aiDt, visible, dist, 1.f, a.eye, toPlayer);
          if (a.task == (int)xs::npc::Task::Reload && a.reloadLeft <= 0.f)
            xs::npc::CompleteTask(a);
          if (shot.fired && (a.task == (int)xs::npc::Task::Attack ||
                             a.task == (int)xs::npc::Task::Suppress))
            xs::npc::CompleteTask(a);
          if (!shot.fired) continue;
          if (shot.secondary) {
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[npc] %s fired secondary %s (kind %d, ammo2 %d)\n", a.name.c_str(),
                          shot.cls.c_str(), shot.secondaryKind, a.ammo2);
            Projectile pr;
            pr.kind = shot.secondaryKind == (int)xs::demo::WeaponDef::Secondary::Ar2Orb
                          ? Projectile::Kind::CombineBall
                          : Projectile::Kind::SmgGrenade;
            pr.pos = a.eye;
            pr.vel = toPlayer * 1000.f;
            pr.damage = wd.damage;
            pr.radius = 250.f;
            pr.life = 2.0f;
            projectiles.push_back(pr);
          } else if (shot.melee) {
            if (visible && dist <= 75.f) damagePlayer(shot.damage);
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[npc] %s crowbar swing at %.0f (visible %d)\n", a.name.c_str(), dist, (int)visible);
          } else {
            if (visible) damagePlayer(shot.damage * (float)std::max(1, shot.pellets));
            if (std::getenv("XS_WPNDIAG"))
              std::printf("[npc] %s fired %s at %.0f (visible %d, clip %d reserve %d)\n", a.name.c_str(),
                          shot.cls.c_str(), dist, (int)visible, a.clip, a.reserve);
          }
          gameSound.Emit(wd.sndSingle.empty() ? "Weapon_SMG1.Single" : wd.sndSingle, a.eye, 0.7f);
        }
        }
      }
      // CFireSystem propagation: the same fire fields burn the NPC agents
      xs::npc::DamageAgents(fires, simDt, npcAgents);
      for (xs::npc::Agent& a : npcAgents) {
        if (a.dead && !a.reportedDead) {
          a.reportedDead = true;
          if (std::getenv("XS_WPNDIAG"))
            std::printf("[npc] %s died (health 0, burning %d)\n", a.name.c_str(), (int)a.burning);
          const std::string deathCap = captionTable.Get("NPC_Combine.Death");
          if (!deathCap.empty() && cvars.Int("cc_subtitles") != 0)
            captions.Show(deathCap, tNow, 2.0f);
        }
        // CBaseAnimating::BecomeRagdoll: the dead agent's character model becomes
        // a vphysics ragdoll (its .phy solid hulls and ball-socket constraints),
        // simulated by the same world as the map's prop_ragdolls
        if (!a.dead || a.ragdollSpawned || !app.sourceMaterials) continue;
        if (!xs::npc::TakeRagdollTransition(a)) continue;
        const std::string model =
            a.model.empty() ? xs::demo::NpcVisual::PreferredModel(a.name) : a.model;
        const size_t before = app.physProps.RagdollCount();
        if (app.physProps.AddRagdoll(renderer.get(), app.sourceMaterials->Files(), model, a.feet,
                                     xs::Vec3(0.f, a.bodyYaw, 0.f))) {
          a.ragdoll = (int)before;
          // a deterministic sideways shove at chest height so the corpse topples
          const float ang = (float)(before * 2.399963229728653);
          const xs::Vec3 push(std::cos(ang), std::sin(ang), 0.15f);
          const xs::Vec3 at = a.feet + xs::Vec3(0.f, 0.f, 48.f);
          for (int p = 0; p < 16; p++) app.physProps.PushRagdoll(a.ragdoll, p, push, 90.f, at);
          if (std::getenv("XS_WPNDIAG"))
            std::printf("[npc] %s death ragdoll=%d model=%s\n", a.name.c_str(), a.ragdoll,
                        model.c_str());
        } else if (std::getenv("XS_WPNDIAG")) {
          std::printf("[npc] %s death: %s has no ragdoll data\n", a.name.c_str(), model.c_str());
        }
      }
      // the fire fields: grow at RADIUS_GROW_RATE 50 in/s up to their maximum,
      // burn for their life, damage the player inside, and expire
      for (size_t i = 0; i < fires.size();) {
        FireField& f = fires[i];
        f.life -= simDt;
        f.radius = std::min(f.maxRadius, f.radius + 50.f * simDt);
        app.effects.Glow(f.pos + xs::Vec3(0, 0, 6), std::min(20.f, 4.f + f.radius * 0.06f), 0.06f);
        if (player && !godMode) {
          float ft[3];
          player->Feet(ft);
          const float dist = (xs::Vec3(ft[0], ft[1], ft[2] + 36.f) - f.pos).Length();
          if (dist < f.radius) damagePlayer(22.f * simDt * (1.f - dist / f.radius));
        }
        if (f.life <= 0.f)
          fires.erase(fires.begin() + (long)i);
        else
          i++;
      }
      app.effects.Update(simDt);
      app.physProps.PlayImpacts([&](const std::string& name, const xs::Vec3& at, float vol) {
        gameSound.Emit(name, at, vol);
      });
    }
    vprof.Begin("sound");
    vprof.Begin("sound: setup+cvar");
    // the sound: listener at the eye, footsteps of the walking player
    {
      const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
      if (app.sourceMaterials) gameSound.SetFiles(&app.sourceMaterials->Files());
#ifdef XS_HAVE_OPENAL
      // the snd_* gain variables and the dsp_* cvars go to the engine every
      // frame (the soundscapes wrote dsp_room / dsp_volume through the cvars;
      // their write callback binds itself here once the cvar table exists)
      gameSound.SetSoundscapeCvarWrite(setGameCvar);
      xs::audio::GainParams gp;
      gp.refdb = cvars.Float("snd_refdb");
      gp.refdist = cvars.Float("snd_refdist");
      gp.foliage = cvars.Float("snd_foliage_db_loss");
      gp.gain = cvars.Float("snd_gain");
      gp.gainMax = cvars.Float("snd_gain_max");
      gp.gainMin = cvars.Float("snd_gain_min");
      gameSound.Engine().SetGainParams(gp);
      gameSound.Engine().SetObscuredGainDb(cvars.Float("snd_obscured_gain_db"));
      gameSound.Engine().SetMusicVolume(cvars.Float("snd_musicvolume"));
      const int dspRoom = cvars.Int("dsp_room");
      gameSound.Engine().SetReverbPreset(dspRoom, nullptr);
      if (std::getenv("XS_SOUNDDIAG") && dspRoom != lastDspRoom) {  // a soundscape set it
        lastDspRoom = dspRoom;
        std::printf("[sound] dsp_room %d, dsp_volume %.2f\n", dspRoom, cvars.Float("dsp_volume"));
      }
      gameSound.Engine().SetDspVolume(cvars.Float("dsp_volume"));
      gameSound.Engine().SetDspOff(cvars.Int("dsp_off") != 0);
#endif
      if (player && !flyMode && !dead) {
        vprof.Begin("sound: footsteps");
        float feet[3], vel[3];
        player->Feet(feet);
        player->Velocity(vel);
        gameSound.Footsteps(app.world, xs::Vec3(feet[0], feet[1], feet[2]), xs::Vec3(vel[0], vel[1], vel[2]),
                            player->OnGround(), player->IsDucked(), simDt);
      }
      vprof.Begin("sound: soundscape");
      gameSound.Soundscape(app.world, eyeV, fwd, right.Cross(fwd), simDt, tNow,
                           cvars.Float("soundscape_fadetime"));
      vprof.Begin("sound: engine update");
      gameSound.Frame(eyeV, fwd, right.Cross(fwd), cvars.Float("snd_volume") / 100.f,
                      (cvars.Int("snd_mute") != 0 || focusMuted));
    }
    vprof.Begin("begin frame (gpu wait)");
    renderer->BeginFrame(0.f, 0.f, 0.f);  // black: nothing renders outside the map
    vprof.Begin("hdr+setup");
    // HDR (Source's HDR_TYPE_INTEGER: mat_hdr_level 2 on a map lit for HDR):
    // every 3D shader multiplies its result by the tone map scale
    // (TurnOnToneMapping moves it toward the exposure control's goal before the
    // view is drawn); levels 1 and 2 add the bloom after the view. Our shaders
    // work on gamma-2.2 values, so they take the scale as linear^(1/2.2).
    const int hdrLevel = cvars.Int("mat_hdr_level");
    app.hdrWanted = hdrLevel >= 2;
    const bool mapHdr = !app.world.raw.lightingHDR.empty();  // MapHasHDRLighting
    const bool hdrOn = hdrLevel >= 2 && app.hdrLighting && mapHdr;
    xs::hdr::ToneSettings toneSet;
    toneSet.algorithm = cvars.Int("mat_tonemap_algorithm") == 0 ? 0 : 1;
    toneSet.percentBrightPixels = cvars.Float("mat_tonemap_percent_bright_pixels");
    toneSet.percentTarget = cvars.Float("mat_tonemap_percent_target");
    toneSet.minAvgLum = cvars.Float("mat_tonemap_min_avglum");
    toneSet.manualRate = cvars.Float("mat_hdr_manual_tonemap_rate");
    toneSet.accelerateDown = cvars.Float("mat_accelerate_adjust_exposure_down");
    toneSet.regionX = cvars.Float("mat_exposure_center_region_x");
    toneSet.regionY = cvars.Float("mat_exposure_center_region_y");
    if (hdrOn) toneMapper.Advance(dt, toneSet);
    const float toneLinear = hdrOn ? toneMapper.Current() : 1.f;
    const float toneGamma = std::pow(std::max(toneLinear, 1e-4f), 1.f / 2.2f);
    // a world group: the material path (bump, envmap, blend) for the world's
    // surfaces, the lit path for the static props' batches
    // refr: the frame copy the water refracts (GrabFrameTexture; 0: none)
    // rtCam: a func_monitor's screen takes its point_camera's live feed
    // (CMonitorScreen binds "_rt_camera" to the camera's RT before its draw)
    const float* viewEye = camPos;  // the drawn view's eye (drawView switches it)
    // the player's flashlight of this frame (drawView re-enables it for the
    // main view; the feeds are drawn with it off)
    float flashPos[3] = {camPos[0], camPos[1], camPos[2]}, flashDir[3] = {viewFwd.x, viewFwd.y, viewFwd.z};
    // headless diag: XS_SKIP=cube,world,water,rtt,props,blend,effects,cameras,vm
    // leaves out the named passes of the frame (A/B of a visual artifact)
    static const std::string skipPasses = std::getenv("XS_SKIP") ? std::getenv("XS_SKIP") : "";
    auto skip = [](const char* pass) { return skipPasses.find(pass) != std::string::npos; };
    // cached once per frame (the cvar lookups used to run for every group of
    // every view: 668 groups x 4 lookups x the RTT cameras)
    const bool cvBumpmap = cvars.Int("mat_bumpmap") != 0, cvSpecular = cvars.Int("mat_specular") != 0;
    const bool cvDetail = cvars.Int("mat_detail") != 0, cvSelfIllum = cvars.Int("mat_selfillum") != 0;
    const bool cvDrawProps = cvars.Int("r_drawstaticprops") != 0;
    auto drawGroup = [&](const Group& g, const xs::Mat4& m, uint32_t refr, int rtCam = -1,
                         float fogScale = 1.f) {
      if (!g.world) {
        renderer->DrawLitMesh(g.mesh, g.tex, g.lightmap, m);
        return;
      }
      xs::rhi::WorldMaterial wm = g.wm;
      wm.base = g.tex;
      if (rtCam >= 0 && g.rtMonitor && (int)app.rtCameras.size() > rtCam) {
        if (app.rtCameras[(size_t)rtCam].tex) wm.base = app.rtCameras[(size_t)rtCam].tex;
      }
      wm.lightmap = g.lightmap;
      wm.eye[0] = viewEye[0]; wm.eye[1] = viewEye[1]; wm.eye[2] = viewEye[2];
      // the $texture2 overlay rides its TextureScroll proxy (rate .06, angle
      // -90: down the V axis), looping every texture length
      if (wm.hasOverlay) wm.overlayOffset = (float)std::fmod(tNow * 0.06, 1.0);
      if (!cvBumpmap && !wm.water) { wm.hasBump = false; wm.bumpLightmaps = false; }
      if (!cvSpecular && !wm.water) wm.hasEnv = false;
      if (!cvDetail) wm.detail = 0;
      if (!cvSelfIllum) wm.selfIllum = false;
      if (wm.water) {
        // the scroll offsets of this moment: the rates times the time
        const float t = (float)std::fmod(tNow, 1000.0);
        for (int i = 0; i < 4; i++) wm.scroll[i] = g.wm.scroll[i] * t;
        wm.refraction = refr;
      }
      // the world fog of this frame (env_fog_controller): with fogblend the two
      // colors blend by the view direction (the shader's PS: t =
      // 0.5*dot(forward, normalize(fogdir)) + 0.5). The 3D skybox's eye-space
      // distances are 1/scale of the real ones (CSkyboxView scales its fog the
      // same way), so its pass rides the fogScale argument.
      // headless diag: XS_SKIP=fog leaves the fog out (A/B proof)
      if (!wm.water && app.fog.on && !skip("fog")) {
        float t = 0.5f;
        if (app.fog.blend) {
          const float* d = app.fog.dir;
          const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
          if (len > 1e-6f) {
            const float dv = (fwd.x * d[0] + fwd.y * d[1] + fwd.z * d[2]) / len;
            t = 0.5f * dv + 0.5f;
          }
        }
        wm.fogColor[0] = app.fog.color1[0] + (app.fog.color2[0] - app.fog.color1[0]) * t;
        wm.fogColor[1] = app.fog.color1[1] + (app.fog.color2[1] - app.fog.color1[1]) * t;
        wm.fogColor[2] = app.fog.color1[2] + (app.fog.color2[2] - app.fog.color1[2]) * t;
        wm.fogOn = true;
        wm.fogStart = app.fog.start * fogScale;
        wm.fogEnd = app.fog.end * fogScale;
        wm.fogMaxDensity = app.fog.maxDensity;
      }
      renderer->DrawWorldMesh(g.mesh, wm, m);
    };
    renderer->SetToneMapScale(toneGamma);
    vprof.Begin("prop upload");
    app.physProps.Upload(renderer.get(), app.world);  // this frame's prop vertices (before any pass)
    // the whole 3D view of one camera (the sky, the world, the brush entities,
    // the props and the translucent lists): the main view and every
    // point_camera's feed call it (Source renders its RT views through the
    // same CViewRender). forMonitor: the feed pass (no flashlight, no camera
    // screens' own feeds: they would sample the target being written)
    auto drawView = [&](const xs::Mat4& vproj, const float* vEye, const xs::Vec3& vfwd,
                        const xs::Vec3& vup, bool forMonitor) {
      const xs::Vec3 eyeP(vEye[0], vEye[1], vEye[2]);
      const xs::vis::Frustum fr = xs::vis::FrustumFromViewProj(vproj);
      const float fovFactor = cvars.Float("fov_desired") / 75.f;  // Source's GetFOVDistanceAdjustFactor
      viewEye = vEye;
      vprof.Begin("sky");
    // mat_wireframe (cheat); backed by the OpenGL backend, no-op elsewhere
    renderer->SetWireframe(cvars.Int("mat_wireframe") == 1);
    // headless diag: XS_NOSKY=1 draws without the 3D skybox pass (A/B proof)
    static const bool noSky = std::getenv("XS_NOSKY") != nullptr;
    // Which sky this view draws is the compile-time fact on the eye's leaf
    // (Source's IsSkyboxVisibleFromPoint -> SkyboxVisibility_t; the flags are
    // per the leaf's own PVS, per the bspfile.h comment, so an indoor leaf
    // whose PVS reaches the outside sky carries the bit too): LEAF_FLAGS_SKY
    // 0x01 — the 3D skybox, LEAF_FLAGS_SKY2D 0x04 — the flat cube only; the 3D
    // bit wins (vrad clears the 2D bit when it sets the 3D one). A map whose
    // leaves carry no flags keeps the old behaviour (the cube and the 3D pass
    // always).
    int skyVis = 0;  // 0 none, 1 = the 2D cube, 2 = the 3D skybox
    if (app.leafSkyFlags) {
      const int li = xs::FindLeaf(app.world, eyeP);
      if (li >= 0 && (size_t)li < app.world.leaves.size()) {
        const uint8_t f = app.world.leaves[(size_t)li].flags;
        if (f & 0x01) skyVis = 2;
        else if (f & 0x04) skyVis = 1;
      }
    }
    const int r3dsky = cvars.Int("r_3dsky");
    // the 3D pass: Source's CSkyboxView::Setup gates it on the leaf's SKY bit
    // (r_3dsky 2 forces it where the flags say otherwise), r_3dsky != 0, and
    // the map's sky_camera facts (area != 255, scale > 0)
    const bool want3d = r3dsky != 0 && !app.skyGroups.empty() && !noSky &&
                        app.skyScale > 0.f && app.skyArea >= 0 &&
                        (!app.leafSkyFlags || skyVis == 2 || r3dsky == 2);
    // the 2D skybox cube centered on the eye (Source R_DrawSkyBox draws it at
    // CurrentViewOrigin): the cube is built around the origin, so the matrix is
    // the full view composed with the eye shift (composing another LookAt
    // rotated the cube by the view a second time - the sky faced wrong faces).
    // r_skybox gates it; the cube draws wherever the leaf sees ANY sky (the 3D
    // pass draws over it and wins where the instance covers the dome - the
    // instance's openings show the flat cube, as in Source); a 2D-only leaf
    // gets the cube without the 3D pass. A map without leaf flags keeps the
    // cube unconditionally, as before.
    if (!skip("cube") && cvars.Int("r_skybox") != 0 &&
        (!app.leafSkyFlags || skyVis != 0)) {
      const xs::Mat4 cubeVp = vproj * xs::Mat4::Translate(eyeP.x, eyeP.y, eyeP.z);
      // the HDR sky's light takes the tone map scale (sky_hdr_dx9: TONEMAP_SCALE_LINEAR,
      // DrawMesh multiplies it in); an LDR sky texture is shown as is
      const float skyTint = app.skyHdr ? 1.f : 1.f / toneGamma;
      for (int i = 0; i < 6; i++)
        if (app.skyMesh[i] && app.skyTex[i])
          renderer->DrawMesh(app.skyMesh[i], app.skyTex[i], cubeVp, skyTint, skyTint, skyTint, false);
    }
    // the 3D skybox first, then the depth is cleared so every world face covers
    // it. Source (CSkyboxView::DrawInternal): the sky view's camera sits at
    // skyOrigin + eye / skyScale and the compiled instance (vbsp compressed it
    // 1/scale around sky_camera) is drawn unscaled. With our camera still at
    // `eye` the equivalent vertex matrix is the pure shift
    //   v' = v + eye*(1 - 1/scale) - skyOrigin
    // (gives the true 1/scale parallax; a Scale() would blow the instance up
    // skyScale times, and a plain (eye - skyOrigin) shift draws it 1/scale
    // small right at the eye - both were tried and rejected).
    renderer->SetFlashlight(false, nullptr, nullptr, 0.f, 0.f, 0.f);  // not in the sky
    if (want3d) {
      const float s1 = 1.f - 1.f / app.skyScale;
      const xs::Mat4 skym = xs::Mat4::Translate(eyeP.x * s1 - app.skyOrigin[0],
                                                eyeP.y * s1 - app.skyOrigin[1],
                                                eyeP.z * s1 - app.skyOrigin[2]);
      const xs::Mat4 vpSky = vproj * skym;
      for (const Group& g : app.skyGroups) {
        if (g.mesh == 0) continue;
        renderer->SetCullBackFaces(g.cull);
        drawGroup(g, vpSky, 0, -1, 1.f / app.skyScale);
      }
      renderer->SetCullBackFaces(false);
      renderer->ClearDepth();
    }
    const bool drawProps = cvDrawProps;
    // the world's visible faces this frame (R_MarkLeaves: the view cluster's
    // PVS, then the leaves in the frustum); each world batch then draws only
    // the index runs of its visible faces
    const bool worldCull = app.worldVis.Built() && !skip("vis");
    if (worldCull) {
      // Source's CViewRender::SetupVis: PVS AND the client's area bits; the
      // latter are recomputed from the areaportal graph every frame (the
      // portal plane test and func_areaportalwindow's distance fade).
      const bool noVis = cvars.Int("r_novis") != 0;
      uint8_t areaBits[32], portalBits[24];
      app.areaPortals.Compute(eyeP, cvars.Int("r_areaportals") != 0 && !noVis, fovFactor,
                              areaBits, portalBits);
      app.worldVis.SetAreaBits(areaBits);
      app.worldVis.Mark(app.world, eyeP, fr,
                        noVis, cvars.Int("r_lockpvs") != 0);
    }
    // Build 0023: on a big map the visible index runs of every group are built
    // on the pool; the draw passes below only apply them and issue the draws
    // (renderer calls stay on this thread). A small map's culling costs less
    // than a pool round trip, so it runs inline as before.
    static std::vector<uint32_t> visRanges;
    std::vector<uint8_t> groupDrawn;
    std::vector<std::vector<uint32_t>> groupRanges;
    // xsource_mcore: with workers enabled the per-group culling pays off even
    // on an average map; without them the old threshold keeps small jobs inline
    const bool cullParallel = worldCull && app.cullSpans_ >=
                              (xs::threads::Pool().Enabled() ? 512u : 8192u);
    if (cullParallel) {
      groupDrawn.assign(app.groups.size(), 0);
      groupRanges.resize(app.groups.size());
      xs::threads::ParallelFor(app.groups.size(), [&](size_t gi) {
        const Group& g = app.groups[gi];
        std::vector<uint32_t>& ranges = groupRanges[gi];
        if (g.faceSpans.empty()) {
          groupDrawn[gi] = 1;
          return;
        }
        for (size_t k = 0; k + 2 < g.faceSpans.size(); k += 3) {
          if (!app.worldVis.FaceVisible(g.faceSpans[k])) continue;
          const uint32_t first = g.faceSpans[k + 1], cnt = g.faceSpans[k + 2];
          if (!ranges.empty() && ranges[ranges.size() - 2] + ranges.back() == first) ranges.back() += cnt;
          else ranges.insert(ranges.end(), {first, cnt});
        }
        groupDrawn[gi] = ranges.empty() ? 0 : 1;
      });
    }
    // false: none of the batch's faces is visible; else the ranges are set for its draw
    auto batchVisible = [&](const Group& g) -> bool {
      if (!worldCull || g.faceSpans.empty()) return true;
      if (!cullParallel) {
        visRanges.clear();
        for (size_t k = 0; k + 2 < g.faceSpans.size(); k += 3) {
          if (!app.worldVis.FaceVisible(g.faceSpans[k])) continue;
          const uint32_t first = g.faceSpans[k + 1], cnt = g.faceSpans[k + 2];
          if (!visRanges.empty() && visRanges[visRanges.size() - 2] + visRanges.back() == first) visRanges.back() += cnt;
          else visRanges.insert(visRanges.end(), {first, cnt});
        }
        if (visRanges.empty()) return false;
        if (!(visRanges.size() == 2 && visRanges[0] == 0 && visRanges[1] == g.indexCount))
          renderer->SetIndexRanges(visRanges.data(), visRanges.size() / 2);
        return true;
      }
      const size_t gi = (size_t)(&g - app.groups.data());
      if (!groupDrawn[gi]) return false;
      const std::vector<uint32_t>& ranges = groupRanges[gi];
      if (!(ranges.size() == 2 && ranges[0] == 0 && ranges[1] == g.indexCount))
        renderer->SetIndexRanges(ranges.data(), ranges.size() / 2);
      return true;
    };
    if (flashlightOn && player && !forMonitor)
      renderer->SetFlashlight(true, flashPos, flashDir, cvars.Float("r_flashlightfov"),
                              cvars.Float("r_flashlightfar"), cvars.Float("r_flashlightlinear"));
    vprof.Begin("world");
    // the opaque and alpha-tested materials first; the blended ones after
    // everything solid, back to front (Source's translucent renderables pass)
    std::vector<const Group*> blended, water;
    for (const Group& g : app.groups) {
      if (g.mesh == 0 || (g.staticProp && !drawProps)) continue;
      if (g.blendMode != 0) {
        blended.push_back(&g);
        continue;
      }
      if (g.wm.water) {  // after the solids: the water refracts what is drawn so far
        water.push_back(&g);
        continue;
      }
      if (skip("world") || !batchVisible(g)) continue;
      renderer->SetCullBackFaces(g.cull);
      renderer->SetLitBlend(0, 1.f, g.alphaRef);
      drawGroup(g, vproj, 0);
    }
    renderer->SetLitBlend(0);
    vprof.Begin("brush entities");
    // the brush entities (their models in Source's renderable lists): each at its
    // origin and angles, culled by its turned bounds; rendermode 1..9 blends the
    // whole model with renderamt (5: additive), 10 hides it
    if (app.ioWorld && !app.brushModels.empty() && !skip("brushes")) {
      // xsource_mcore: the CPU half of the brush-entity render lists (matrix,
      // rotated bounds, frustum test, blend and RTT-target lookup) is prepared
      // by the worker pool; the RHI calls stay on this thread, in entity order,
      // so the frame is bit-identical to the single-threaded path.
      struct BrushPrep {
        const xs::io::BrushEntity* be = nullptr;
        const std::vector<Group>* groups = nullptr;
        xs::Mat4 mvp;
        int rtCam = -1;
        int entBlend = 0;
        bool fading = false;
        float winBlend = 1.f;
        bool valid = false;
      };
      static std::vector<BrushPrep> prep;
      const size_t nEnt = app.ioWorld->Count();
      prep.assign(nEnt, BrushPrep{});
      const float fovFactorLocal = fovFactor;
      xs::threads::ParallelFor(nEnt, [&](size_t id) {
        BrushPrep& out = prep[id];
        const auto* be = dynamic_cast<const xs::io::BrushEntity*>(app.ioWorld->Get((int)id));
        if (!be || !be->Drawn()) return;
        const int mi = be->Model();
        if (mi <= 0 || (size_t)mi >= app.brushModels.size() || app.brushModels[(size_t)mi].groups.empty()) return;
        const float winBlend = cvars.Int("r_windowfade") != 0
                                   ? app.areaPortals.WindowBlend(mi, eyeP, fovFactorLocal) : 1.f;
        const xs::Vec3 o = be->Origin(), a = be->Angles();
        float r[3][3];
        xs::io::AngleMatrix(a, r);
        const xs::BspModel& bmod = app.world.models[(size_t)mi];
        xs::Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
        for (int c = 0; c < 8; c++) {
          const xs::Vec3 l((c & 1) ? bmod.maxs.x : bmod.mins.x, (c & 2) ? bmod.maxs.y : bmod.mins.y,
                           (c & 4) ? bmod.maxs.z : bmod.mins.z);
          const xs::Vec3 wpt(o.x + r[0][0] * l.x + r[0][1] * l.y + r[0][2] * l.z,
                             o.y + r[1][0] * l.x + r[1][1] * l.y + r[1][2] * l.z,
                             o.z + r[2][0] * l.x + r[2][1] * l.y + r[2][2] * l.z);
          lo = xs::Vec3(std::min(lo.x, wpt.x), std::min(lo.y, wpt.y), std::min(lo.z, wpt.z));
          hi = xs::Vec3(std::max(hi.x, wpt.x), std::max(hi.y, wpt.y), std::max(hi.z, wpt.z));
        }
        if (fr.BoxOutside(lo, hi)) return;
        xs::Mat4 model = xs::Mat4::Identity();
        for (int rr = 0; rr < 3; rr++)
          for (int cc = 0; cc < 3; cc++) model.m[cc * 4 + rr] = r[rr][cc];
        model.m[12] = o.x; model.m[13] = o.y; model.m[14] = o.z;
        out.mvp = vproj * model;
        out.be = be;
        out.groups = &app.brushModels[(size_t)mi].groups;
        const int rm = be->RenderMode();
        out.entBlend = rm != 0 && rm != 10 ? (rm == 5 ? 2 : 1) : 0;
        out.fading = winBlend < 0.999f;
        out.winBlend = winBlend;
        out.rtCam = -1;
        if (!forMonitor && be->ClassName() == "func_monitor") {
          const std::string target = be->Key("target");
          for (int ci = 0; ci < (int)app.rtCameras.size() && out.rtCam < 0; ci++)
            if (app.rtCameras[(size_t)ci].name == target) out.rtCam = ci;
        }
        out.valid = true;
      });
      for (const BrushPrep& out : prep) {
        if (!out.valid) continue;
        for (const Group& g : *out.groups) {
          const int mode = out.fading ? 1 : (out.entBlend ? out.entBlend : g.blendMode);
          const float alpha = out.fading ? out.winBlend
                                         : (out.entBlend ? out.be->RenderAlpha() : g.alpha);
          renderer->SetCullBackFaces(g.cull);
          renderer->SetLitBlend(mode, mode ? alpha : 1.f, g.alphaRef);
          drawGroup(g, out.mvp, 0, out.rtCam);
        }
      }
      renderer->SetLitBlend(0);
    }
    vprof.Begin("rtt shadows");
    // the props' shadows: r_shadowrendertotexture 1 the render-to-texture
    // ones (CClientShadowMgr), 0 the blobby decals/simpleshadow ones
    if (!forMonitor && cvars.Int("r_shadows") != 0 && cvars.Int("r_shadowrendertotexture") != 0 && !skip("rtt"))
      app.physProps.DrawRttShadows(renderer.get(), vproj, eyeP, cvars.Int("r_shadowmaxrendered"));
    vprof.Begin("props");
    if (!skip("props"))
      app.physProps.Draw(renderer.get(), vproj,
                         cvars.Int("r_shadows") != 0 && cvars.Int("r_shadowrendertotexture") == 0);
    // the NPC agents as character studio meshes: every frame poses the skeleton,
    // applies the scene actor's flex weights to the bind vertices and skins on
    // the CPU, then draws the model's meshes lit by the ambient cube at the feet
    if (!skip("npcs") && app.sourceMaterials && !npcAgents.empty()) {
      auto texture = [&](const std::string& n) { return app.GetSourceTexture(n); };
      const float npcDrawDist = cvars.Float("npc_draw_distance");
      for (xs::npc::Agent& a : npcAgents) {
        if (a.dead) continue;
        // off-screen / far NPCs cost a full CPU skin and upload; the world
        // frustum and a distance cull skip them before any model work
        if (npcDrawDist > 0.f && (a.feet - eyeP).Length() > npcDrawDist) continue;
        if (fr.BoxOutside(a.feet - xs::Vec3(32.f, 32.f, 0.f),
                          a.feet + xs::Vec3(32.f, 32.f, 96.f)))
          continue;
        if (a.model.empty()) a.model = xs::demo::NpcVisual::PreferredModel(a.name);
        if (!app.npcVisual.Ready(renderer.get(), app.sourceMaterials->Files(), a.model, texture)) {
          for (const char* fb : {"models/citizen_sheet.mdl", "models/combine_soldier.mdl",
                                 "models/alyx.mdl"}) {
            if (a.model == fb) continue;
            if (app.npcVisual.Ready(renderer.get(), app.sourceMaterials->Files(), fb, texture)) {
              a.model = fb;
              break;
            }
          }
        }
        xs::Vec3 cube[6];
        const bool haveCube =
            xs::AmbientCubeAt(app.world, a.feet + xs::Vec3(0.f, 0.f, 48.f), cube);
        app.npcVisual.Draw(renderer.get(), a.model, a.feet, a.bodyYaw, a.flex, a.gesture,
                           a.sequence, tNow, vproj, cube, haveCube);
        if (std::getenv("XS_WPNDIAG") && !a.flex.empty()) {
          static std::string lastKey;
          std::string key = a.name + a.expression + a.gesture;
          if (key != lastKey) {
            lastKey = key;
            std::printf("[npc] draw %s model=%s gesture=%s expression=%s flex=%zu\n", a.name.c_str(),
                        a.model.c_str(), a.gesture.c_str(), a.expression.c_str(), a.flex.size());
          }
        }
      }
    }
    vprof.Begin("translucent");
    {
      // Water surfaces use the frame captured after opaque geometry and before
      // translucent objects. Like Source's translucent pass they depth-test but
      // do not write depth, so submerged props remain visible and overlapping
      // water faces do not occlude one another with stale depth.
      if (!water.empty() && !skip("water")) {
        // the feed view has no frame behind yet (nothing of the main view is in)
        const uint32_t refr = xs::build::kLegacy || forMonitor ? 0u : renderer->GrabFrameTexture();
        renderer->SetLitBlend(1, 0.92f, 0.f);
        for (const Group* g : water) {
          if (!batchVisible(*g)) continue;
          renderer->SetCullBackFaces(g->cull);
          drawGroup(*g, vproj, refr);
        }
        renderer->SetLitBlend(0);
      }
      std::sort(blended.begin(), blended.end(), [&](const Group* a, const Group* b) {
        const xs::Vec3 da = a->centre - eyeP, db = b->centre - eyeP;
        return da.Dot(da) > db.Dot(db);  // no sqrt in the sort comparator
      });
      for (const Group* g : blended) {
        if (skip("blend") || !batchVisible(*g)) continue;
        renderer->SetLitBlend(g->blendMode, g->alpha, g->alphaRef);
        drawGroup(*g, vproj, 0);
      }
      renderer->SetLitBlend(0);
    }
    vprof.Begin("effects");
    {
      xs::Vec3 cr = vfwd.Cross(xs::Vec3(0, 0, 1));
      cr = cr * (1.f / std::max(1e-5f, cr.Length()));
      if (!skip("effects")) app.effects.Draw(renderer.get(), vproj, cr, cr.Cross(vfwd), false);
    }
    };
    // The render target cameras' feeds (_rt_camera): every point_camera draws
    // the scene once a frame into its square RT (Source's CMonitorScreen view);
    // the monitor screens sample it as their base texture. The feeds run
    // before the flashlight pass, a frame's first pass like Source's.
    vprof.Begin("camera feeds");
    if (!app.rtCameras.empty() && !skip("cameras")) {
      renderer->SetFlashlight(false, nullptr, nullptr, 0.f, 0.f, 0.f);
      for (DemoApp::RtCameraView& c : app.rtCameras) {
        const int feedRes = std::clamp(c.resolution, 32, 512);
        const float feedEye[3] = {c.pos.x, c.pos.y, c.pos.z};
        const xs::Mat4 vpC = xs::Mat4::Perspective(c.fov, 1.f, 4.f, 65536.f) *
                             xs::Mat4::LookAt(c.pos, c.pos + c.fwd, c.up);
        if (!renderer->BeginCameraRender(feedRes, feedRes)) continue;
        drawView(vpC, feedEye, c.fwd, c.up, true);
        c.tex = renderer->EndCameraRender();
      }
    }
    vprof.Begin("flashlight shadow");
    // the flashlight (CFlashlightEffect::UpdateLight): from the eye moved
    // r_flashlightoffsety (-20) along the view's up when nothing is in the way,
    // aimed at the point r_flashlightfar ahead of the eye; then its shadow map
    // (r_flashlightdepthres), drawn before anything else of the frame
    if (flashlightOn && player) {
      const xs::Vec3 eyeV(camPos[0], camPos[1], camPos[2]);
      const xs::Vec3 viewUp = right.Cross(fwd);
      xs::Vec3 org = eyeV + viewUp * cvars.Float("r_flashlightoffsety");
      if (xs::collision::TraceBoxBrushes(app.world, xs::Vec3(-4, -4, -4), xs::Vec3(4, 4, 4), eyeV, org).hit)
        org = eyeV;
      xs::Vec3 dir = eyeV + fwd * cvars.Float("r_flashlightfar") - org;
      dir = dir * (1.f / std::max(dir.Length(), 1e-4f));
      flashPos[0] = org.x; flashPos[1] = org.y; flashPos[2] = org.z;
      flashDir[0] = dir.x; flashDir[1] = dir.y; flashDir[2] = dir.z;
      renderer->SetFlashlight(true, flashPos, flashDir, cvars.Float("r_flashlightfov"),
                              cvars.Float("r_flashlightfar"), cvars.Float("r_flashlightlinear"));
      const int res = cvars.Int("r_flashlightdepthres");
      if (cvars.Int("r_flashlightdepthtexture") != 0 && res >= 64) {
        const xs::Vec3 up = std::fabs(dir.z) < 0.99f ? xs::Vec3(0, 0, 1) : xs::Vec3(1, 0, 0);
        const xs::Mat4 lightVP =
            xs::Mat4::Perspective(cvars.Float("r_flashlightfov"), 1.f, cvars.Float("r_flashlightnear"),
                                  cvars.Float("r_flashlightfar")) *
            xs::Mat4::LookAt(org, org + dir, up);
        if (renderer->BeginShadowPass(res, lightVP)) {
          // The flashlight pass used to submit every group of a large map,
          // even those outside the light cone; cull the world/static groups
          // against the light frustum (props do it per part in Draw).
          const xs::vis::Frustum lightFrustum = xs::vis::FrustumFromViewProj(lightVP);
          for (const Group& g : app.groups) {
            if (!g.mesh || (g.staticProp && !cvDrawProps)) continue;
            if (g.bbMin.x <= g.bbMax.x && lightFrustum.BoxOutside(g.bbMin, g.bbMax)) continue;
            drawGroup(g, lightVP, 0);
          }
          app.physProps.Draw(renderer.get(), lightVP);
          renderer->EndShadowPass();
        }
      }
    }
    drawView(vp, camPos, viewFwd, viewUp, false);
    vprof.Begin("viewmodel");
    // the first-person weapon: in front of the eye, below it, lowered while
    // switching; the depth buffer is cleared before it (it never clips the wall)
    // the first-person weapon (CBaseViewModel::CalcViewModelView): the view model's
    // origin is the eye and its angles the view's, moved by the HL2 bob and the lag
    // behind a turn; its own animations pose the arms. No weapon, no model.
    if (player && app.sourceMaterials && !flyMode && !thirdPerson && !dead && !menuOpen && weapons.Current() &&
        !(useCarry && tNow >= carryHideAt)) {
      const xs::demo::WeaponDef* held = weapons.Current();
      const std::string vmPath = held->viewModel;
      auto tex = [&](const std::string& n) { return app.GetSourceTexture(n); };
      const bool noViewModel = std::getenv("XS_NOVM") != nullptr;  // headless weapon tests
      if (!noViewModel && !vmPath.empty() &&
          viewModel.Ready(renderer.get(), app.sourceMaterials->Files(), vmPath, tex)) {
        float vel[3];
        player->Velocity(vel);
        const float speed2D = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1]);
        const xs::Vec3 r0 = fwd.Cross(xs::Vec3(0, 0, 1)) * (1.f / std::max(1e-5f, fwd.Cross(xs::Vec3(0, 0, 1)).Length()));
        const xs::Vec3 u0 = r0.Cross(fwd);
        static xs::demo::ViewModelMotion motion;
        const auto mo = motion.Compute(simDt, speed2D, fwd, r0, u0, pitch);
        // the model's axes from the view angles plus the bob's
        const float d2r = 3.14159265f / 180.f;
        const float vy = (yaw + mo.yaw) * d2r, vpch = std::clamp(pitch + mo.pitch, -89.f, 89.f) * d2r, vr = mo.roll * d2r;
        const xs::Vec3 f(std::cos(vy) * std::cos(vpch), std::sin(vy) * std::cos(vpch), std::sin(vpch));
        xs::Vec3 rr = f.Cross(xs::Vec3(0, 0, 1));
        rr = rr * (1.f / std::max(1e-5f, rr.Length()));
        const xs::Vec3 uu = rr.Cross(f);
        const xs::Vec3 rightV = rr * std::cos(vr) + uu * std::sin(vr);
        const xs::Vec3 upV = uu * std::cos(vr) - rr * std::sin(vr);
        const xs::Vec3 leftV = rightV * -1.f;
        xs::Vec3 eyeV = xs::Vec3(camPos[0], camPos[1], camPos[2]) + mo.offset;
        // a model without draw / holster animations sinks while it switches
        if (!viewModel.Has(vmPath, "ACT_VM_DRAW")) eyeV = eyeV - upV * (12.f * weapons.Lowered());
        xs::Vec3 cube[6];
        const bool haveCube = xs::AmbientCubeAt(app.world, xs::Vec3(camPos[0], camPos[1], camPos[2]), cube);
        // a model made for the other hand is mirrored along its left axis
        const bool mirror = held->builtRightHanded != (cvars.Int("cl_righthand") != 0);
        viewModel.Upload(renderer.get(), vmPath, tNow, eyeV, f, leftV, upV, cube, haveCube, mirror);
        // the view model's own field of view (viewmodel_fov, 4:3 horizontal like fov_desired)
        float vmfov = 2.f * std::atan(std::tan(cvars.Float("viewmodel_fov") * 0.5f * 3.14159265f / 180.f) *
                                      0.75f) * 180.f / 3.14159265f;
        // the view model follows the scope zoom proportionally
        if (baseFov > 1.f) vmfov *= zoomFovCur / baseFov;
        const xs::Mat4 vpVM = xs::Mat4::Perspective(vmfov, (float)winW / (float)winH, 1.f, 4096.f) * view;
        if (!skip("vm")) viewModel.Draw(renderer.get(), vmPath, vpVM);
        // the muzzle flash at the view model's muzzle, in its own layer
        xs::Vec3 mz;
        if (pendingMuzzle && viewModel.Muzzle(mz)) app.effects.MuzzleFlash(mz, held->cls == "weapon_shotgun" ? 1.6f : 1.f);
        pendingMuzzle = false;
        app.effects.Draw(renderer.get(), vpVM, rightV, upV, true);
        if (physgunBeamOn) {
          // drawn after the view model's depth clear, with the world camera;
          // starting a little towards the eye puts it over the gun's surface
          const xs::Vec3 from = physgunBeamFrom - f * 2.f;
          app.effects.DrawBeamNow(renderer.get(), vp, r0, u0, from, physgunBeamTo,
                                  {0.25f, 0.78f, 1.0f}, 6.5f);
          app.effects.DrawBeamNow(renderer.get(), vp, r0, u0, from, physgunBeamTo,
                                  {0.85f, 0.98f, 1.0f}, 2.0f);
        }
      }
    }
    vprof.Begin("post (bloom+meter)");
    // the post process of the 3D view (DoEnginePostProcessing): the bloom
    // (GetBloomAmount: on with mat_hdr_level >= 1 on a map lit for HDR, the
    // map's or the cvar's scale reached at mat_bloomamount_rate per frame, x0.3
    // without HDR) and the exposure meter of the HDR view; then the exposure
    // control of DoPreBloomTonemapping on the latest meter reading
    if (!xs::build::kLegacy && app.world.faces.size() > 0) {
      const bool fullbright = cvars.Int("mat_fullbright") == 1;
      bool bloomOn = hdrLevel >= 1 && mapHdr;
      if (cvars.Int("mat_force_bloom")) bloomOn = true;
      if (cvars.Int("mat_disable_bloom") || fullbright) bloomOn = false;
      float bloomScale = 0.f;
      if (bloomOn)
        bloomScale = bloomAmount.Update(tonemapOverride.useBloom ? tonemapOverride.bloom : cvars.Float("mat_bloomscale"),
                                        cvars.Float("mat_bloomamount_rate"));
      if (!hdrOn) bloomScale *= cvars.Float("mat_non_hdr_bloom_scalefactor");
      bloomScale *= cvars.Float("mat_bloom_scalefactor_scalar");
      const bool meter = hdrOn && cvars.Int("mat_dynamic_tonemapping") != 0;
      if ((bloomScale > 0.f || meter || taaOn) && !skip("post")) {
        xs::rhi::IRenderer::PostParams pp;
        pp.bloom = bloomScale > 0.f;
        pp.bloomAmount = bloomScale;
        pp.bloomTint[0] = cvars.Float("r_bloomtintr");
        pp.bloomTint[1] = cvars.Float("r_bloomtintg");
        pp.bloomTint[2] = cvars.Float("r_bloomtintb");
        pp.bloomTint[3] = cvars.Float("r_bloomtintexponent");
        pp.meter = meter;
        if (taaOn) {
          pp.taa.enabled = true;
          pp.taa.invViewProj = xs::Invert(vp);
          pp.taa.prevViewProj = taaPrevVP;
          pp.taa.jitter[0] = taaJitterX;
          pp.taa.jitter[1] = taaJitterY;
          pp.taa.prevJitter[0] = taaPrevJitter[0];
          pp.taa.prevJitter[1] = taaPrevJitter[1];
          pp.taa.blend = cvars.Float("r_taa_blend");
          pp.taa.clampScale = cvars.Float("r_taa_clamp");
          pp.taa.reset = taaReset || !taaHavePrev;
        }
        renderer->PostProcess(pp);
      }
      if (taaOn) {
        taaPrevVP = vpUnjittered;
        taaPrevJitter[0] = taaJitterX;
        taaPrevJitter[1] = taaJitterY;
        taaFrame++;
        taaHavePrev = true;
        taaReset = false;
      }
      if (hdrOn) {
        float expMin = 0.5f, expMax = 2.f;
        xs::demo::ExposureRange(tonemapOverride, cvars.Float("mat_autoexposure_min"),
                                cvars.Float("mat_autoexposure_max"), cvars.Int("mat_hdr_uncapexposure") != 0, expMin,
                                expMax);
        const float forced = fullbright ? 1.f : cvars.Float("mat_force_tonemap_scale");
        if (forced > 0.f) {
          toneMapper.Force(forced);
          cvars.SetClamped("mat_hdr_tonemapscale", forced);
        } else if (meter) {
          static std::vector<uint8_t> lum;
          int lw = 0, lh = 0;
          if (renderer->ReadLumaMeter(lum, lw, lh)) toneMapper.Measure(lum.data(), lw, lh, toneSet);
          const float target = toneMapper.TargetScalar(toneSet, toneMapper.Current());
          const float clamped = std::max(0.001f, std::max(expMin, std::min(expMax, target)));
          toneMapper.PushTarget(clamped, expMin, expMax);
          cvars.SetClamped("mat_hdr_tonemapscale", toneMapper.Goal());
          if (cvars.Int("mat_debug_autoexposure")) {
            static double lastPrint = 0.0;
            if (tNow - lastPrint > 0.25) {
              lastPrint = tNow;
              std::printf("[hdr] %.2f%% of pixels above %d%% target @ %.2f%%  Target Scalar = %.2f  Min/Max( %.2f, %.2f )"
                          "  Final Scalar: %.2f  Actual: %.2f  bloom %.2f\n",
                          toneSet.percentBrightPixels, (int)toneSet.percentTarget,
                          toneMapper.LocationOfPercentBrightPixels(toneSet.percentBrightPixels, toneSet.percentTarget) *
                              100.f,
                          toneMapper.TargetScalar(toneSet, toneMapper.Current(), true), expMin, expMax,
                          toneMapper.Goal(), toneMapper.Current(), bloomScale);
            }
          }
        }
      }
    }
    renderer->SetToneMapScale(1.f);  // the UI is not tone mapped
    renderer->SetCullBackFaces(false);  // the sky cube, menus and UI draw both sides
    renderer->SetFlashlight(false, nullptr, nullptr, 0.f, 0.f, 0.f);
    vprof.Begin("game logic");
    // level change: the walking player touching a changelevel trigger (Source
    // CChangeLevel::TouchChangeLevel / ChangeLevelNow), or a `map` command
    if (pendingMap.empty() && !changelevels.empty() && !menuOpen && player) {
      float feet[3];
      player->Feet(feet);
      const xs::Vec3 at(feet[0], feet[1], feet[2]);
      const xs::Vec3 hullMin(-16.f, -16.f, 0.f);
      const xs::Vec3 hullMax(16.f, 16.f, player->IsDucked() ? 36.f : 72.f);
      auto touches = [&](int model) {
        return xs::BoxTouchesModel(app.world, model, at - app.world.modelOffset[(size_t)model],
                                   hullMin, hullMax);
      };
      for (Changelevel& c : changelevels) {
        if (c.touched || (c.spawnflags & kChangelevelNoTouch)) continue;
        if ((c.spawnflags & kChangelevelChapter) && !arrivedByTransition) continue;  // a wall
        if (!touches(c.model)) continue;
        if (flyMode) {  // noclip: Source only reports the transition
          static std::string reported;
          const std::string what = "In level transition: " + c.target + " " + c.landmark;
          if (reported != what) console.Print(what);
          reported = what;
          continue;
        }
        // trigger_transition volumes named after the landmark screen the player
        bool anyVolume = false, inVolume = false;
        for (const auto& [name, model] : transitionVolumes) {
          if (name != c.landmark) continue;
          anyVolume = true;
          if (touches(model)) inVolume = true;
        }
        if (anyVolume && !inVolume) continue;  // TRANSITION_VOLUME_SCREENED_OUT
        float lmOrigin[3];
        if (c.landmark.empty() || !findEntityOrigin("info_landmark", c.landmark, lmOrigin))
          continue;  // Source: no landmark, no change
        c.touched = true;
        pendingMap = c.target;
        for (int k = 0; k < 3; k++) pendingOffset[k] = feet[k] - lmOrigin[k];
        player->Velocity(pendingVelocity);
        pendingLandmark = c.landmark;
        break;
      }
    }
    if (!pendingMap.empty()) {
      const std::string next = pendingMap;
      pendingMap.clear();
      const bool wasMenuOpen = menuOpen;
      const bool loaded = changeLevel(next);
      if (loaded && wasMenuOpen) {
        menuOpen = false;
        menuInGame = true;
        consoleOpenedUI = false;
        xs::platform::SetMouseCapture(true);
      }
      pendingLandmark.clear();
      pendingOffset[0] = pendingOffset[1] = pendingOffset[2] = 0.f;
    }

    // a GameUI dialog (Quit, Options, ...) takes the screen: the developer
    // console steps aside, it was drawn over the dialog and hid it
    if (console.open && menuOpen && topDialog()) console.open = false;
    vprof.Begin("ui");
    uiCanvas.Clear();
    // env_fade: Source's UTIL_ScreenFade full-screen colour quad, drawn under
    // the HUD. FFADE_OUT fades clear->colour; FFADE_IN starts at the colour and
    // fades to clear after the hold time; STAYOUT keeps the faded state.
    if (!menuOpen && player && screenFade.active) {
      const xs::io::ScreenFadeParams& p = screenFade.p;
      const double age = ioClock - screenFade.start;
      const double dur = std::max(0.f, p.duration);
      const double hold = std::max(0.f, p.holdtime);
      const float full = (float)p.a / 255.f;
      float a = 0.f;
      bool done = false;
      if (p.fadeIn) {
        if (age < hold) a = full;
        else if (age < hold + dur) a = full * (1.f - (float)((age - hold) / std::max(1e-6, dur)));
        else { a = 0.f; done = true; }
      } else {
        if (age < dur) a = full * (float)(age / std::max(1e-6, dur));
        else a = full;
        if (!p.stayOut && age >= dur + hold) done = true;
      }
      if (done) screenFade.active = false;
      if (a > 0.001f)
        uiCanvas.Rect(0.f, 0.f, (float)winW, (float)winH,
                      {p.r / 255.f, p.g / 255.f, p.b / 255.f, a});
    }
    // HL2's water immersion: a blue-green screen tint grows with the water
    // level (feet/waist/eyes); the HUD stays above it.
    if (!menuOpen && player && player->InWater()) {
      const int wl = (int)player->GetWaterLevel();
      const float a = wl <= 1 ? 0.08f : wl == 2 ? 0.18f : 0.32f;
      uiCanvas.Rect(0.f, 0.f, (float)winW, (float)winH, {0.04f, 0.24f, 0.32f, a});
    }
    if (menuOpen) {
      const float W = (float)winW, H = (float)winH;
      const float s = H / 480.f;  // the scheme's proportional unit
      // CBasePanel::PaintBackground: the UI background picture only when no
      // level runs (the background map draws itself), then the backdrop fill:
      // MainMenu.Backdrop, faded in over Frame.TransitionEffectTime while in a
      // level or with a dialog up, out over 2 s
      const bool inLevel = menuInGame && !inBackgroundLevel;
      if (!inLevel && !inBackgroundLevel) {
        if (backdrop.Loaded()) {
          const float sc = std::max(W / backdrop.Width(), H / backdrop.Height());
          const float bw = backdrop.Width() * sc, bh = backdrop.Height() * sc;
          renderer->ClearDepth();
          backdrop.Draw(winW, winH, (W - bw) * 0.5f, (H - bh) * 0.5f, bw, bh);
        } else {
          uiCanvas.Rect(0.f, 0.f, W, H, {0.f, 0.f, 0.f, 1.f});
        }
      }
      {
        const bool dialogs = optionsDlg.open || newGameDlg.open || quitDlg.open ||
                             changeGameDlg.open || languageDlg.open || advDlg.open ||
                             gammaDlg.open || keyAdvDlg.open || console.open;
        const xs::ui::Color bd = uiTheme.Get("MainMenu.Backdrop", {0.f, 0.f, 0.f, 156.f / 255.f});
        const float target = (dialogs || inLevel) ? bd.a * 255.f : 0.f;
        const float fadeIn = 0.3f, fadeOut = 2.f;
        const float step = (target > backdropAlpha ? bd.a * 255.f / fadeIn : bd.a * 255.f / fadeOut) * dt;
        backdropAlpha = target > backdropAlpha ? std::min(target, backdropAlpha + step)
                                               : std::max(target, backdropAlpha - step);
        if (backdropAlpha > 0.f) uiCanvas.Rect(0.f, 0.f, W, H, {bd.r, bd.g, bd.b, backdropAlpha / 255.f});
      }
      const bool hasHeader = menuPage != MenuPage::Main;
      xs::ui::MenuLayout lay =
          xs::ui::MenuLayout::Make(W, H, menuText.LineHeight(), hasHeader);
      // CBasePanel::PerformLayout: the menu at Main.Menu.X/Y, raised when it
      // would run into Main.BottomBorder; the titles move by the same amount
      lay.left = clientNum("Main.Menu.X", 76.f) * s;
      const float menuY = clientNum("Main.Menu.Y", 240.f) * s;
      const int nItems = (int)menuItems().size();
      float idealY = menuY;
      const float menuTall = lay.rowH * (float)nItems;
      const float inset = clientNum("Main.BottomBorder", 32.f) * s;
      if (idealY + menuTall + inset > H) idealY = H - menuTall - inset;
      lay.top = idealY + (hasHeader ? lay.rowH : 0.f);
      const float yDiff = idealY - menuY;
      // the game's title lines (ClientTitleFont at Main.Title1/2, their colours)
      if (titleText.PixelSize() > 0) {
        const xs::ui::Color t1 = {1.f, 1.f, 1.f, 1.f};
        if (!gameTitle1.empty())
          uiCanvas.Text(xs::demo::fonts::Title, gameTitle1, clientNum("Main.Title1.X", 76.f) * s,
                        clientNum("Main.Title1.Y", 145.f) * s + yDiff, t1);
        if (!gameTitle2.empty())
          uiCanvas.Text(xs::demo::fonts::Title, gameTitle2, clientNum("Main.Title2.X", 291.f) * s,
                        clientNum("Main.Title2.Y", 207.f) * s + yDiff, {1.f, 1.f, 1.f, 200.f / 255.f});
      }
      // the menu items: MenuLarge in MainMenu.TextColor; the armed one (under
      // the mouse or the keyboard) in MainMenu.ArmedTextColor, pressed in
      // MainMenu.DepressedTextColor; no marker, no hint line
      {
        const xs::ui::Color normal = uiTheme.Get("MainMenu.TextColor", {1.f, 1.f, 1.f, 1.f});
        const xs::ui::Color armed = uiTheme.Get("MainMenu.ArmedTextColor", {200 / 255.f, 200 / 255.f, 200 / 255.f, 1.f});
        const xs::ui::Color pressed = uiTheme.Get("MainMenu.DepressedTextColor", {192 / 255.f, 186 / 255.f, 80 / 255.f, 1.f});
        const std::vector<std::string> items = menuItems();
        const int first = lay.FirstRow((int)items.size(), menuSel);
        const bool anyDialog = optionsDlg.open || newGameDlg.open || quitDlg.open ||
                               changeGameDlg.open || languageDlg.open || advDlg.open ||
                               gammaDlg.open || keyAdvDlg.open;
        for (int i2 = std::max(first, 0); i2 < (int)items.size() && i2 < first + lay.maxRows; i2++) {
          const bool isArmed = i2 == menuSel && menuArmed && !anyDialog;
          uiCanvas.Text(xs::demo::fonts::Menu, items[(size_t)i2], lay.left, lay.RowY(first, i2),
                        isArmed ? (menuMouseDown ? pressed : armed) : normal);
        }
      }
      // the GameUI dialogs over the menu, bottom to top
      const std::string okT = uiLoc.Find("#GameUI_OK"), cancelT = uiLoc.Find("#GameUI_Cancel"),
                        applyT = uiLoc.Find("#GameUI_Apply");
      const float uiLine = text.LineHeight();
      vg::PaintDialog(uiCanvas, optionsDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf,
                      okT, cancelT, applyT, !advDlg.open);
      vg::PaintDialog(uiCanvas, advDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf, okT,
                      cancelT, applyT);
      vg::PaintDialog(uiCanvas, gammaDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf, okT,
                      cancelT, applyT);
      vg::PaintDialog(uiCanvas, keyAdvDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf, okT,
                      cancelT, applyT);
      if (newGameDlg.open) {
        // the scroll buttons show only where there is something to scroll to
        if (vg::Control* p = vg::FindControl(newGameDlg.frame, "Prev")) p->visible = newGameSel > 0;
        if (vg::Control* n = vg::FindControl(newGameDlg.frame, "Next")) n->visible = newGameSel < chapterCount() - 1;
        vg::PaintDialog(uiCanvas, newGameDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body,
                        keyOf, okT, cancelT, applyT);
        // CGameChapterPanel: "CHAPTER n", its title, the picture frame; the
        // selected one in NewGame.SelectionColor
        const xs::ui::Color sel = uiTheme.Get("NewGame.SelectionColor", {1.f, 0.61f, 0.f, 1.f});
        const xs::ui::Color txt = uiTheme.Get("NewGame.TextColor", {1, 1, 1, 1});
        const xs::ui::Color fill = uiTheme.Get("NewGame.FillColor", {0, 0, 0, 1});
        for (int slot = 0; slot < 3; slot++) {
          const int idx = newGameFirst + slot;
          if (idx >= chapterCount()) break;
          float r[4];
          chapterPanel(slot, r);
          const bool isSel = idx == newGameSel;
          const std::string num = chapters.empty() ? std::to_string(idx + 1) : chapters[(size_t)idx].name;
          std::string title = chapters.empty() ? upper(chapterMaps[(size_t)idx]) : chapters[(size_t)idx].label;
          const std::string tok = "#" + (gameDir.empty() ? std::string("hl2")
                                                         : std::filesystem::path(gameDir).filename().string()) +
                                  "_Chapter" + num + "_Title";
          if (uiLoc.Has(tok.substr(1))) title = uiLoc.Find(tok);
          uiCanvas.Text(xs::demo::fonts::Body, uiLoc.Find("#GameUI_Chapter") + " " + num, r[0], r[1] + 4.f,
                        isSel ? sel : txt);
          uiCanvas.Text(xs::demo::fonts::Body, title, r[0], r[1] + 20.f, isSel ? sel : txt);
          uiCanvas.Rect(r[0], r[1] + 40.f, 168.f, 106.f, isSel ? sel : xs::ui::Color{0.3f, 0.3f, 0.3f, 1.f},
                        xs::demo::fonts::Body);
          uiCanvas.Rect(r[0] + 10.f, r[1] + 50.f, 152.f, 86.f, fill, xs::demo::fonts::Body);
          // the chapter's picture: the image named like its config (vgui/chapters/chapterN)
          {
            const std::string key = "vgui/chapters/chapter" + num;
            auto it = chapterPics.find(key);
            if (it == chapterPics.end()) {
              auto art = std::make_unique<xs::demo::MenuArt>();
              art->Load(renderer.get(), menuMaterials, {key}, 1.f);
              it = chapterPics.emplace(key, std::move(art)).first;
            }
            xs::demo::MenuArt* art = it->second.get();
            if (art->Loaded())
              uiCanvas.Image([art](int sw, int sh, float x, float y, float w, float h) {
                               art->Draw(sw, sh, x, y, w, h, std::min(1.f, w / art->Width()),
                                         std::min(1.f, h / art->Height()));
                             },
                             r[0] + 10.f, r[1] + 50.f, 152.f, 86.f);
          }
        }
      }
      vg::PaintDialog(uiCanvas, languageDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf,
                      okT, cancelT, applyT);
      vg::PaintDialog(uiCanvas, changeGameDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf,
                      okT, cancelT, applyT);
      vg::PaintDialog(uiCanvas, quitDlg, uiTheme, uiMeasure, uiLine, xs::demo::fonts::Body, keyOf, okT,
                      cancelT, applyT);
    }    // menuOpen
    // HUD: frames per second and the movement mode, top-left
    ++fpsFrames;
    if (tNow - fpsTime >= 0.5) {
      fpsShown = fpsFrames / (tNow - fpsTime);
      fpsFrames = 0;
      fpsTime = tNow;
      // headless perf hook: XS_FPSLOG prints the measured rate every 0.5 s
      if (std::getenv("XS_FPSLOG")) std::printf("[fps] %.1f\n", fpsShown);
    }
    if (text.PixelSize() > 0 && text.LineHeight() > 0) {
      // cl_showfps (CFPSPanel, сверено, код свой): DefaultFixedOutline at
      // x = width - 300, y = 2, "%3i fps on <map>" (2: the smoothed rate with
      // the low/high and the frame ms), coloured by GetFPSColor's DX9.5
      // thresholds: >= 60 green, >= 50 yellow, else red
      if (showFps()) {
        const double rft = tNow - fpsLastReal;
        if (rft > 0.0) {
          const float nf = (float)(1.0 / rft);
          if (fpsAvg < 0.f) { fpsAvg = nf; fpsHigh = fpsLow = (int)nf; }
          else fpsAvg = fpsAvg * 0.9f + nf * 0.1f;
          fpsLow = std::min(fpsLow, (int)nf);
          fpsHigh = std::max(fpsHigh, (int)nf);
          const int mode = cvars.Int("cl_showfps");
          const int nFps = mode == 2 ? (int)fpsAvg : (int)nf;
          const std::string lvl = std::filesystem::path(mapPath).stem().string();
          char hud[200];
          if (mode == 2)
            std::snprintf(hud, sizeof hud, "%3i fps (%3i, %3i) %.1f ms on %s", nFps, fpsLow, fpsHigh,
                          rft * 1000.0, lvl.c_str());
          else
            std::snprintf(hud, sizeof hud, "%3i fps on %s", nFps, lvl.c_str());
          const xs::ui::Color fc = nFps >= 60 ? xs::ui::Color{0.f, 1.f, 0.f}
                                   : nFps >= 50 ? xs::ui::Color{1.f, 1.f, 0.f}
                                                : xs::ui::Color{1.f, 0.f, 0.f};
          uiCanvas.Text(xs::demo::fonts::Fps, hud, (float)winW - 300.f, 2.f, fc);
        }
      } else {
        fpsAvg = -1.f;
      }
      fpsLastReal = tNow;
      // the console's top-right lines (CConPanel::PaintBackground): white
      // DefaultSmallDropShadow, right-aligned 2 px from the edge; the engine name
      // and its build number (the protocol version "24" stays hidden, as the
      // owner asked) and, with a map running, "Map '<name>'" one font height + 1
      // below. The same build number is printed by the "version" command.
      if (console.open) {
        const float tall = uiHosts[xs::demo::fonts::ConInfo]->LineHeight();
#ifndef XS_BUILD_NUMBER
#define XS_BUILD_NUMBER 0
#endif
        char vb[64];
        std::snprintf(vb, sizeof vb, "XSource Engine, build %04d", XS_BUILD_NUMBER);
        const char* ver = vb;
        uiCanvas.Text(xs::demo::fonts::ConInfo, ver,
                      (float)winW - uiMetrics.W(xs::demo::fonts::ConInfo, ver) - 2.f, 0.f, {1.f, 1.f, 1.f});
        const std::string m = "Map '" + std::filesystem::path(mapPath).stem().string() + "'";
        uiCanvas.Text(xs::demo::fonts::ConInfo, m,
                      (float)winW - uiMetrics.W(xs::demo::fonts::ConInfo, m) - 2.f, tall + 1.f, {1.f, 1.f, 1.f});
      }
      // cl_showpos: the player's position, angles and speed on the top middle
      if (cvars.Int("cl_showpos") != 0) {
        char s1[160], s2[160];
        float vx = 0, vy = 0, vz = 0;
        if (player && !flyMode) {
          float feet[3], vel[3];
          player->Feet(feet);
          player->Velocity(vel);
          vx = vel[0]; vy = vel[1]; vz = vel[2];
          std::snprintf(s1, sizeof s1, "pos: %.2f, %.2f, %.2f (feet)", feet[0], feet[1], feet[2]);
        } else {
          vx = camVel[0]; vy = camVel[1]; vz = camVel[2];
          std::snprintf(s1, sizeof s1, "pos: %.2f, %.2f, %.2f (eye)", camPos[0], camPos[1], camPos[2]);
        }
        if (cvars.Int("cl_showpos") >= 2)
          std::snprintf(s2, sizeof s2, "ang: %.2f, %.2f, 0.00  vel: %.2f, %.2f, %.2f",
                        pitch, yaw, vx, vy, vz);
        else
          std::snprintf(s2, sizeof s2, "ang: %.2f, %.2f, 0.00", pitch, yaw);
        const float cx = (float)winW * 0.5f - 130.f;
        const xs::ui::Color showpos = {0.9f, 0.9f, 0.95f};
        uiCanvas.Text(xs::demo::fonts::Body, s1, cx, 6.f, showpos);
        uiCanvas.Text(xs::demo::fonts::Body, s2, cx, 6.f + text.LineHeight(), showpos);
      }
      // the in-game HUD panels, laid out by the game's own
      // scripts/HudLayout.res (positions, sizes, scheme colors)
      // the HUD stays in noclip too (Source draws it for any movetype)
      // HIDEHUD_NEEDSUIT: without the HEV suit HL2 draws no HUD panels
      if (player && hasSuit && !menuOpen && !console.open) {
        // the HUD text color is the scheme's FgColor ("255 220 0 100" → amber)
        xs::ui::Color fg = {0.87f, 0.82f, 0.f};
        if (auto it = hudScheme.colors.find("fgcolor"); it != hudScheme.colors.end()) {
          const uint32_t c = it->second;
          fg = {(float)(c & 0xff) / 255.f, (float)((c >> 8) & 0xff) / 255.f,
                (float)((c >> 16) & 0xff) / 255.f, (float)((c >> 24) & 0xff) / 255.f};
        }
        // the values this frame: the demo player's numbers (the ammo panel
        // stays digitless until the demo carries a weapon); the digits' blur
        // flash lights the glow face right after the health has changed
        xs::demo::HudState hud;
        hud.ammo = weapons.HudClip();
        hud.ammoReserve = weapons.HudReserve();
        hud.health = health;
        hud.dead = dead;
        hud.suit = 0;
        hud.auxPower = auxPower;
        hud.sprinting = player->IsSprinting();
        hud.flashlight = flashlightOn;
        // the animation script for this window size: the panels' own values
        // first (layout bounds, scheme colours), then the start-up events of
        // the game's panels (the empty battery hides the SUIT panel)
        if (!hudAnimText.empty() && (hudAnimW != winW || hudAnimH != winH)) {
          hudAnimW = winW;
          hudAnimH = winH;
          auto colorOf = [&](const std::string& name, xs::ui::AnimValue& out) {
            auto it = hudScheme.colors.find(xs::kv::ToLower(name));
            if (it == hudScheme.colors.end()) return false;
            const uint32_t c = it->second;
            out = {(float)(c & 0xff), (float)((c >> 8) & 0xff), (float)((c >> 16) & 0xff),
                   (float)((c >> 24) & 0xff)};
            return true;
          };
          hudAnim = xs::ui::HudAnimationController{};
          std::string aerr;
          if (!hudAnim.Parse(hudAnimText, winW, winH, colorOf, nullptr, &aerr))
            std::printf("[demo] HudAnimations.txt: %s\n", aerr.c_str());
          xs::ui::AnimValue bg{0, 0, 0, 76}, fgv{255, 220, 0, 100};
          colorOf("BgColor", bg);
          colorOf("FgColor", fgv);
          for (const char* panel : {"HudHealth", "HudSuit", "HudAmmo", "HudAmmoSecondary", "HudSuitPower"}) {
            float pos[2], size[2];
            if (xs::ui::ResolveElement(hudScheme, panel, winW, winH, pos, size)) {
              hudAnim.SetValue(panel, "position", {pos[0], pos[1], 0, 0});
              hudAnim.SetValue(panel, "size", {size[0], size[1], 0, 0});
            }
            hudAnim.SetValue(panel, "bgcolor", bg);
            hudAnim.SetValue(panel, "fgcolor", fgv);
            hudAnim.SetValue(panel, "textcolor", fgv);
            hudAnim.SetValue(panel, "alpha", {255, 0, 0, 0});
            hudAnim.SetValue(panel, "blur", {0, 0, 0, 0});
          }
          hudAnim.SetValue("HudSuitPower", "auxpowercolor", {255, 0, 0, 255});
          hudAnim.SetValue("HudAmmoSecondary", "alpha", {0, 0, 0, 0});  // CHudSecondaryAmmo::Reset
          // CHudWeaponSelection's CPanelAnimationVar defaults
          {
            xs::ui::AnimValue c;
            hudAnim.SetValue("HudWeaponSelection", "alpha", {0, 0, 0, 0});
            hudAnim.SetValue("HudWeaponSelection", "selectionalpha", {0, 0, 0, 0});
            hudAnim.SetValue("HudWeaponSelection", "fgcolor", fgv);
            hudAnim.SetValue("HudWeaponSelection", "selectedfgcolor", fgv);
            if (colorOf("SelectionTextFg", c)) hudAnim.SetValue("HudWeaponSelection", "textcolor", c);
            if (colorOf("SelectionSelectedBoxBg", c)) hudAnim.SetValue("HudWeaponSelection", "selectedboxcolor", c);
            hudAnim.SetValue("HudWeaponSelection", "textscan", {1, 0, 0, 0});
            hudAnim.SetValue("HudWeaponSelection", "blur", {0, 0, 0, 0});
          }
          hudPrevWeapon = -2;
          hudPrevSelOpen = false;
          hudAnim.RunEvent("LevelInit", tNow);
          hudAnim.RunEvent("SuitPowerZero", tNow);  // CHudBattery: the battery is empty
          hudPrevPower = -1.f;
          hudPrevDevices = -1;
          hudPrevLow = -1;
          hudPrevHealth = -1;
          std::printf("[demo] hud animations: %zu events\n", hudAnim.EventCount());
        }
        // CHudHealth::OnThink: a changed health replays its colour events
        if (health != hudPrevHealth) {
          hudPrevHealth = health;
          if (health >= 20) {
            hudAnim.RunEvent("HealthIncreasedAbove20", tNow);
          } else if (health > 0) {
            hudAnim.RunEvent("HealthIncreasedBelow20", tNow);
            hudAnim.RunEvent("HealthLow", tNow);
          }
        }
        // CHudSuitPower::OnThink/Paint: the full/not full events, the number of
        // active devices, the low-power colour (a quarter of the chunks)
        {
          const float power = auxPower;
          if (power != hudPrevPower) {
            if (power >= 100.f && hudPrevPower < 100.f) hudAnim.RunEvent("SuitAuxPowerMax", tNow);
            else if (power < 100.f && (hudPrevPower >= 100.f || hudPrevPower < 0.f))
              hudAnim.RunEvent("SuitAuxPowerNotMax", tNow);
          }
          const int devices = (flashlightOn ? 1 : 0) + (hud.sprinting ? 1 : 0);
          if (devices != hudPrevDevices) {
            static const char* const kItems[4] = {"SuitAuxPowerNoItemsActive", "SuitAuxPowerOneItemActive",
                                                  "SuitAuxPowerTwoItemsActive", "SuitAuxPowerThreeItemsActive"};
            hudAnim.RunEvent(kItems[std::min(devices, 3)], tNow);
            hudPrevDevices = devices;
          }
          hudPrevPower = power;
          float chunks = 0.f;
          if (auto it = hudScheme.elements.find("hudsuitpower"); it != hudScheme.elements.end()) {
            auto prop = [&](const char* k, float d) {
              auto p = it->second.props.find(k);
              return p == it->second.props.end() ? d : (float)std::atof(p->second.c_str());
            };
            const float step = prop("barchunkwidth", 10.f) + prop("barchunkgap", 2.f);
            chunks = step > 0.f ? std::floor(prop("barwidth", 80.f) / step) : 0.f;
          }
          const int enabledChunks = (int)(chunks * power / 100.f + 0.5f);
          const int low = enabledChunks <= (int)chunks / 4 ? 1 : 0;
          if (low != hudPrevLow && (devices > 0 || power < 100.f)) {
            hudAnim.RunEvent(low ? "SuitAuxPowerDecreasedBelow25" : "SuitAuxPowerIncreasedAbove25", tNow);
            hudPrevLow = low;
          }
        }
        // CHudAmmo::UpdatePlayerAmmo / CHudSecondaryAmmo::UpdateAmmoState: a new weapon
        // runs WeaponUsesClips (or not), WeaponChanged and the secondary panel's fade;
        // a changed count on the same weapon its Increased / Decreased / Empty event
        const xs::demo::WeaponDef* curW = weapons.Current();
        hud.ammoIcon = curW ? curW->ammoIconChar : std::string();
        hud.ammo2 = weapons.HudSecondary();
        hud.ammo2Icon = curW ? curW->ammo2IconChar : std::string();
        hud.metrics = uiMetrics;
        {
          const int wi = curW ? weapons.CurrentIndex() : -1;
          auto counted = [&](int now, int& prev, const char* empty, const char* down, const char* up) {
            if (now == prev) return;
            if (now >= 0 && prev >= 0) hudAnim.RunEvent(now == 0 ? empty : now < prev ? down : up, tNow);
            prev = now;
          };
          if (wi != hudPrevWeapon) {
            if (curW) {
              hudAnim.RunEvent(curW->clip > 0 ? "WeaponUsesClips" : "WeaponDoesNotUseClips", tNow);
              hudAnim.RunEvent("WeaponChanged", tNow);
              hudAnim.RunEvent(hud.ammo2 >= 0 ? "WeaponUsesSecondaryAmmo" : "WeaponDoesNotUseSecondaryAmmo", tNow);
            }
            hudPrevWeapon = wi;
            hudPrevAmmo = hud.ammo;
            hudPrevAmmo2 = hud.ammoReserve;
            hudPrevSec = hud.ammo2;
          } else {
            counted(hud.ammo, hudPrevAmmo, "AmmoEmpty", "AmmoDecreased", "AmmoIncreased");
            counted(hud.ammoReserve, hudPrevAmmo2, "Ammo2Empty", "Ammo2Decreased", "Ammo2Increased");
            counted(hud.ammo2, hudPrevSec, "AmmoSecondaryEmpty", "AmmoSecondaryDecreased", "AmmoSecondaryIncreased");
          }
          // CHudWeaponSelection: the panel's open / highlight / close sequences
          const bool selOpen = weapons.SelectionOpen() && player && !flyMode;
          if (selOpen && !hudPrevSelOpen) hudAnim.RunEvent("OpenWeaponSelectionMenu", tNow);
          if (!selOpen && hudPrevSelOpen) hudAnim.RunEvent("CloseWeaponSelectionMenu", tNow);
          if (selOpen && weapons.Highlight() != hudPrevHighlight) hudAnim.RunEvent("WeaponHighlight", tNow);
          hudPrevSelOpen = selOpen;
          hudPrevHighlight = selOpen ? weapons.Highlight() : -1;
        }
        hudAnim.Update(tNow);
        xs::demo::BuildHudScene(uiCanvas, hudScheme, fg, (float)winW, (float)winH, hud,
                                hudAnimText.empty() ? nullptr : &hudAnim);
        // the crosshair and the quick info around it (hidden with the menus, the
        // selection panel keeps it like the game)
        {
          xs::demo::CrosshairState cs;
          cs.visible = player && !flyMode && !dead && curW && cvars.Int("crosshair") != 0 && !menuOpen;
          cs.glyph = curW ? curW->crosshairChar : std::string();
          cs.quickInfo = cvars.Int("hud_quickinfo") != 0;
          cs.health = health;
          cs.clip = weapons.Clip();
          cs.clipMax = weapons.ClipMax();
          if (cs.visible) {
            const std::string warn = quickInfo.Update(tNow, dt, cs.health, cs.clip, cs.clipMax);
            if (!warn.empty()) gameSound.PlayLocal(warn);
          }
          xs::demo::BuildCrosshairScene(uiCanvas, hudScheme, (float)winW, (float)winH, cs, quickInfo, tNow, uiMetrics);
        }
        // the weapon selection panel: the bucket row, the open bucket's column; the
        // highlighted weapon is the one the attack takes
        {
          xs::demo::WeaponSelState ws;
          ws.visible = weapons.SelectionOpen() && player && !flyMode;
          const auto& defs = weapons.All();
          const int hl = weapons.Highlight();
          const int ref = hl >= 0 ? hl : weapons.CurrentIndex();
          ws.activeBucket = ref >= 0 ? std::clamp(defs[(size_t)ref].bucket, 0, 5) : -1;
          for (int i : weapons.Ordered()) {
            const xs::demo::WeaponDef& d = defs[(size_t)i];
            std::string name = uiLoc.Find(d.printName);
            if (name.empty() || name == d.printName) {
              name = d.printName;
              // the GMod/HL2 cut physgun tokens are not in HL2's localization
              if (d.printName == "#GMOD_Physgun" || d.printName == "#HL2_Physgun") name = "PHYSGUN";
            }
            ws.buckets[std::clamp(d.bucket, 0, 5)].push_back({d.iconChar, name, i == hl});
          }
          xs::demo::BuildWeaponSelectionScene(uiCanvas, hudScheme, fg, (float)winW, (float)winH, ws, uiMetrics,
                                              hudAnimText.empty() ? nullptr : &hudAnim);
        }
      }
      if (console.open)
        xs::demo::BuildConsoleWindowScene(
            uiCanvas, consoleWindow, sourceScheme, consoleText.LineHeight(),
            [&](const std::string& t) { return consoleText.Width(t); }, console.log, console.input,
            compDisplay, tNow, compSel, uiLoc.Find("#GameUI_Console"));
      // game_text (CHudTextMessage): the map's message on its channel, fade
      // in/hold/fade out. x/y are screen fractions; -1 centres the text.
      if (player && !menuOpen) {
        const int gtFont = xs::demo::fonts::Body;
        const float lh = uiHosts[gtFont]->LineHeight();
        for (GameTextLine& line : gameTexts) {
          if (!line.active) continue;
          const xs::io::GameTextParams& p = line.p;
          const double age = ioClock - line.start;
          const double in = std::max(0.f, p.fadein);
          const double hold = std::max(0.f, p.holdtime);
          const double out = std::max(0.f, p.fadeout);
          float a = 1.f;
          if (age < in) a = in > 0.0 ? (float)(age / in) : 1.f;
          else if (age < in + hold) a = 1.f;
          else if (age < in + hold + out)
            a = 1.f - (float)((age - in - hold) / std::max(1e-6, out));
          else {
            line.active = false;
            continue;
          }
          std::vector<std::string> lines;
          size_t at = 0;
          while (at <= p.message.size()) {
            const size_t e = p.message.find('\n', at);
            lines.push_back(p.message.substr(at, e == std::string::npos ? std::string::npos : e - at));
            if (e == std::string::npos) break;
            at = e + 1;
          }
          float y = p.y < 0.f ? 0.5f * (float)winH - lh * (float)lines.size() * 0.5f : p.y * (float)winH;
          for (const std::string& s : lines) {
            const float w = uiHosts[gtFont]->Width(s);
            const float x = p.x < 0.f ? ((float)winW - w) * 0.5f : p.x * (float)winW - w * 0.5f;
            uiCanvas.Text(gtFont, s, std::clamp(x, 0.f, std::max(0.f, (float)winW - w)), y,
                          {p.r1 / 255.f, p.g1 / 255.f, p.b1 / 255.f,
                           a * (float)p.a1 / 255.f});
            y += lh;
          }
        }
      }
      // close captions (CHudCloseCaption): bottom centre, one or more lines
      if (cvars.Int("cc_subtitles") != 0 && captions.Visible(tNow) && !menuOpen) {
        std::vector<std::string> lines;
        const std::string& text = captions.Text();
        size_t at = 0;
        while (at <= text.size()) {
          const size_t e = text.find('\n', at);
          lines.push_back(text.substr(at, e == std::string::npos ? std::string::npos : e - at));
          if (e == std::string::npos) break;
          at = e + 1;
        }
        const float lh = uiHosts[xs::demo::fonts::Caption]->LineHeight();
        float maxW = 0.f;
        for (const std::string& l : lines)
          maxW = std::max(maxW, uiHosts[xs::demo::fonts::Caption]->Width(l));
        const float pad = 10.f;
        const float x = std::max(4.f, (winW - maxW) * 0.5f);
        const float y = winH - 52.f - lh * (float)lines.size();
        uiCanvas.Rect(x - pad, y - pad * 0.6f, maxW + pad * 2.f, lh * (float)lines.size() + pad * 1.2f,
                      xs::ui::Color{0.f, 0.f, 0.f, 0.52f});
        for (size_t i2 = 0; i2 < lines.size(); i2++)
          uiCanvas.Text(xs::demo::fonts::Caption, lines[i2], x, y + lh * (float)i2,
                        xs::ui::Color{1.f, 1.f, 1.f, 1.f});
      }
      renderer->ClearDepth();
      uiCanvas.Flush(uiHosts, xs::demo::fonts::Count, winW, winH);
    }
    vprof.Begin("end frame (submit)");
    renderer->EndFrame();
    // `screenshot` asked for a capture (the frame is complete here)
    if (!wantShot.empty()) {
      CaptureScreenPpm(renderer.get(), wantShot.c_str(), winW, winH);
      console.Print("screenshot saved: " + wantShot);
      wantShot.clear();
    }
    if (std::getenv("XS_FRAMEDIAG")) {  // tail timings: where does iteration 0 end
      static int tailIdx = 0;
      if (tailIdx < 2) {
        std::printf("[frame] tail %d: preSwap %.3f\n", tailIdx,
                    xs::platform::TimeSeconds() - tStart);
        tailIdx++;
      }
    }
    vprof.Begin("swap (present)");
    xs::platform::SwapBuffers();
    vprof.Begin("fps_max sleep");
    // fps_max: sleep the rest of the frame
    if (cvars.Int("fps_max") > 0) {
      const double used = xs::platform::TimeSeconds() - tNow;
      const double frame = 1.0 / cvars.Int("fps_max");
      if (used < frame) SleepMicros((long long)((frame - used) * 1e6));
    }
    if (dt > 0 && ((int)(tNow - tStart) % 2) == 0 && !printedSec) {
      std::printf("[demo] t=%.1fs alive\n", tNow - tStart);
      printedSec = true;
    }
    vprof.EndFrame();
    {
      static const bool envProf = std::getenv("XS_PROF") != nullptr;
      std::string rep;
      if ((envProf || cvars.Int("vprof_print")) && tNow - vprofLast >= 2.0) {
        vprofLast = tNow;
        if (vprof.Report(rep)) {
          std::printf("[vprof] %s\n", rep.c_str());
          if (cvars.Int("vprof_print")) console.Print("[vprof] " + rep);
        }
        if (gpuProf && renderer->GpuTimings(rep)) std::printf("[vprof] %s\n", rep.c_str());
      }
    }
  }

  // optional framebuffer capture before destroying the window
  const char* shot = std::getenv("XS_SCREENSHOT");
  CaptureScreenPpm(renderer.get(), shot, winW, winH);

  xs::platform::ShutdownWindow();
  std::printf("[demo] final camera %.2f %.2f %.2f yaw %.2f\n", camPos[0], camPos[1], camPos[2], yaw);
  std::printf("clean exit\n");
  std::fflush(stdout);
  if (vulkan) {
    // The NVIDIA 580 wayland teardown hangs the process in the atexit/static
    // destructors after a Vulkan run; skip them (the OS reclaims everything).
    std::_Exit(0);
  }
  return 0;
}

