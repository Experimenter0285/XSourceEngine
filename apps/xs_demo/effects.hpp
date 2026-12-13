// xs_demo: the impact effects. Decals (the game's scripts/decals_subrect.txt
// groups: Impact.Concrete, Impact.Metal, ..., Scorch): each is a Subrect
// material, a rectangle ($Pos, $Size) of an atlas ($Material) scaled by
// $decalscale, laid flat on the surface hit. The atlas decals_mod2x modulates
// (dst * src * 2); drawn here with alpha blending as black with alpha
// 1 - 2 * src, which is the same for the darkening part. decals_lit atlases
// blend by their alpha, lit by the place's ambient light.
// Particles: camera-facing quads (sparks stretched along their flight) for
// muzzle flashes, sparks, dust, fire and smoke; the additive materials are
// drawn as alpha blending with alpha = brightness (the same on a dark scene).
// Muzzle flashes live in the view model's layer (drawn with its projection,
// after it). SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "xsource/keyvalues.hpp"
#include "xsource/math.hpp"
#include "xsource/pixels.hpp"
#include "xsource/rhi.hpp"

namespace xs::demo {

class Effects {
 public:
  using ReadFn = std::function<bool(const std::string& path, std::vector<uint8_t>& out)>;
  using TextureFn = std::function<bool(const std::string& material, ImageRgba& out)>;
  using LightFn = std::function<Vec3(const Vec3& at)>;  // the light at a point (0..2 per channel)

  enum class Part { Spark, Dust, Flash, Fire, Smoke, Flare };

  void SetSources(ReadFn read, TextureFn tex, LightFn light) {
    read_ = std::move(read);
    tex_ = std::move(tex);
    light_ = std::move(light);
  }

  // a new map: no decals, no particles (the GPU textures stay)
  void ClearScene() {
    for (Atlas& a : atlases_) a.decals.clear();
    parts_.clear();
  }

  // --- decals -------------------------------------------------------------
  // a decal of a group (Impact.Concrete ...) at a point of a surface, facing n
  bool Decal(rhi::IRenderer* rend, const std::string& group, const Vec3& pos, const Vec3& n, float scale = 1.f) {
    LoadGroups();
    auto g = groups_.find(kv::ToLower(group));
    if (g == groups_.end() || g->second.empty()) return false;
    std::uniform_int_distribution<size_t> pick(0, g->second.size() - 1);
    const Sub* sub = SubOf(rend, g->second[pick(rng_)]);
    if (!sub || sub->atlas < 0) return false;
    Atlas& a = atlases_[(size_t)sub->atlas];
    // the quad's axes on the plane, turned at random (as Source does)
    Vec3 u = std::fabs(n.z) < 0.9f ? n.Cross(Vec3(0, 0, 1)) : n.Cross(Vec3(1, 0, 0));
    u = u * (1.f / std::max(1e-6f, u.Length()));
    Vec3 v = n.Cross(u);
    std::uniform_real_distribution<float> ang(0.f, 6.2831853f);
    const float th = ang(rng_);
    const Vec3 uu = u * std::cos(th) + v * std::sin(th), vv = v * std::cos(th) - u * std::sin(th);
    DecalQuad d;
    d.pos = pos + n * 0.15f;  // just above the surface (no z-fight)
    d.u = uu * (sub->w * sub->scale * scale * 0.5f);
    d.v = vv * (sub->h * sub->scale * scale * 0.5f);
    d.uv[0] = sub->u0; d.uv[1] = sub->v0; d.uv[2] = sub->u1; d.uv[3] = sub->v1;
    d.col = a.modulate ? Vec3(1, 1, 1) : (light_ ? light_(pos) : Vec3(1, 1, 1));
    a.decals.push_back(d);
    if (a.decals.size() > kMaxDecalsPerAtlas) a.decals.erase(a.decals.begin());
    return true;
  }

  // the decal group of a surfaceprop (the game's impact decals)
  static std::string ImpactGroup(const std::string& surfaceprop) {
    const std::string s = kv::ToLower(surfaceprop);
    if (s.find("metal") != std::string::npos || s.find("grate") != std::string::npos ||
        s.find("vent") != std::string::npos || s.find("chain") != std::string::npos)
      return "Impact.Metal";
    if (s.find("wood") != std::string::npos) return "Impact.Wood";
    if (s.find("glass") != std::string::npos) return "Impact.Glass";
    if (s.find("flesh") != std::string::npos) return "Impact.Flesh";
    return "Impact.Concrete";
  }

  // --- particles ------------------------------------------------------------
  // a bullet hit: the decal, sparks on hard surfaces, a puff of dust
  void Impact(rhi::IRenderer* rend, const Vec3& pos, const Vec3& n, const std::string& surfaceprop, bool decal = true) {
    const std::string grp = ImpactGroup(surfaceprop);
    if (decal) Decal(rend, grp, pos, n);
    const bool hard = grp == "Impact.Metal" || grp == "Impact.Concrete";
    std::uniform_real_distribution<float> r(-1.f, 1.f);
    if (hard)
      for (int i = 0; i < (grp == "Impact.Metal" ? 8 : 4); i++) {
        const Vec3 d = (n + Vec3(r(rng_), r(rng_), r(rng_)) * 0.6f);
        Add(Part::Spark, pos + n, d * (220.f + 160.f * std::fabs(r(rng_))), 0.25f + 0.15f * std::fabs(r(rng_)), 1.2f,
            0.6f, Vec3(1, 0.85f, 0.5f), 400.f);
      }
    const Vec3 dust = grp == "Impact.Wood" ? Vec3(0.55f, 0.45f, 0.35f) : Vec3(0.6f, 0.6f, 0.58f);
    for (int i = 0; i < 2; i++)
      Add(Part::Dust, pos + n * 2.f, (n + Vec3(r(rng_), r(rng_), r(rng_)) * 0.3f) * 30.f, 0.8f, 4.f, 14.f,
          dust * (light_ ? Lum(light_(pos)) : 1.f), -10.f);
  }
  // the muzzle flash (view model layer): two flash quads for a few frames
  void MuzzleFlash(const Vec3& pos, float size = 1.f) {
    std::uniform_real_distribution<float> r(0.8f, 1.2f);
    for (int i = 0; i < 2; i++) {
      Particle& p = Add(Part::Flash, pos, Vec3(), 0.05f, 7.f * size * r(rng_), 9.f * size * r(rng_), Vec3(1, 0.9f, 0.7f), 0.f);
      p.viewLayer = true;
      p.variant = i;
    }
  }
  // an explosion (env_explosion / the rocket): fire balls, smoke, sparks
  void Explosion(const Vec3& pos) {
    std::uniform_real_distribution<float> r(-1.f, 1.f);
    for (int i = 0; i < 10; i++)
      Add(Part::Fire, pos + Vec3(r(rng_), r(rng_), r(rng_)) * 30.f, Vec3(r(rng_), r(rng_), std::fabs(r(rng_))) * 90.f,
          0.5f + 0.3f * std::fabs(r(rng_)), 40.f, 110.f, Vec3(1, 0.8f, 0.6f), -40.f);
    for (int i = 0; i < 8; i++)
      Add(Part::Smoke, pos + Vec3(r(rng_), r(rng_), r(rng_)) * 40.f, Vec3(r(rng_), r(rng_), 1.f) * 50.f,
          2.f + std::fabs(r(rng_)), 50.f, 140.f, Vec3(0.25f, 0.24f, 0.23f), -15.f);
    for (int i = 0; i < 24; i++)
      Add(Part::Spark, pos, Vec3(r(rng_), r(rng_), std::fabs(r(rng_)) + 0.3f) * 600.f, 0.6f, 2.f, 1.f,
          Vec3(1, 0.8f, 0.4f), 500.f);
  }
  // a rocket's trail puff and its glow
  void Trail(const Vec3& pos) {
    Add(Part::Smoke, pos, Vec3(0, 0, 8.f), 1.5f, 6.f, 30.f, Vec3(0.55f, 0.55f, 0.55f), 0.f);
  }
  void Glow(const Vec3& pos, float size, float life = 0.02f) {
    Add(Part::Flare, pos, Vec3(), life, size, size, Vec3(1, 0.85f, 0.6f), 0.f);
  }
  // a stuck crossbow bolt: a short dark streak left in the wall
  void Streak(const Vec3& from, const Vec3& to, float life) {
    Particle& p = Add(Part::Spark, to, Vec3(), life, 1.f, 1.f, Vec3(0.3f, 0.3f, 0.3f), 0.f);
    p.tail = from;
    p.fixedTail = true;
  }
  // a straight glowing beam (the GMod physgun's grip and the zero-point effects)
  void Beam(const Vec3& from, const Vec3& to, const Vec3& color, float life, float width = 2.f) {
    Particle& p = Add(Part::Spark, to, Vec3(), life, width, width, color, 0.f);
    p.tail = from;
    p.fixedTail = true;
  }

  // A beam drawn immediately with the world projection after the view model,
  // so the gun's depth has already been written: GMod's physgun beam starts at
  // the muzzle, on top of the weapon, instead of emerging from behind it.
  void DrawBeamNow(rhi::IRenderer* rend, const Mat4& vp, const Vec3& camRight, const Vec3& camUp,
                   const Vec3& from, const Vec3& to, const Vec3& color, float width) {
    LoadParticleTextures(rend);
    if (!partTex_[(int)Part::Spark]) return;
    Vec3 ax = to - from;
    const Vec3 side = (ax.Cross(camRight.Cross(camUp))).Length() > 1e-4f
                          ? ax.Cross(camRight.Cross(camUp)) * (width * 0.5f / ax.Cross(camRight.Cross(camUp)).Length())
                          : camRight * (width * 0.5f);
    const Vec3 c[4] = {from - side, to - side, to + side, from + side};
    const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    std::vector<float> v;
    std::vector<uint32_t> idx;
    Quad(v, idx, c, uv, color);
    Mesh(rend, partMesh_[(int)Part::Spark], partCap_[(int)Part::Spark], v, idx);
    rend->DrawMesh(partMesh_[(int)Part::Spark], partTex_[(int)Part::Spark], vp, 1.f, 1.f, 1.f, true);
  }

  void Update(float dt) {
    for (Particle& p : parts_) {
      p.age += dt;
      p.vel.z -= p.gravity * dt;
      p.pos = p.pos + p.vel * dt;
      if (p.kind == Part::Dust || p.kind == Part::Smoke || p.kind == Part::Fire) p.vel = p.vel * std::max(0.f, 1.f - 1.5f * dt);
    }
    parts_.erase(std::remove_if(parts_.begin(), parts_.end(), [](const Particle& p) { return p.age >= p.life; }),
                 parts_.end());
  }

  // the decals and the world particles (viewLayer false) or the view model's (true)
  void Draw(rhi::IRenderer* rend, const Mat4& vp, const Vec3& camRight, const Vec3& camUp, bool viewLayer) {
    rend->SetCullBackFaces(false);
    if (!viewLayer) {
      for (Atlas& a : atlases_) {
        if (a.decals.empty() || !a.tex) continue;
        std::vector<float> v;
        std::vector<uint32_t> idx;
        for (const DecalQuad& d : a.decals) {
          const Vec3 c[4] = {d.pos - d.u - d.v, d.pos + d.u - d.v, d.pos + d.u + d.v, d.pos - d.u + d.v};
          const float uv[4][2] = {{d.uv[0], d.uv[3]}, {d.uv[2], d.uv[3]}, {d.uv[2], d.uv[1]}, {d.uv[0], d.uv[1]}};
          Quad(v, idx, c, uv, d.col);
        }
        Mesh(rend, a.mesh, a.meshCap, v, idx);
        rend->DrawMesh(a.mesh, a.tex, vp, 1.f, 1.f, 1.f, true);
      }
    }
    LoadParticleTextures(rend);
    for (int k = 0; k < (int)kParts; k++) {
      std::vector<float> v;
      std::vector<uint32_t> idx;
      for (const Particle& p : parts_) {
        if ((int)p.kind != k || p.viewLayer != viewLayer) continue;
        const float f = std::clamp(p.age / std::max(p.life, 1e-4f), 0.f, 1.f);
        const float size = p.size0 + (p.size1 - p.size0) * f;
        // the fading: additive kinds dim, the smoke thins out at the end
        const float fade = p.kind == Part::Smoke || p.kind == Part::Dust ? (1.f - f) * 0.8f : 1.f - f * f;
        const Vec3 col = p.col * fade;
        Vec3 c[4];
        if (p.kind == Part::Spark) {  // a streak along the flight
          const Vec3 tail = p.fixedTail ? p.tail : p.pos - p.vel * 0.025f;
          Vec3 ax = p.pos - tail;
          const Vec3 side = (ax.Cross(camRight.Cross(camUp))).Length() > 1e-4f
                                ? ax.Cross(camRight.Cross(camUp)) * (size * 0.5f / ax.Cross(camRight.Cross(camUp)).Length())
                                : camRight * (size * 0.5f);
          c[0] = tail - side; c[1] = p.pos - side; c[2] = p.pos + side; c[3] = tail + side;
        } else {
          const Vec3 r = camRight * size, u = camUp * size;
          c[0] = p.pos - r - u; c[1] = p.pos + r - u; c[2] = p.pos + r + u; c[3] = p.pos - r + u;
        }
        const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        Quad(v, idx, c, uv, col);
      }
      if (idx.empty() || !partTex_[k]) continue;
      Mesh(rend, partMesh_[k], partCap_[k], v, idx);
      rend->DrawMesh(partMesh_[k], partTex_[k], vp, 1.f, 1.f, 1.f, true);
    }
  }

  size_t DecalCount() const {
    size_t n = 0;
    for (const Atlas& a : atlases_) n += a.decals.size();
    return n;
  }

 private:
  static constexpr size_t kMaxDecalsPerAtlas = 300;
  static constexpr size_t kParts = 6;
  struct DecalQuad {
    Vec3 pos, u, v, col;
    float uv[4];
  };
  struct Atlas {
    std::string material;
    uint32_t tex = 0;
    int w = 1, h = 1;
    bool modulate = false;  // mod2x: drawn as black with alpha 1 - 2 src
    std::vector<DecalQuad> decals;
    uint32_t mesh = 0;
    size_t meshCap = 0;
  };
  struct Sub {
    int atlas = -1;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    float w = 64, h = 64, scale = 1.f;
  };
  struct Particle {
    Part kind = Part::Spark;
    Vec3 pos, vel, col, tail;
    float age = 0.f, life = 1.f, size0 = 1.f, size1 = 1.f, gravity = 0.f;
    bool viewLayer = false, fixedTail = false;
    int variant = 0;
  };

  static float Lum(const Vec3& c) { return std::clamp((c.x + c.y + c.z) / 3.f, 0.15f, 1.5f); }

  Particle& Add(Part k, const Vec3& pos, const Vec3& vel, float life, float s0, float s1, const Vec3& col, float g) {
    if (parts_.size() > 2000) parts_.erase(parts_.begin());
    Particle p;
    p.kind = k;
    p.pos = pos;
    p.vel = vel;
    p.life = life;
    p.size0 = s0;
    p.size1 = s1;
    p.col = col;
    p.gravity = g;
    parts_.push_back(p);
    return parts_.back();
  }

  static void Quad(std::vector<float>& v, std::vector<uint32_t>& idx, const Vec3 c[4], const float uv[4][2],
                   const Vec3& col, float alpha = 1.f) {
    const uint32_t base = (uint32_t)(v.size() / 9);
    for (int i = 0; i < 4; i++) {
      const float vert[9] = {c[i].x, c[i].y, c[i].z, uv[i][0], uv[i][1], col.x, col.y, col.z, alpha};
      v.insert(v.end(), vert, vert + 9);
    }
    const uint32_t q[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    idx.insert(idx.end(), q, q + 6);
  }

  // a dynamic mesh big enough for this frame's geometry (the data is sent every frame)
  static void Mesh(rhi::IRenderer* rend, uint32_t& mesh, size_t& cap, const std::vector<float>& v,
                   const std::vector<uint32_t>& idx) {
    if (!mesh || idx.size() > cap) {
      if (mesh) rend->DestroyMesh(mesh);
      cap = std::max<size_t>(idx.size() * 2, 600);
      mesh = rend->CreateDynamicMesh(cap / 6 * 4 * 9 * sizeof(float), cap);
    }
    rend->UpdateDynamicMesh(mesh, v.data(), v.size() * sizeof(float), idx.data(), idx.size());
  }

  void LoadGroups() {
    if (groupsLoaded_ || !read_) return;
    groupsLoaded_ = true;
    std::vector<uint8_t> b;
    if (!read_("scripts/decals_subrect.txt", b)) return;
    std::vector<kv::Node> top;
    if (!kv::Parse(std::string(b.begin(), b.end()), top)) return;
    for (const kv::Node& g : top) {
      if (!g.isBlock || kv::ToLower(g.key) == "translationtable") continue;
      for (const kv::Node& m : g.children)
        if (!m.isBlock) groups_[kv::ToLower(g.key)].push_back(m.key);
    }
  }

  // a Subrect material: its atlas and its rectangle there
  const Sub* SubOf(rhi::IRenderer* rend, const std::string& name) {
    auto it = subs_.find(name);
    if (it != subs_.end()) return &it->second;
    Sub s;
    std::vector<uint8_t> b;
    std::vector<kv::Node> top;
    if (read_ && read_("materials/" + name + ".vmt", b) && kv::Parse(std::string(b.begin(), b.end()), top) &&
        !top.empty()) {
      auto get = [&](const char* key) {
        const kv::Node* n = kv::Find(top[0].children, key);
        return n && !n->isBlock ? n->value : std::string();
      };
      const std::string atlasName = get("$Material");
      float px = 0, py = 0, sw = 64, sh = 64;
      std::sscanf(get("$Pos").c_str(), "%f %f", &px, &py);
      std::sscanf(get("$Size").c_str(), "%f %f", &sw, &sh);
      const std::string sc = get("$decalscale");
      s.scale = sc.empty() ? 1.f : (float)std::atof(sc.c_str());
      s.w = sw;
      s.h = sh;
      if (!atlasName.empty()) {
        s.atlas = AtlasOf(rend, atlasName);
        if (s.atlas >= 0) {
          const Atlas& a = atlases_[(size_t)s.atlas];
          s.u0 = px / (float)a.w; s.v0 = py / (float)a.h;
          s.u1 = (px + sw) / (float)a.w; s.v1 = (py + sh) / (float)a.h;
        }
      }
    }
    return &subs_.emplace(name, s).first->second;
  }

  int AtlasOf(rhi::IRenderer* rend, const std::string& material) {
    for (size_t i = 0; i < atlases_.size(); i++)
      if (atlases_[i].material == material) return atlases_[i].tex ? (int)i : -1;
    Atlas a;
    a.material = material;
    ImageRgba img;
    if (tex_ && tex_(material, img) && img.w > 0) {
      a.w = img.w;
      a.h = img.h;
      a.modulate = kv::ToLower(material).find("mod2x") != std::string::npos;
      if (a.modulate)  // dst * 2 src as alpha blending: black with alpha 1 - 2 src (the darkening)
        for (size_t k = 0; k + 3 < img.pixels.size(); k += 4) {
          const float m = (img.pixels[k] + img.pixels[k + 1] + img.pixels[k + 2]) / (3.f * 255.f) * 2.f;
          const float alpha = std::clamp(1.f - m, 0.f, 1.f) * (img.pixels[k + 3] / 255.f);
          img.pixels[k] = img.pixels[k + 1] = img.pixels[k + 2] = 0;
          img.pixels[k + 3] = (uint8_t)std::lround(alpha * 255.f);
        }
      img.hasTransparency = true;
      a.tex = rend->CreateTexture(img);
    }
    atlases_.push_back(a);
    return a.tex ? (int)atlases_.size() - 1 : -1;
  }

  void LoadParticleTextures(rhi::IRenderer* rend) {
    if (partLoaded_ || !tex_) return;
    partLoaded_ = true;
    static const char* const names[kParts] = {"effects/spark", "particle/particle_smokegrenade", "effects/muzzleflash1",
                                              "effects/fire_cloud1", "particle/particle_smokegrenade",
                                              "effects/yellowflare"};
    static const bool additive[kParts] = {true, false, true, true, false, true};
    for (size_t k = 0; k < kParts; k++) {
      ImageRgba img;
      if (!tex_(names[k], img) || img.w <= 0) continue;
      if (additive[k])  // additive as blending: alpha = brightness, the colour normalised
        for (size_t i = 0; i + 3 < img.pixels.size(); i += 4) {
          const int mx = std::max({img.pixels[i], img.pixels[i + 1], img.pixels[i + 2]});
          if (mx > 0) {
            img.pixels[i] = (uint8_t)std::min(255, img.pixels[i] * 255 / mx);
            img.pixels[i + 1] = (uint8_t)std::min(255, img.pixels[i + 1] * 255 / mx);
            img.pixels[i + 2] = (uint8_t)std::min(255, img.pixels[i + 2] * 255 / mx);
          }
          img.pixels[i + 3] = (uint8_t)mx;
        }
      img.hasTransparency = true;
      partTex_[k] = rend->CreateTexture(img);
    }
  }

  ReadFn read_;
  TextureFn tex_;
  LightFn light_;
  bool groupsLoaded_ = false, partLoaded_ = false;
  std::map<std::string, std::vector<std::string>> groups_;
  std::map<std::string, Sub> subs_;
  std::vector<Atlas> atlases_;
  std::vector<Particle> parts_;
  uint32_t partTex_[kParts] = {0, 0, 0, 0, 0, 0};
  uint32_t partMesh_[kParts] = {0, 0, 0, 0, 0, 0};
  size_t partCap_[kParts] = {0, 0, 0, 0, 0, 0};
  std::mt19937 rng_{777};
};

}  // namespace xs::demo
