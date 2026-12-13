// xs_demo: the material system's view of a VMT. Source's shaders are
// compiled DirectX programs (shaders/fxc/*.vcs) the engine picks by the VMT's
// shader name; XSource draws on Vulkan/OpenGL, so each standard shader of the
// SDK's stdshaders (and the community ones built from them) is mapped onto
// XSource's own GLSL programs, which read that shader's parameters. This
// file is the table: which family a shader belongs to and which of its
// parameters are honoured; what is read but not drawn yet is listed (the
// `mat_shaderinfo` console command prints it).
// Shader names and parameters checked against the SDK's stdshaders (read
// only, code ours). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/vmt.hpp"

namespace xs::demo {

struct MaterialInfo {
  enum class Family {
    Lightmapped,      // LightmappedGeneric, LightmappedTwoTexture, LightmappedReflective, WorldTwoTextureBlend
    VertexLit,        // VertexLitGeneric, Eyes, EyeRefract, Teeth, Core (models)
    Unlit,            // UnlitGeneric, UnlitTwoTexture, MonitorScreen, Wireframe
    WorldTransition,  // WorldVertexTransition (displacement blends)
    Water,            // Water
    Refract,          // Refract, ShatteredGlass, WindowImposter
    Sprite,           // Sprite, SpriteCard, Cable, SplineRope (particles, beams)
    Sky,              // Sky
    Decal,            // DecalModulate, Modulate
    Unknown,          // a shader XSource does not know (a mod's own): drawn as lightmapped
  };
  std::string shader;  // lower case
  Family family = Family::Unknown;
  bool known = false;
  // blending: $translucent (alpha blend), $additive (add), $alphatest (cut at
  // $alphatestreference); $alpha scales the material's opacity
  bool translucent = false, additive = false, alphatest = false;
  float alphaRef = 0.5f, alpha = 1.f;
  bool nocull = false;
  bool unlit = false;  // no lightmap / vertex light: the texture as is
  Vec3 color = Vec3(1.f, 1.f, 1.f);  // $color (models: $color2 too)
  std::string base, base2;
  std::vector<std::string> notDrawn;  // parameters read, not rendered yet
};

namespace detail {
inline std::string Lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}
// "[1 0.5 0.5]" / "{255 128 128}" / "1 1 1" -> rgb 0..1
inline Vec3 ParseColour(const std::string& v) {
  Vec3 c(1.f, 1.f, 1.f);
  std::string s = v;
  const bool braces = s.find('{') != std::string::npos;
  for (char& ch : s)
    if (ch == '[' || ch == ']' || ch == '{' || ch == '}') ch = ' ';
  if (std::sscanf(s.c_str(), "%f %f %f", &c.x, &c.y, &c.z) == 3) {
    if (braces) c = c * (1.f / 255.f);
  } else if (std::sscanf(s.c_str(), "%f", &c.x) == 1) {
    c.y = c.z = c.x;
  }
  return c;
}
}  // namespace detail

inline MaterialInfo DescribeMaterial(const vmt::Material& m) {
  using F = MaterialInfo::Family;
  MaterialInfo mi;
  mi.shader = detail::Lower(m.shader);
  static const struct {
    const char* name;
    F family;
  } kShaders[] = {
      {"lightmappedgeneric", F::Lightmapped},    {"lightmappedtwotexture", F::Lightmapped},
      {"lightmappedreflective", F::Lightmapped}, {"worldtwotextureblend", F::Lightmapped},
      {"lightmappedgeneric_decal", F::Lightmapped},
      {"vertexlitgeneric", F::VertexLit},        {"eyes", F::VertexLit},
      {"eyerefract", F::VertexLit},              {"teeth", F::VertexLit},
      {"core", F::VertexLit},                    {"vortwarp", F::VertexLit},
      {"unlitgeneric", F::Unlit},                {"unlittwotexture", F::Unlit},
      {"monitorscreen", F::Unlit},               {"wireframe", F::Unlit},
      {"worldvertextransition", F::WorldTransition},
      {"water", F::Water},
      {"refract", F::Refract},                   {"shatteredglass", F::Refract},
      {"windowimposter", F::Refract},
      {"sprite", F::Sprite},                     {"spritecard", F::Sprite},
      {"cable", F::Sprite},                      {"splinerope", F::Sprite},
      {"sky", F::Sky},
      {"decalmodulate", F::Decal},               {"modulate", F::Decal},
  };
  for (const auto& s : kShaders)
    if (mi.shader == s.name) {
      mi.family = s.family;
      mi.known = true;
    }
  // the DirectX-level variants carry the same parameters ("LightmappedGeneric_DX9")
  if (!mi.known)
    for (const auto& s : kShaders)
      if (mi.shader.rfind(s.name, 0) == 0) {
        mi.family = s.family;
        mi.known = true;
      }
  auto flag = [&](const char* k) {
    const std::string v = m.Get(k);
    return !v.empty() && v != "0";
  };
  mi.base = m.Get("$basetexture");
  mi.base2 = m.Get("$basetexture2");
  mi.translucent = flag("$translucent");
  mi.additive = flag("$additive");
  mi.alphatest = flag("$alphatest");
  mi.nocull = flag("$nocull");
  if (const std::string r = m.Get("$alphatestreference"); !r.empty()) mi.alphaRef = (float)std::atof(r.c_str());
  if (const std::string a = m.Get("$alpha"); !a.empty()) mi.alpha = std::clamp((float)std::atof(a.c_str()), 0.f, 1.f);
  if (const std::string c = m.Get("$color"); !c.empty()) mi.color = detail::ParseColour(c);
  if (const std::string c = m.Get("$color2"); !c.empty()) {
    const Vec3 c2 = detail::ParseColour(c);
    mi.color = Vec3(mi.color.x * c2.x, mi.color.y * c2.y, mi.color.z * c2.z);
  }
  mi.unlit = mi.family == F::Unlit || mi.family == F::Sprite || mi.family == F::Sky;
  // the sprites, cables and refracting glass blend by their nature
  if (mi.family == F::Sprite && !mi.translucent && !mi.additive) mi.additive = true;
  for (const char* k : {"$bumpmap", "$normalmap", "$envmap", "$detail", "$selfillum", "$rimlight",
                        "$basetexture2", "$refracttexture", "$normalmap2", "$ssbump", "$blendmodulatetexture",
                        "$lightwarptexture", "$seamless_scale", "$treesway"})
    if (!m.Get(k).empty()) mi.notDrawn.push_back(k);
  if (mi.family == F::Water) mi.notDrawn.push_back("(reflection/refraction)");
  return mi;
}

inline const char* FamilyName(MaterialInfo::Family f) {
  using F = MaterialInfo::Family;
  switch (f) {
    case F::Lightmapped: return "lightmapped";
    case F::VertexLit: return "vertex lit";
    case F::Unlit: return "unlit";
    case F::WorldTransition: return "world transition (blend)";
    case F::Water: return "water";
    case F::Refract: return "refract";
    case F::Sprite: return "sprite";
    case F::Sky: return "sky";
    case F::Decal: return "decal";
    default: return "unknown (drawn as lightmapped)";
  }
}

}  // namespace xs::demo
