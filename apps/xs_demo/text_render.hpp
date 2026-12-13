// xs_demo: text drawing for the HUD, console and menus. FreeType rasterizes
// glyphs on demand into one alpha atlas; every string becomes quads in a dynamic
// mesh drawn through the 2D pass (transparent blend, colour is the vertex
// rgba). Text is positioned in window pixels, origin top-left. Scheme fonts
// (platform_ui) add a blur and scanlines for the glow digit faces.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/pixels.hpp"
#include "xsource/rhi.hpp"

namespace xs::text {

// the scheme font's cosmetics (clientscheme Fonts entries)
struct FontOptions {
  int blur = 0;       // "blur": the alpha spreads softly (a box blur in Source)
  int scanlines = 0;  // "scanlines": every Nth row dims (the HUD glow digits)
  bool dropShadow = false;  // "dropshadow": a black copy 1 px down-right
  bool outline = false;     // "outline": a 1 px black ring round the glyph
  // the vgui Linux font's size fit: the cell (ascent of 'Ó' + the bbox
  // descent + the effects) is searched to equal the requested tall
  bool sourceMetrics = true;
};

class TextRenderer {
 public:
  TextRenderer() = default;
  ~TextRenderer() { Shutdown(); }
  TextRenderer(const TextRenderer&) = delete;
  TextRenderer& operator=(const TextRenderer&) = delete;

  // fontFile: any TrueType/OpenType file with Unicode coverage; pixelSize: glyph height in px
  bool Init(xs::rhi::IRenderer* renderer, const std::string& fontFile, int pixelSize,
            std::string* err = nullptr, const FontOptions& opts = {}) {
    Reset(renderer);
    if (FT_Init_FreeType(&lib_) != 0) return Fail(err, "FreeType init failed");
    if (FT_New_Face(lib_, fontFile.c_str(), 0, &face_) != 0)
      return Fail(err, "cannot open font " + fontFile);
    return AfterFaceLoad(pixelSize, opts, err);
  }

  // games may keep fonts inside VPKs: a memory face of the mounted bytes
  // (the face keeps the buffer pointer, so the bytes are owned here)
  bool InitWithBytes(xs::rhi::IRenderer* renderer, const std::vector<uint8_t>& data,
                     int pixelSize, std::string* err = nullptr,
                     const FontOptions& opts = {}) {
    Reset(renderer);
    if (data.size() < 8) return Fail(err, "cannot rasterize the font bytes");
    if (FT_Init_FreeType(&lib_) != 0) return Fail(err, "FreeType init failed");
    bytes_ = data;  // the FreeType face points at its buffer for its lifetime
    if (FT_New_Memory_Face(lib_, bytes_.data(), (FT_Long)bytes_.size(), 0, &face_) != 0)
      return Fail(err, "cannot rasterize the font bytes");
    return AfterFaceLoad(pixelSize, opts, err);
  }

  // a second Init (a new size after a resize) drops the old face and glyphs;
  // the dynamic mesh is kept, the atlas texture is replaced on upload
  void Reset(xs::rhi::IRenderer* renderer) {
    Shutdown();
    renderer_ = renderer;
    glyphs_.clear();
    quads_.clear();
  }

  void Shutdown() {
    if (face_) FT_Done_Face(face_), face_ = nullptr;
    if (lib_) FT_Done_FreeType(lib_), lib_ = nullptr;
  }

  float LineHeight() const { return lineHeight_; }
  int PixelSize() const { return pixelSize_; }

  // width of a UTF-8 string in pixels
  float Width(const std::string& s) {
    float w = 0.f;
    for (uint32_t cp : Decode(s)) w += Glyph(cp).advance;
    return w;
  }

  // queue a string; drawn by Flush(). (x, y) is the top-left of the line
  // clipTop/clipBottom: only the rows between them are drawn (DrawSelfCropped of a
  // font icon: the HUD's vertical progress bars)
  void Add(const std::string& s, float x, float y, float r, float g, float b, float a = 1.f,
           float clipTop = -1e9f, float clipBottom = 1e9f) {
    float pen = x;
    for (uint32_t cp : Decode(s)) {
      const GlyphInfo gi = Glyph(cp);  // may grow the atlas
      if (gi.w > 0 && quads_.size() < kMaxQuads) {
        Quad q;
        q.x0 = pen + gi.left;
        q.y0 = y + ascender_ - gi.top;
        q.x1 = q.x0 + gi.w;
        q.y1 = q.y0 + gi.h;
        q.u0 = gi.u0; q.v0 = gi.v0; q.u1 = gi.u1; q.v1 = gi.v1;
        q.r = r; q.g = g; q.b = b; q.a = a;
        if (q.y0 < clipTop) {
          q.v0 += (q.v1 - q.v0) * (clipTop - q.y0) / (q.y1 - q.y0);
          q.y0 = clipTop;
        }
        if (q.y1 > clipBottom) {
          q.v1 -= (q.v1 - q.v0) * (q.y1 - clipBottom) / (q.y1 - q.y0);
          q.y1 = clipBottom;
        }
        if (q.y1 > q.y0) quads_.push_back(q);
      }
      pen += gi.advance;
    }
  }

  // solid rectangle (for panels), drawn in queue order like text
  void AddRect(float x, float y, float w, float h, float r, float g, float b, float a = 1.f) {
    if (quads_.size() >= kMaxQuads) return;
    Quad q;
    q.x0 = x; q.y0 = y; q.x1 = x + w; q.y1 = y + h;
    q.u0 = q.u1 = solidU_;
    q.v0 = q.v1 = solidV_;
    q.r = r; q.g = g; q.b = b; q.a = a;
    quads_.push_back(q);
  }

  // draws everything queued this frame in a screen of width x height pixels.
  // additive: Source's BG_ADDITIVE quads (glow), drawn against the frame's
  // colours, otherwise the normal transparent blend.
  void Flush(int screenW, int screenH, bool additive = false) {
    if (quads_.empty() || !dyn_) {
      quads_.clear();
      return;
    }
    if (atlasDirty_) UploadAtlas();

    std::vector<float> verts;
    std::vector<uint32_t> idx;
    verts.reserve(quads_.size() * 4 * 8);
    for (const Quad& q : quads_) {
      const uint32_t base = (uint32_t)(verts.size() / 8);
      const float pts[4][4] = {{q.x0, q.y0, q.u0, q.v0}, {q.x1, q.y0, q.u1, q.v0},
                               {q.x1, q.y1, q.u1, q.v1}, {q.x0, q.y1, q.u0, q.v1}};
      for (const auto& p : pts) {
        verts.push_back(p[0]); verts.push_back(p[1]);                       // pos (pixels)
        verts.push_back(p[2]); verts.push_back(p[3]);                       // uv
        verts.push_back(q.r); verts.push_back(q.g);
        verts.push_back(q.b); verts.push_back(q.a);                         // rgba
      }
      idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
      idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 3);
    }
    renderer_->UpdateDynamicMesh(dyn_, verts.data(), verts.size() * sizeof(float), idx.data(),
                                 idx.size());

    Mat4 ortho;
    const float W = (float)screenW, H = (float)screenH;
    ortho.m[0] = 2.f / W;
    ortho.m[5] = -2.f / H;
    ortho.m[10] = 1.f;
    ortho.m[12] = -1.f;
    ortho.m[13] = 1.f;
    ortho.m[15] = 1.f;
    renderer_->Draw2DMesh(dyn_, atlasTex_, ortho, additive);
    quads_.clear();
  }

 private:
  // shared tail of both Init overloads
  bool AfterFaceLoad(int pixelSize, const FontOptions& opts, std::string* err) {
    opts_ = opts;
    pixelSize_ = pixelSize;
    FitSize(pixelSize);
    atlasW_ = atlasH_ = 1024;
    atlas_.assign((size_t)atlasW_ * atlasH_ * 4, 0);
    for (size_t i = 0; i < atlas_.size(); i += 4) atlas_[i] = atlas_[i + 1] = atlas_[i + 2] = 255;
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 4; x++) atlas_[4 * ((size_t)y * atlasW_ + x) + 3] = 255;
    solidU_ = solidV_ = 2.f / atlasW_;  // centre of the solid block
    shelfX_ = 5;  // glyphs start after the solid block
    shelfY_ = 0;
    shelfH_ = 4;

    atlasDirty_ = true;
    if (!dyn_)
      dyn_ = renderer_->CreateDynamicMesh(kMaxQuads * 4 * kStride, kMaxQuads * 6 * sizeof(uint32_t));
    return dyn_ != 0 || Fail(err, "no dynamic mesh");
  }

  // CLinuxFont::CreateFromMemory's size search (сверено с vgui_surfacelib,
  // код свой): FreeType pixel sizes step down (or up, when the first try is
  // short) until the cell height ascent + descent + the effects' pad is at
  // most the scheme's tall. The ascent is the larger of the size metrics'
  // ascender and the bitmap top of 'Ó' (U+00D3), the descent the bbox's yMin.
  // The glyphs then sit in the cell at ascent - bitmap_top: the HUD digits'
  // height on screen depends on exactly this.
  void FitSize(int tall) {
    const int fx = (opts_.dropShadow ? 1 : 0) + (opts_.outline ? 2 : 0);
    if (!opts_.sourceMetrics || !FT_IS_SCALABLE(face_)) {
      FT_Set_Pixel_Sizes(face_, 0, tall);
      ascender_ = (float)(face_->size->metrics.ascender >> 6);
      lineHeight_ = (float)(face_->size->metrics.height >> 6);
      return;
    }
    int req = tall, inc = -1;
    bool first = true;
    int ascent = 0, height = 0;
    for (int guard = 0; guard < 256; guard++) {
      if (FT_Set_Pixel_Sizes(face_, 0, (FT_UInt)std::max(1, req)) != 0) break;
      FT_Pos asc = face_->size->metrics.ascender;
      const FT_Pos desc = FT_MulFix(face_->bbox.yMin, face_->size->metrics.y_scale);
      if (FT_Load_Char(face_, 0xd3, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) == 0) {
        const FT_GlyphSlot sl = face_->glyph;
        const FT_Pos top = (FT_Pos)sl->bitmap_top * 64;
        if (top > asc) asc = top;
        else if (!sl->bitmap.rows || !sl->bitmap.width)
          asc = FT_MulFix(face_->bbox.yMax, face_->size->metrics.y_scale);
      }
      ascent = (int)(asc >> 6);
      height = (int)((asc - desc + (FT_Pos)fx * 64) >> 6);
      if (height == tall || height < 7 || req <= 1) break;
      if (first) {
        first = false;
        if (height < tall) inc = +1;
      } else if (inc > 0) {
        if (height > tall) inc = -1;
      } else if (height <= tall) {
        break;
      }
      req += inc;
    }
    ascender_ = (float)ascent;
    lineHeight_ = (float)height;
  }

  static constexpr size_t kStride = 32;  // Mesh2DLayout: pos2 uv2 rgba
  static constexpr size_t kMaxQuads = 4096;

  struct GlyphInfo {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float left = 0, top = 0, w = 0, h = 0, advance = 0;
  };
  struct Quad {
    float x0, y0, x1, y1, u0, v0, u1, v1, r, g, b, a = 1.f;
  };

  static bool Fail(std::string* err, const std::string& msg) {
    if (err) *err = msg;
    return false;
  }

  // UTF-8 to code points (invalid bytes become '?')
  static std::vector<uint32_t> Decode(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
      const unsigned char c = (unsigned char)s[i];
      uint32_t cp = '?';
      size_t n = 1;
      if (c < 0x80) { cp = c; n = 1; }
      else if ((c >> 5) == 0x6 && i + 1 < s.size()) { cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu); n = 2; }
      else if ((c >> 4) == 0xE && i + 2 < s.size())
        { cp = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu); n = 3; }
      else if ((c >> 3) == 0x1E && i + 3 < s.size())
        { cp = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu); n = 4; }
      out.push_back(cp);
      i += n;
    }
    return out;
  }

  GlyphInfo Glyph(uint32_t cp) {
    auto it = glyphs_.find(cp);
    if (it != glyphs_.end()) return it->second;
    GlyphInfo gi;
    if (!face_ || FT_Load_Char(face_, cp, FT_LOAD_RENDER) != 0) {
      glyphs_[cp] = gi;
      return gi;
    }
    const FT_GlyphSlot slot = face_->glyph;
    gi.advance = (float)(slot->advance.x >> 6);
    const FT_Bitmap& bm = slot->bitmap;
    gi.left = (float)slot->bitmap_left;
    gi.top = (float)slot->bitmap_top;
    // the glyph cell in RGBA (white ink, alpha = coverage), padded for the
    // effects; then, in the vgui font's order: drop shadow, outline,
    // gaussian blur, scanlines (FontEffects, сверено, код свой)
    const int blur = std::max(0, opts_.blur);
    const int ol = opts_.outline ? 1 : 0, sh = opts_.dropShadow ? 1 : 0;
    const int pad = blur + ol;
    const int outW = (int)bm.width + 2 * pad + sh;
    const int outH = (int)bm.rows + 2 * pad + sh;
    std::vector<uint8_t> px((size_t)std::max(0, outW) * std::max(0, outH) * 4, 0);
    for (unsigned row = 0; row < bm.rows; row++)
      for (unsigned col = 0; col < bm.width; col++) {
        int cov = 0;
        if (bm.pixel_mode == FT_PIXEL_MODE_MONO)
          cov = (bm.buffer[row * bm.pitch + (col >> 3)] & (0x80 >> (col & 7))) ? 255 : 0;
        else if (bm.num_grays > 1)
          cov = bm.buffer[row * bm.pitch + col] * 255 / (bm.num_grays - 1);
        uint8_t* d = &px[4 * ((size_t)(row + pad) * outW + col + pad)];
        d[0] = d[1] = d[2] = 255;
        d[3] = (uint8_t)cov;
      }
    if (sh)
      for (int y = outH - 1; y >= 1; y--)
        for (int x = outW - 1; x >= 1; x--) {
          uint8_t* d = &px[4 * ((size_t)y * outW + x)];
          if (d[3] == 0) {
            d[0] = d[1] = d[2] = 0;
            d[3] = px[4 * ((size_t)(y - 1) * outW + x - 1) + 3];
          }
        }
    if (ol)
      for (int y = 0; y < outH; y++)
        for (int x = 0; x < outW; x++) {
          uint8_t* d = &px[4 * ((size_t)y * outW + x)];
          if (d[3] != 0) continue;
          for (int oy = -1; oy <= 1; oy++)
            for (int ox = -1; ox <= 1; ox++) {
              const int tx = x + ox, ty = y + oy;
              if ((!ox && !oy) || tx < 0 || ty < 0 || tx >= outW || ty >= outH) continue;
              const uint8_t* t = &px[4 * ((size_t)ty * outW + tx)];
              if (t[0] && t[1] && t[2] && t[3]) { d[0] = d[1] = d[2] = 0; d[3] = 255; }
            }
        }
    if (blur > 0) {
      // the vgui gaussian: sigma 0.683 * blur, the raw (unnormalised) weights
      const int n = 2 * blur + 1;
      std::vector<float> w((size_t)n);
      const double sigma = 0.683 * blur;
      for (int i = 0; i < n; i++) {
        const int v = i - blur;
        w[(size_t)i] = (float)((1.0 / std::sqrt(2 * 3.14 * sigma * sigma)) *
                               std::pow(2.7, -1.0 * (v * v) / (2 * sigma * sigma)));
      }
      for (int pass = 0; pass < 2; pass++) {
        const std::vector<uint8_t> src = px;
        for (int y = 0; y < outH; y++)
          for (int x = 0; x < outW; x++) {
            float acc = 0.f;
            for (int k = -blur; k <= blur; k++) {
              const int sx = pass == 0 ? x + k : x, sy = pass == 0 ? y : y + k;
              if (sx < 0 || sy < 0 || sx >= outW || sy >= outH) continue;
              acc += w[(size_t)(k + blur)] * (float)src[4 * ((size_t)sy * outW + sx) + 3];
            }
            uint8_t* d = &px[4 * ((size_t)y * outW + x)];
            const uint8_t al = (uint8_t)std::clamp((int)acc, 0, 255);
            d[0] = d[1] = d[2] = al > 0 ? 255 : 0;
            d[3] = al;
          }
      }
    }
    if (opts_.scanlines > 1) {
      // the rows counted from the cell's top (the ascent line); every row but
      // each Nth keeps 70% of its colour
      const int cellTop = (int)ascender_ - ((int)slot->bitmap_top + pad);
      for (int y = 0; y < outH; y++) {
        const int cy = cellTop + y;
        if (((cy % opts_.scanlines) + opts_.scanlines) % opts_.scanlines == 0) continue;
        for (int x = 0; x < outW; x++) {
          uint8_t* d = &px[4 * ((size_t)y * outW + x)];
          d[0] = (uint8_t)(d[0] * 0.7f); d[1] = (uint8_t)(d[1] * 0.7f); d[2] = (uint8_t)(d[2] * 0.7f);
        }
      }
    }
    gi.w = (float)outW;
    gi.h = (float)outH;
    gi.left -= (float)pad;
    gi.top += (float)pad;
    if (outW > 0 && outH > 0) {
      // shelf packing into the atlas; a full atlas keeps the glyph empty
      if (shelfX_ + outW + 1 > atlasW_) {
        shelfY_ += shelfH_ + 1;
        shelfX_ = 0;
        shelfH_ = 0;
      }
      if (shelfY_ + outH + 1 > atlasH_) {
        glyphs_[cp] = gi;
        return gi;
      }
      for (int row = 0; row < outH; row++)
        for (int col = 0; col < outW; col++) {
          const size_t dst = 4 * ((size_t)(shelfY_ + row) * atlasW_ + shelfX_ + col);
          const uint8_t* sp = &px[4 * ((size_t)row * outW + col)];
          // an empty texel stays white (the bilinear edge fades to the ink)
          if (sp[3] == 0) continue;
          atlas_[dst] = sp[0]; atlas_[dst + 1] = sp[1]; atlas_[dst + 2] = sp[2];
          atlas_[dst + 3] = sp[3];
        }
      gi.u0 = (float)shelfX_ / atlasW_;
      gi.v0 = (float)shelfY_ / atlasH_;
      gi.u1 = (float)(shelfX_ + outW) / atlasW_;
      gi.v1 = (float)(shelfY_ + outH) / atlasH_;
      shelfX_ += outW + 1;
      if (outH > shelfH_) shelfH_ = outH;
      atlasDirty_ = true;
    }
    glyphs_[cp] = gi;
    return gi;
  }

  void UploadAtlas() {
    ImageRgba img;
    img.w = atlasW_;
    img.h = atlasH_;
    img.pixels = atlas_;
    img.hasTransparency = true;
    if (atlasTex_ && atlasTexW_ == atlasW_ && atlasTexH_ == atlasH_ && renderer_->UpdateTexture(atlasTex_, img)) {
      atlasDirty_ = false;
      return;
    }
    atlasTexW_ = atlasW_;
    atlasTexH_ = atlasH_;
    const uint32_t fresh = renderer_->CreateTexture(img);
    if (atlasTex_) renderer_->DestroyTexture(atlasTex_);
    atlasTex_ = fresh;
    atlasDirty_ = false;
  }

  xs::rhi::IRenderer* renderer_ = nullptr;
  int atlasTexW_ = 0, atlasTexH_ = 0;  // the size the atlas texture was made with
  FT_Library lib_ = nullptr;
  FT_Face face_ = nullptr;
  std::vector<uint8_t> bytes_;  // the memory face's backing store
  FontOptions opts_;
  int pixelSize_ = 16;
  float lineHeight_ = 0, ascender_ = 0;
  int atlasW_ = 0, atlasH_ = 0, shelfX_ = 0, shelfY_ = 0, shelfH_ = 0;
  std::vector<uint8_t> atlas_;
  bool atlasDirty_ = false;
  uint32_t atlasTex_ = 0;
  float solidU_ = 0.f, solidV_ = 0.f;
  uint32_t dyn_ = 0;
  std::map<uint32_t, GlyphInfo> glyphs_;
  std::vector<Quad> quads_;
};

}  // namespace xs::text
