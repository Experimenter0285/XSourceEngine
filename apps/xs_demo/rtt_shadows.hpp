// xs_demo: render-to-texture shadows, the model of Source's CClientShadowMgr
// (r_shadowrendertotexture 1). Facts checked against clientshadowmgr.cpp and
// shadowcontrol.cpp (read only, code ours):
//  - one shadow texture per caster, the caster's silhouette seen along the
//    shadow direction (an orthographic view), sized to the first power of two
//    above TEXEL_SIZE_PER_CASTER_SIZE (2) texels per unit of the caster's
//    largest extent; re-rendered only when the caster's look along the
//    direction changes (the "dirty" shadows), at most r_shadowmaxrendered
//    (32) casters, the nearest to the view;
//  - the direction and the cast distance come from the map's shadow_control
//    (defaults: (0.1, 0.1, -1) and 50; "angles 0 0 0" means 80 30 0); the
//    shadow darkens the receiver by the shadow_control colour (decals/
//    rendershadow's ColorModulate): dest * lerp(1, colour, coverage);
//  - the shadow is projected on the world surfaces inside its volume (the
//    caster's footprint along the direction, from its top to its bottom plus
//    the cast distance), clipped to that volume, facing the light only, and
//    fades out over the cast distance below the caster.
// The silhouette is rasterised on the CPU from the caster's posed triangles
// (the same vertices the renderer draws). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/pixels.hpp"
#include "xsource/rhi.hpp"
#include "xsource/xworld.hpp"

namespace xs::demo {

class RttShadows {
 public:
  // one caster: its triangles in world space (positions every `stride` floats)
  struct Caster {
    const void* id = nullptr;
    struct Part {
      const float* verts = nullptr;
      size_t count = 0, stride = 10;
      const uint32_t* idx = nullptr;
      size_t icount = 0;
    };
    std::vector<Part> parts;
  };

  void SetWorld(const XWorld* w) {
    world_ = w;
    faceBox_.clear();
  }
  // shadow_control: direction (normalised here), cast distance, colour 0..255
  void SetControl(const Vec3& dir, float dist, const Vec3& colour) {
    const float l = dir.Length();
    dir_ = l > 1e-5f ? dir * (1.f / l) : Vec3(0.f, 0.f, -1.f);
    dist_ = dist > 0.f ? dist : 50.f;
    colour_ = colour;
  }

  // the frame's shadows: casters nearest to the eye first
  void Draw(rhi::IRenderer* rend, const Mat4& vp, const Vec3& eye, std::vector<Caster>& casters, int maxRendered) {
    if (!world_ || casters.empty()) return;
    if (faceBox_.empty()) BuildFaceBoxes();
    frame_++;
    // the basis of the shadow's view
    Vec3 helper = std::fabs(dir_.z) < 0.99f ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
    Vec3 U = dir_.Cross(helper);
    U = U * (1.f / U.Length());
    const Vec3 V = U.Cross(dir_);
    // the nearest casters, each with its centre
    struct Pick {
      size_t i;
      float d2;
      Vec3 centre;
    };
    std::vector<Pick> picks;
    for (size_t i = 0; i < casters.size(); i++) {
      Vec3 c(0, 0, 0);
      size_t n = 0;
      for (const auto& p : casters[i].parts)
        for (size_t k = 0; k < p.count; k += std::max<size_t>(1, p.count / 8)) {
          const float* v = p.verts + k * p.stride;
          c = c + Vec3(v[0], v[1], v[2]);
          n++;
        }
      if (!n) continue;
      c = c * (1.f / (float)n);
      picks.push_back({i, (c - eye).Dot(c - eye), c});
    }
    std::sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return a.d2 < b.d2; });
    if ((int)picks.size() > maxRendered) picks.resize((size_t)std::max(0, maxRendered));
    int rebuilds = 0;
    const float strength = 1.f - std::clamp(std::max(std::max(colour_.x, colour_.y), colour_.z) / 255.f, 0.f, 1.f);
    for (const Pick& pk : picks) {
      const Caster& cs = casters[pk.i];
      Entry& e = cache_[cs.id];
      e.lastFrame = frame_;
      // the caster in the shadow's frame
      float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f, dmin = 1e30f, dmax = -1e30f;
      for (const auto& p : cs.parts)
        for (size_t k = 0; k < p.count; k++) {
          const float* v = p.verts + k * p.stride;
          const Vec3 w(v[0], v[1], v[2]);
          const float u = w.Dot(U), vv = w.Dot(V), d = w.Dot(dir_);
          umin = std::min(umin, u); umax = std::max(umax, u);
          vmin = std::min(vmin, vv); vmax = std::max(vmax, vv);
          dmin = std::min(dmin, d); dmax = std::max(dmax, d);
        }
      if (umin > umax) continue;
      const float maxSize = std::max(umax - umin, vmax - vmin);
      int size = 1;
      while (size < (int)(2.f * maxSize)) size <<= 1;
      size = std::clamp(size, 16, 128);
      // a texel of margin round the footprint (BuildOrthoShadow's border)
      const float pad = maxSize / (float)size * 2.f + 1.f;
      umin -= pad; umax += pad; vmin -= pad; vmax += pad;
      // the look of the caster relative to its footprint: a changed one (a
      // turn, a ragdoll's limbs) dirties the texture
      std::vector<float> sig;
      for (const auto& p : cs.parts)
        for (size_t k = 0; k < p.count; k += std::max<size_t>(1, p.count / 12)) {
          const float* v = p.verts + k * p.stride;
          const Vec3 w(v[0], v[1], v[2]);
          sig.push_back(w.Dot(U) - umin);
          sig.push_back(w.Dot(V) - vmin);
        }
      bool dirty = !e.tex || e.size != size || sig.size() != e.sig.size();
      if (!dirty)
        for (size_t k = 0; k < sig.size(); k++)
          if (std::fabs(sig[k] - e.sig[k]) > 0.5f) { dirty = true; break; }
      if (dirty && (rebuilds < 6 || !e.tex)) {
        rebuilds++;
        Render(rend, cs, e, size, U, V, umin, umax, vmin, vmax);
        e.sig = sig;
      }
      if (!e.tex) continue;
      // the receivers: the world polygons in the volume, clipped to it. A caster
      // that has not moved (a sleeping prop) keeps last frame's projection: the
      // mesh still holds it, so neither the scan of the world nor the upload runs
      const float top = dmin - 2.f, bottom = dmax + dist_;
      const float key[8] = {umin, umax, vmin, vmax, top, dmax, bottom, strength};
      bool same = e.haveKey && e.mesh;
      for (int k = 0; same && k < 8; k++) same = std::fabs(key[k] - e.key[k]) < 0.01f;
      if (!same) {
        std::vector<float> verts;
        std::vector<uint32_t> idx;
        Project(U, V, umin, umax, vmin, vmax, top, dmax, bottom, strength, verts, idx);
        e.indexCount = idx.size();
        std::copy(key, key + 8, e.key);
        e.haveKey = true;
        if (idx.empty()) continue;
        if (!e.mesh || idx.size() > e.cap) {
          if (e.mesh) rend->DestroyMesh(e.mesh);
          e.cap = std::max<size_t>(idx.size() * 2, 96);
          e.mesh = rend->CreateDynamicMesh(e.cap * 9 * sizeof(float), e.cap);
        }
        rend->UpdateDynamicMesh(e.mesh, verts.data(), verts.size() * sizeof(float), idx.data(), idx.size());
      }
      if (e.indexCount == 0) continue;
      rend->DrawMesh(e.mesh, e.tex, vp, 1.f, 1.f, 1.f, true);
    }
    // the shadows of casters gone for a while are freed
    for (auto it = cache_.begin(); it != cache_.end();) {
      if (frame_ - it->second.lastFrame > 120) {
        if (it->second.tex) rend->DestroyTexture(it->second.tex);
        if (it->second.mesh) rend->DestroyMesh(it->second.mesh);
        it = cache_.erase(it);
      } else {
        ++it;
      }
    }
  }

  void Clear(rhi::IRenderer* rend) {
    for (auto& [k, e] : cache_) {
      if (rend && e.tex) rend->DestroyTexture(e.tex);
      if (rend && e.mesh) rend->DestroyMesh(e.mesh);
    }
    cache_.clear();
    faceBox_.clear();
  }

 private:
  struct Entry {
    uint32_t tex = 0, mesh = 0;
    size_t cap = 0;
    int size = 0;
    std::vector<float> sig;
    uint64_t lastFrame = 0;
    // the projection the mesh holds: the volume it was built for, its index count
    float key[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    bool haveKey = false;
    size_t indexCount = 0;
  };
  struct Box {
    Vec3 lo, hi;
  };

  // the silhouette: the caster's triangles filled into the alpha of a black
  // texture, softened by one box blur (the bilinear look of the shadow texel)
  void Render(rhi::IRenderer* rend, const Caster& cs, Entry& e, int size, const Vec3& U, const Vec3& V, float umin,
              float umax, float vmin, float vmax) {
    std::vector<float> cov((size_t)size * size, 0.f);
    const float su = (float)size / (umax - umin), sv = (float)size / (vmax - vmin);
    for (const auto& p : cs.parts)
      for (size_t t = 0; t + 2 < p.icount; t += 3) {
        float x[3], y[3];
        bool ok = true;
        for (int k = 0; k < 3; k++) {
          const uint32_t vi = p.idx[t + k];
          if (vi >= p.count) { ok = false; break; }
          const float* v = p.verts + (size_t)vi * p.stride;
          const Vec3 w(v[0], v[1], v[2]);
          x[k] = (w.Dot(U) - umin) * su;
          y[k] = (w.Dot(V) - vmin) * sv;
        }
        if (!ok) continue;
        const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::fabs(area) < 1e-6f) continue;
        const int x0 = std::max(0, (int)std::floor(std::min({x[0], x[1], x[2]})));
        const int x1 = std::min(size - 1, (int)std::ceil(std::max({x[0], x[1], x[2]})));
        const int y0 = std::max(0, (int)std::floor(std::min({y[0], y[1], y[2]})));
        const int y1 = std::min(size - 1, (int)std::ceil(std::max({y[0], y[1], y[2]})));
        for (int py = y0; py <= y1; py++)
          for (int px = x0; px <= x1; px++) {
            const float cx = px + 0.5f, cy = py + 0.5f;
            const float w0 = (x[1] - cx) * (y[2] - cy) - (x[2] - cx) * (y[1] - cy);
            const float w1 = (x[2] - cx) * (y[0] - cy) - (x[0] - cx) * (y[2] - cy);
            const float w2 = (x[0] - cx) * (y[1] - cy) - (x[1] - cx) * (y[0] - cy);
            if ((w0 >= 0 && w1 >= 0 && w2 >= 0) || (w0 <= 0 && w1 <= 0 && w2 <= 0))
              cov[(size_t)py * size + px] = 1.f;
          }
      }
    ImageRgba img;
    img.w = img.h = size;
    img.pixels.assign((size_t)size * size * 4, 0);
    img.hasTransparency = true;
    for (int y = 0; y < size; y++)
      for (int x = 0; x < size; x++) {
        float s = 0.f;
        int n = 0;
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++) {
            const int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= size || yy >= size) continue;
            s += cov[(size_t)yy * size + xx];
            n++;
          }
        img.pixels[((size_t)y * size + x) * 4 + 3] = (uint8_t)(s / (float)n * 255.f);
      }
    // the same size: new texels in place (no new texture, no GPU wait)
    if (e.tex && e.size == size && rend->UpdateTexture(e.tex, img)) return;
    if (e.tex) rend->DestroyTexture(e.tex);
    e.tex = rend->CreateTexture(img);
    e.size = size;
  }

  void BuildFaceBoxes() {
    const XWorld& w = *world_;
    faceBox_.assign(w.faces.size(), Box{Vec3(1e30f, 1e30f, 1e30f), Vec3(-1e30f, -1e30f, -1e30f)});
    worldFaceEnd_ = w.models.empty() ? (int)w.faces.size() : w.models[0].firstFace + w.models[0].numFaces;
    for (size_t i = 0; i < w.faces.size(); i++)
      for (uint32_t vi : w.faces[i].verts)
        if (vi < w.vertices.size()) {
          const Vec3& p = w.vertices[vi];
          Box& b = faceBox_[i];
          b.lo = Vec3(std::min(b.lo.x, p.x), std::min(b.lo.y, p.y), std::min(b.lo.z, p.z));
          b.hi = Vec3(std::max(b.hi.x, p.x), std::max(b.hi.y, p.y), std::max(b.hi.z, p.z));
        }
    dispBox_.assign(w.dispTris.size(), Box{});
    for (size_t i = 0; i < w.dispTris.size(); i++) {
      const DispTri& t = w.dispTris[i];
      Box b{t.v[0], t.v[0]};
      for (const Vec3& p : t.v) {
        b.lo = Vec3(std::min(b.lo.x, p.x), std::min(b.lo.y, p.y), std::min(b.lo.z, p.z));
        b.hi = Vec3(std::max(b.hi.x, p.x), std::max(b.hi.y, p.y), std::max(b.hi.z, p.z));
      }
      dispBox_[i] = b;
    }
  }

  // the surfaces a shadow can lie on: drawn, opaque, not sky/water/tools
  bool Receives(int texinfo) const {
    if (texinfo < 0 || (size_t)texinfo >= world_->texinfos.size()) return false;
    const int f = world_->texinfos[(size_t)texinfo].flags;
    return (f & (0x2 | 0x4 | 0x8 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200)) == 0;
  }

  void Project(const Vec3& U, const Vec3& V, float umin, float umax, float vmin, float vmax, float top, float dfall,
               float bottom, float strength, std::vector<float>& out, std::vector<uint32_t>& idx) const {
    const XWorld& w = *world_;
    // the volume's box in the world
    Box vol{Vec3(1e30f, 1e30f, 1e30f), Vec3(-1e30f, -1e30f, -1e30f)};
    for (float u : {umin, umax})
      for (float v : {vmin, vmax})
        for (float d : {top, bottom}) {
          const Vec3 p = U * u + V * v + dir_ * d;
          vol.lo = Vec3(std::min(vol.lo.x, p.x), std::min(vol.lo.y, p.y), std::min(vol.lo.z, p.z));
          vol.hi = Vec3(std::max(vol.hi.x, p.x), std::max(vol.hi.y, p.y), std::max(vol.hi.z, p.z));
        }
    auto overlaps = [&](const Box& b) {
      return !(b.lo.x > vol.hi.x || b.hi.x < vol.lo.x || b.lo.y > vol.hi.y || b.hi.y < vol.lo.y ||
               b.lo.z > vol.hi.z || b.hi.z < vol.lo.z);
    };
    auto emit = [&](std::vector<Vec3> poly, const Vec3& n) {
      // the six planes of the volume (inside: value >= 0)
      struct Pl {
        Vec3 a;
        float b;
      };
      const Pl planes[6] = {{U, -umin}, {U * -1.f, umax}, {V, -vmin}, {V * -1.f, vmax}, {dir_, -top}, {dir_ * -1.f, bottom}};
      for (const Pl& pl : planes) {
        std::vector<Vec3> next;
        for (size_t i = 0; i < poly.size(); i++) {
          const Vec3& a = poly[i];
          const Vec3& b = poly[(i + 1) % poly.size()];
          const float da = a.Dot(pl.a) + pl.b, db = b.Dot(pl.a) + pl.b;
          if (da >= 0.f) next.push_back(a);
          if ((da >= 0.f) != (db >= 0.f)) next.push_back(a + (b - a) * (da / (da - db)));
        }
        poly.swap(next);
        if (poly.size() < 3) return;
      }
      const uint32_t base = (uint32_t)(out.size() / 9);
      for (const Vec3& p0 : poly) {
        const Vec3 p = p0 + n * 0.25f;  // off the surface (the decal epsilon)
        const float u = (p.Dot(U) - umin) / (umax - umin), v = (p.Dot(V) - vmin) / (vmax - vmin);
        const float d = p.Dot(dir_);
        const float fade = d <= dfall ? 1.f : std::clamp(1.f - (d - dfall) / (bottom - dfall), 0.f, 1.f);
        const float vert[9] = {p.x, p.y, p.z, u, v, 0.f, 0.f, 0.f, strength * fade};
        out.insert(out.end(), vert, vert + 9);
      }
      for (size_t i = 1; i + 1 < poly.size(); i++) {
        idx.push_back(base);
        idx.push_back(base + (uint32_t)i);
        idx.push_back(base + (uint32_t)i + 1);
      }
    };
    const int firstWorld = w.models.empty() ? 0 : w.models[0].firstFace;
    for (int i = firstWorld; i < worldFaceEnd_ && (size_t)i < w.faces.size(); i++) {
      const Face& f = w.faces[(size_t)i];
      if (f.dispinfo >= 0 || f.verts.size() < 3 || !overlaps(faceBox_[(size_t)i]) || !Receives(f.texinfo)) continue;
      if (f.planeIndex < 0 || (size_t)f.planeIndex >= w.planes.size()) continue;
      Vec3 n = w.planes[(size_t)f.planeIndex].normal;
      if (f.flipped) n = n * -1.f;
      if (n.Dot(dir_) > -0.1f) continue;  // turned away from the light
      std::vector<Vec3> poly;
      for (uint32_t vi : f.verts)
        if (vi < w.vertices.size()) poly.push_back(w.vertices[vi]);
      emit(std::move(poly), n);
    }
    for (size_t i = 0; i < w.dispTris.size(); i++) {
      const DispTri& t = w.dispTris[i];
      if (!overlaps(dispBox_[i]) || !Receives(t.texinfo)) continue;
      Vec3 n = (t.v[1] - t.v[0]).Cross(t.v[2] - t.v[0]);
      const float l = n.Length();
      if (l < 1e-6f) continue;
      n = n * (1.f / l);
      if (n.Dot(t.out) < 0.f) n = n * -1.f;
      if (n.Dot(dir_) > -0.1f) continue;
      emit({t.v[0], t.v[1], t.v[2]}, n);
    }
  }

  const XWorld* world_ = nullptr;
  Vec3 dir_ = Vec3(0.1f, 0.1f, -1.f) * (1.f / std::sqrt(1.02f));
  float dist_ = 50.f;
  Vec3 colour_ = Vec3(64.f, 64.f, 64.f);
  std::vector<Box> faceBox_, dispBox_;
  int worldFaceEnd_ = 0;
  std::map<const void*, Entry> cache_;
  uint64_t frame_ = 0;
};

}  // namespace xs::demo
