// xs_demo: pictures for the menus (a background and a logo), read from the game's
// own files: a material (VMT) names a base texture (VTF), decoded by the engine's
// material loader. The engine stores nothing of the game. Drawn as one quad through
// the same dynamic mesh path the text uses. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/pixels.hpp"
#include "xsource/rhi.hpp"
#include "xsource/source_materials.hpp"

namespace xs::demo {

class MenuArt {
 public:
  ~MenuArt() {
    if (tex_ && renderer_) renderer_->DestroyTexture(tex_);
  }

  // Loads the first material of `names` that the game has. dim scales the colours
  // (the lit path has no blending, so a dark backdrop is made dark in the picture).
  bool Load(xs::rhi::IRenderer* renderer, const xs::source::MaterialResolver& materials,
            const std::vector<std::string>& names, float dim) {
    for (const std::string& name : names) {
      ImageRgba img;
      if (!materials.LoadTexture(name, img)) continue;
      for (size_t i = 0; i + 3 < img.pixels.size(); i += 4)
        for (int c = 0; c < 3; c++)
          img.pixels[i + c] = (uint8_t)(img.pixels[i + c] * dim);
      renderer_ = renderer;
      tex_ = renderer->CreateTexture(img);
      w_ = (float)img.w;
      h_ = (float)img.h;
      name_ = name;
      if (!mesh_) mesh_ = renderer->CreateDynamicMesh(4 * kStride, 6 * sizeof(uint32_t));
      return tex_ != 0;
    }
    return false;
  }

  // drops the GPU texture when the game directory changes; the mesh is reused
  void Reset() {
    if (tex_ && renderer_) renderer_->DestroyTexture(tex_);
    tex_ = 0;
    w_ = h_ = 0.f;
    name_.clear();
  }

  bool Loaded() const { return tex_ != 0 && mesh_ != 0; }
  const std::string& Name() const { return name_; }
  float Width() const { return w_; }
  float Height() const { return h_; }

  // draws the picture at x, y, size w x h (pixels, origin top-left) on a screen of
  // screenW x screenH
  // u1/v1: the part of the texture shown (an unscaled VGUI ImagePanel shows
  // its texture 1:1 and clips it to the panel)
  void Draw(int screenW, int screenH, float x, float y, float w, float h, float u1 = 1.f,
            float v1 = 1.f) {
    if (!Loaded()) return;
    const float pts[4][4] = {{x, y, 0.f, 0.f}, {x + w, y, u1, 0.f},
                             {x + w, y + h, u1, v1}, {x, y + h, 0.f, v1}};
    std::vector<float> verts;
    for (const auto& p : pts) {
      verts.push_back(p[0]);
      verts.push_back(p[1]);
      verts.push_back(-1e-5f);  // in front of the world, behind the text
      verts.push_back(p[2]);
      verts.push_back(p[3]);
      verts.push_back(1.f);
      verts.push_back(1.f);
      verts.push_back(1.f);
      verts.push_back(0.f);
      verts.push_back(0.f);
    }
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    renderer_->UpdateDynamicMesh(mesh_, verts.data(), verts.size() * sizeof(float), idx, 6);
    Mat4 ortho;
    ortho.m[0] = 2.f / (float)screenW;
    ortho.m[5] = -2.f / (float)screenH;
    ortho.m[10] = 1.f;
    ortho.m[12] = -1.f;
    ortho.m[13] = 1.f;
    ortho.m[15] = 1.f;
    renderer_->DrawLitMesh(mesh_, tex_, 0, ortho);
  }

 private:
  static constexpr size_t kStride = 40;  // lit layout: pos3 uv2 colour3 lightmap2
  xs::rhi::IRenderer* renderer_ = nullptr;
  uint32_t tex_ = 0, mesh_ = 0;
  float w_ = 0.f, h_ = 0.f;
  std::string name_;
};

}  // namespace xs::demo
