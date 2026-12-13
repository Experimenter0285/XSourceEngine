// xsource: lightmap atlas (see lightmap.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/lightmap.hpp"

#include "xsource/threads.hpp"

#include <algorithm>
#include <cmath>

namespace xs::lightmap {

namespace {

constexpr float kLuxelSize = 16.f;  // world units per luxel (both engines)

// luxel extents of a face: Source stores them in the face
bool FaceExtents(const XWorld& w, const Face& f, int& mins0, int& mins1, int& w0, int& h0) {
  (void)w;
  if (f.ldrLightSize[0] < 0 || f.ldrLightSize[1] < 0) return false;
  mins0 = f.ldrLightmMins[0];
  mins1 = f.ldrLightmMins[1];
  w0 = f.ldrLightSize[0] + 1;
  h0 = f.ldrLightSize[1] + 1;
  return true;
}

// one luxel of a face's style-0 lightmap: RGB8 and the unclamped value
// i: the luxel index; a bumped face's bump lightmap b (1..3) follows the flat
// one, each numLuxels long (style 0)
bool Texel(const XWorld& w, const Face& f, int i, uint8_t rgb[3], bool hdr, float* g = nullptr) {
  const std::vector<uint8_t>& lm = hdr ? w.raw.lightingHDR : w.raw.lightingLDR;
  size_t off = (size_t)(hdr ? f.hdrLightofs : f.lightofs) + (size_t)i * 4;
  if (off + 4 > lm.size()) return false;
  // RGBExp32 to linear light: byte * 2^exponent / 255 (0..4, 1 = full). On the
  // way to the screen Source puts the light into gamma 2.2 at half scale, and the
  // shader doubles it: texel = 255 * 0.5 * L^(1/2.2), shown as L^(1/2.2) up to 2
  // (the SDK's BuildGammaTable / LinearToLightmap with overbright 2; code ours).
  const int exp = (int8_t)lm[off + 3];
  const float scale = std::ldexp(1.f, exp) / 255.f;
  for (int c = 0; c < 3; c++) {
    const float linear = lm[off + c] * scale;
    const float texel = 0.5f * std::pow(std::max(linear, 0.f), 1.f / 2.2f);
    rgb[c] = (uint8_t)std::clamp(texel * 255.f + 0.5f, 0.f, 255.f);
    if (g) g[c] = texel;
  }
  return true;
}

}  // namespace

bool BuildAtlas(const XWorld& world, Atlas& out, std::string* err, bool hdr) {
  out = Atlas{};
  // the HDR lighting (mat_hdr_level 2 on a map compiled with it), else the LDR one
  hdr = hdr && !world.raw.lightingHDR.empty();
  if (world.raw.lightingLDR.empty() && !hdr) {
    if (err) *err = "map has no lighting lump";
    return false;
  }
  out.faces.resize(world.faces.size());

  // the fill tasks: the packing below is serial (it decides the layout), the
  // luxel copy of every face is not (Build 0023: one job per face, each writing
  // its own rectangle of a page)
  struct FillJob {
    size_t face;
    int page, x, y, w, h;
    bool bumped;
  };
  std::vector<FillJob> jobs;

  // shelf packer over pages of kPageSize; faces are placed in input order
  int curPage = -1, shelfY = 0, shelfH = 0, cursorX = 0;
  auto newPage = [&]() {
    ImageRgba img;
    img.w = img.h = Atlas::kPageSize;
    // default texel = 128: the shader doubles it, so unlit blocks render at 1.0
    img.pixels.assign((size_t)Atlas::kPageSize * Atlas::kPageSize * 4, 128);
    for (size_t i = 3; i < img.pixels.size(); i += 4) img.pixels[i] = 255;
    out.pages.push_back(std::move(img));
    if (hdr) {  // the unclamped twin page: 0.5 (doubled: 1.0) by default, alpha 1
      std::vector<uint16_t> half((size_t)Atlas::kPageSize * Atlas::kPageSize * 4, FloatToHalf(0.5f));
      for (size_t i = 3; i < half.size(); i += 4) half[i] = FloatToHalf(1.f);
      out.halfPages.push_back(std::move(half));
    }
    curPage = (int)out.pages.size() - 1;
    shelfY = 0;
    shelfH = 0;
    cursorX = 0;
  };
  newPage();

  for (size_t fi = 0; fi < world.faces.size(); fi++) {
    const Face& f = world.faces[fi];
    FaceSlot& slot = out.faces[fi];
    if ((hdr ? f.hdrLightofs : f.lightofs) < 0 || f.styles[0] == 255) continue;  // unlit: slot stays page -1
    int mins0 = 0, mins1 = 0, w = 0, h = 0;
    if (!FaceExtents(world, f, mins0, mins1, w, h)) continue;
    const bool bumped = f.texinfo >= 0 && (size_t)f.texinfo < world.texinfos.size() &&
                        (world.texinfos[(size_t)f.texinfo].flags & 0x800) != 0;  // SURF_BUMPLIGHT
    const int span = bumped ? w * 4 : w;
    if (w <= 0 || h <= 0 || span > Atlas::kPageSize || h > Atlas::kPageSize) continue;

    // advance to a new shelf, then to a new page, when the block does not fit
    if (cursorX + span > Atlas::kPageSize) {
      shelfY += shelfH;
      shelfH = 0;
      cursorX = 0;
    }
    if (shelfY + h > Atlas::kPageSize) newPage();
    if (cursorX + span > Atlas::kPageSize) continue;

    slot.page = curPage;
    slot.x = cursorX;
    slot.y = shelfY;
    slot.w = w;
    slot.h = h;
    slot.minLuxelS = mins0;
    slot.minLuxelT = mins1;
    slot.bumped = bumped;
    cursorX += span;
    shelfH = std::max(shelfH, h);
    jobs.push_back({fi, curPage, slot.x, slot.y, w, h, bumped});
  }
  // the pages are final: the workers fill their own rectangles in parallel
  const auto fillOne = [&](const FillJob& j) {
    const Face& f = world.faces[j.face];
    ImageRgba& page = out.pages[(size_t)j.page];
    uint16_t* half = hdr ? out.halfPages[(size_t)j.page].data() : nullptr;
    // a face whose data is cut short keeps white for the rest
    for (int b = 0; b < (j.bumped ? 4 : 1); b++)
      for (int y = 0; y < j.h; y++) {
        for (int x = 0; x < j.w; x++) {
          const int i = b * j.w * j.h + y * j.w + x;
          uint8_t rgb[3];
          float g[3];
          if (!Texel(world, f, i, rgb, hdr, g)) break;
          const size_t at = 4 * ((size_t)(j.y + y) * Atlas::kPageSize + j.x + b * j.w + x);
          uint8_t* d = page.pixels.data() + at;
          d[0] = rgb[0]; d[1] = rgb[1]; d[2] = rgb[2]; d[3] = 255;
          if (half) {
            half[at + 0] = FloatToHalf(g[0]);
            half[at + 1] = FloatToHalf(g[1]);
            half[at + 2] = FloatToHalf(g[2]);
          }
        }
      }
  };
  xs::threads::ParallelFor(jobs.size(), [&](size_t i) { fillOne(jobs[i]); });
  if (out.pages.size() == 1) {
    bool anyLit = false;
    for (const FaceSlot& s : out.faces) anyLit = anyLit || s.page >= 0;
    if (!anyLit) {
      if (err) *err = "no lit faces";
      return false;
    }
  }
  return true;
}

bool AtlasUV(const XWorld& world, const Atlas& atlas, int faceIndex, const Vec3& p,
             float& u, float& v) {
  if (faceIndex < 0 || (size_t)faceIndex >= atlas.faces.size()) return false;
  const FaceSlot& s = atlas.faces[(size_t)faceIndex];
  if (s.page < 0) return false;
  const Face& f = world.faces[(size_t)faceIndex];
  float ls, lt;  // luxel coordinates of the point
  {
    if (f.texinfo < 0 || f.texinfo >= (int32_t)world.texinfos.size()) return false;
    const TexInfo& ti = world.texinfos[(size_t)f.texinfo];
    ls = ti.lmvecs[0][0] * p.x + ti.lmvecs[0][1] * p.y + ti.lmvecs[0][2] * p.z + ti.lmvecs[0][3];
    lt = ti.lmvecs[1][0] * p.x + ti.lmvecs[1][1] * p.y + ti.lmvecs[1][2] * p.z + ti.lmvecs[1][3];
  }
  // centre of the luxel: +0.5 texel, clamped into the block
  float lx = std::clamp(ls - (float)s.minLuxelS + 0.5f, 0.5f, (float)s.w - 0.5f);
  float ly = std::clamp(lt - (float)s.minLuxelT + 0.5f, 0.5f, (float)s.h - 0.5f);
  u = ((float)s.x + lx) / (float)Atlas::kPageSize;
  v = ((float)s.y + ly) / (float)Atlas::kPageSize;
  return true;
}

bool AtlasUVLuxel(const Atlas& atlas, int faceIndex, float luxS, float luxT, float& u, float& v) {
  if (faceIndex < 0 || (size_t)faceIndex >= atlas.faces.size()) return false;
  const FaceSlot& s = atlas.faces[(size_t)faceIndex];
  if (s.page < 0) return false;
  const float lx = std::clamp(luxS, 0.5f, (float)s.w - 0.5f);
  const float ly = std::clamp(luxT, 0.5f, (float)s.h - 0.5f);
  u = ((float)s.x + lx) / (float)Atlas::kPageSize;
  v = ((float)s.y + ly) / (float)Atlas::kPageSize;
  return true;
}

float BumpOffsetU(const Atlas& atlas, int faceIndex) {
  if (faceIndex < 0 || (size_t)faceIndex >= atlas.faces.size()) return 0.f;
  const FaceSlot& s = atlas.faces[(size_t)faceIndex];
  return s.page >= 0 && s.bumped ? (float)s.w / (float)Atlas::kPageSize : 0.f;
}

}  // namespace xs::lightmap
