// xsource: BSP v17-v21 (Source) loader
// Format: "VBSP" brush BSP, publicly documented (Valve Developer Community);
// field layouts checked against the public format notes and the Source SDK 2013 (facts only; no SDK code is copied).
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "xsource/compression.hpp"
#include "xsource/io.hpp"
#include "xsource/xworld.hpp"

namespace xs {

namespace {

constexpr uint32_t kIdent = 0x50534256;   // 'V','B','S','P' as little-endian int
constexpr int kMinVersion = 17;
constexpr int kMaxVersion = 21;
constexpr size_t kNumLumps = 64;
constexpr size_t kLumpStride = 16;        // fileofs, filelen, version, uncompressedSize
constexpr size_t kMaxSaneCount = 1 << 24;

enum SourceLumps {
  S_ENTITIES = 0, S_PLANES = 1, S_TEXDATA = 2, S_VERTEXES = 3, S_VISIBILITY = 4,
  S_NODES = 5, S_TEXINFO = 6, S_FACES = 7, S_LIGHTING = 8, S_LEAFS = 10,
  S_FACEIDS = 11, S_EDGES = 12, S_SURFEDGES = 13, S_MODELS = 14,
  S_BRUSHES = 18, S_BRUSHSIDES = 19, S_AREAS = 20, S_AREAPORTALS = 21,
  S_DISPINFO = 26, S_DISP_VERTS = 33, S_CUBEMAPS = 42,
  S_TEXDATA_STRING_DATA = 43, S_TEXDATA_STRING_TABLE = 44,
  S_LIGHTING_HDR = 53, S_FACES_HDR = 58,
  S_LEAF_AMBIENT_INDEX_HDR = 51, S_LEAF_AMBIENT_INDEX = 52,
  S_LEAF_AMBIENT_LIGHTING_HDR = 55, S_LEAF_AMBIENT_LIGHTING = 56,
};

struct LumpRef {
  uint32_t ofs = 0, len = 0;
  int32_t ver = 0, uncompressedSize = 0; // v20+: uncompressedSize>0 => LZMA
  const uint8_t* ptr = nullptr;
};

std::string BoundedZString(const uint8_t* base, size_t limit, uint32_t ofs) {
  std::string s;
  if (ofs < limit)
    for (size_t i = ofs; i < limit && base[i]; i++) s.push_back((char)base[i]);
  return s;
}

bool BuildWinding(const std::vector<Edge>& edges, const std::vector<int32_t>& surfEdges,
                  int32_t firstEdge, int32_t numEdges, std::vector<uint32_t>& out,
                  size_t numVerts) {
  out.clear();
  if (numEdges < 3 || firstEdge < 0) return false;
  size_t n = (size_t)firstEdge + (size_t)numEdges;
  if (n > surfEdges.size()) return false;
  for (size_t i = (size_t)firstEdge; i < n; i++) {
    int32_t si = surfEdges[i];
    size_t ei = si >= 0 ? (size_t)si : (size_t)(-(int64_t)si);
    if (ei >= edges.size()) return false;
    uint32_t v = si >= 0 ? edges[ei].v[0] : edges[ei].v[1];
    if (v >= numVerts) return false;
    out.push_back(v);
  }
  return true;
}

} // namespace

// ColorRGBExp32 (r, g, b, signed exponent) of an ambient cube to a linear colour
// with 1 = full light: byte * 2^exp. (Lightmap luxels use the same encoding on a
// 0..255 scale; the ambient samples of the shipped maps sit on 0..1: their mean
// is about 1/255 of the luxels' and matches the baked prop colours byte/255.)
static Vec3 RgbExpToLinear(const uint8_t* c) {
  const float k = std::ldexp(1.f, (int8_t)c[3]);
  return Vec3(c[0] * k, c[1] * k, c[2] * k);
}

bool LoadBspSource(const std::vector<uint8_t>& file, XWorld& out, std::string& error) {
  auto fail = [&](const std::string& m) { error = "vbsp: " + m; return false; };

  if (file.size() < 8 + kNumLumps * kLumpStride + 4) return fail("file too small");
  if (io::u32at(file.data()) != kIdent) return fail("bad ident (expected VBSP)");
  int32_t version = io::s32at(file.data() + 4);
  if (version < kMinVersion || version > kMaxVersion)
    return fail("unsupported VBSP version " + std::to_string(version));

  switch (version) {
    case 17: out.format = WorldFormat::Source17; break;
    case 18: out.format = WorldFormat::Source18; break;
    case 19: out.format = WorldFormat::Source19; break;
    case 20: out.format = WorldFormat::Source20; break;
    case 21: out.format = WorldFormat::Source21; break;
    default: out.format = WorldFormat::Unknown; break;
  }
  out.version = version;
  out.mapRevision = io::s32at(file.data() + 8 + kNumLumps * kLumpStride);

  LumpRef lumps[kNumLumps];
  for (size_t i = 0; i < kNumLumps; i++) {
    const uint8_t* p = file.data() + 8 + i * kLumpStride;
    lumps[i].ofs = io::u32at(p);
    lumps[i].len = io::u32at(p + 4);
    lumps[i].ver = io::s32at(p + 8);
    lumps[i].uncompressedSize = io::s32at(p + 12);
    if ((size_t)lumps[i].ofs + lumps[i].len <= file.size())
      lumps[i].ptr = file.data() + lumps[i].ofs;
  }
  // v20+ marks compressed lumps with the fourth header int. Source wraps them
  // in its LZMA header; decode once and let every reader see the plain bytes.
  std::vector<std::vector<uint8_t>> decoded(kNumLumps);
  for (size_t i = 0; i < kNumLumps; i++) {
    LumpRef& s = lumps[i];
    if (version < 20 || s.uncompressedSize <= 0) continue;
    if (!s.ptr) return fail("compressed lump out of range (" + std::to_string(i) + ")");
    std::string cerr;
    if (!compress::LzmaSource(s.ptr, s.len, decoded[i], &cerr))
      return fail("compressed lump " + std::to_string(i) + ": " + cerr);
    s.ptr = decoded[i].data();
    s.len = (uint32_t)decoded[i].size();
    s.uncompressedSize = 0;
  }
  auto lumpRow = [&](int lump, size_t stride, size_t& count) -> const uint8_t* {
    const LumpRef& s = lumps[lump];
    if (!s.ptr || stride == 0) return nullptr;
    if (s.len % stride != 0) return nullptr;
    count = s.len / stride;
    if (count == 0 || count > kMaxSaneCount) return nullptr;
    return s.ptr;
  };
  auto rawLump = [&](int lump) -> const uint8_t* {
    const LumpRef& s = lumps[lump];
    return s.ptr;
  };

  // --- planes (20) ---
  { size_t n; const uint8_t* p = lumpRow(S_PLANES, 20, n);
    if (!p) return fail("bad planes lump");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = p + i * 20;
      Plane pl;
      pl.normal = Vec3(io::f32at(r), io::f32at(r + 4), io::f32at(r + 8));
      pl.dist = io::f32at(r + 12);
      pl.type = io::s32at(r + 16);
      out.planes.push_back(pl);
    }
  }
  // --- texdata (32) + string tables (43/44) ---
  {
    size_t tn;
    if (const uint8_t* tdp = lumpRow(S_TEXDATA, 32, tn)) {
      for (size_t i = 0; i < tn; i++)
        out.texdataNameIds.push_back(io::s32at(tdp + i * 32 + 12));
    }
    if (const uint8_t* sd = rawLump(S_TEXDATA_STRING_DATA)) {
      size_t dl = lumps[S_TEXDATA_STRING_DATA].len;
      size_t tbl;
      if (const uint8_t* st = lumpRow(S_TEXDATA_STRING_TABLE, 4, tbl)) {
        for (size_t i = 0; i < tbl; i++)
          out.stringTableResolution.push_back(
              BoundedZString(sd, dl, io::u32at(st + i * 4)));
      }
    }
  }
  // --- vertices (12) ---
  { size_t n; const uint8_t* p = lumpRow(S_VERTEXES, 12, n);
    if (!p) return fail("bad vertexes lump");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = p + i * 12;
      out.vertices.push_back(Vec3(io::f32at(r), io::f32at(r + 4), io::f32at(r + 8)));
    }
  }
  // --- edges (4) ---
  { size_t n; const uint8_t* p = lumpRow(S_EDGES, 4, n);
    if (!p) return fail("bad edges lump");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = p + i * 4;
      out.edges.push_back({io::u16at(r), io::u16at(r + 2)});
    }
  }
  // --- surfedges (4 signed) ---
  { size_t n; const uint8_t* p = lumpRow(S_SURFEDGES, 4, n);
    if (!p) return fail("bad surfedges lump");
    out.surfEdges.resize(n);
    for (size_t i = 0; i < n; i++) out.surfEdges[i] = io::s32at(p + i * 4);
  }
  // --- texinfo (72) ---
  {
    // pre-hash texdata dims so each texinfo is one lookup
    std::vector<std::pair<int32_t, int32_t>> dims;
    size_t td_n;
    if (const uint8_t* tdp = lumpRow(S_TEXDATA, 32, td_n)) {
      for (size_t i = 0; i < td_n; i++) {
        const uint8_t* r = tdp + i * 32;
        dims.push_back({io::s32at(r + 16), io::s32at(r + 20)});
      }
    }
    size_t n; const uint8_t* p = lumpRow(S_TEXINFO, 72, n);
    if (!p) return fail("bad texinfo lump");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = p + i * 72;
      TexInfo t;
      for (int a = 0; a < 2; a++)
        for (int b = 0; b < 4; b++) {
          t.texvecs[a][b] = io::f32at(r + (size_t)(a * 4 + b) * 4);
          t.lmvecs[a][b] = io::f32at(r + 32 + (size_t)(a * 4 + b) * 4);
        }
      t.flags = io::s32at(r + 64);
      int32_t td = io::s32at(r + 68);
      if (td >= 0 && (size_t)td < out.texdataNameIds.size()) {
        int32_t sid = out.texdataNameIds[(size_t)td];
        if (sid >= 0 && (size_t)sid < out.stringTableResolution.size())
          t.textureName = out.stringTableResolution[(size_t)sid];
        if (td < (int32_t)dims.size()) {
          t.width = dims[(size_t)td].first;
          t.height = dims[(size_t)td].second;
        }
      }
      out.texinfos.push_back(t);
    }
  }
  // --- faces: stride 56 primary (v19+), fallbacks share the first 44 bytes ---
  {
    size_t stride = 0, n = 0;
    const uint8_t* fp = lumps[S_FACES].ptr;
    const size_t flen = lumps[S_FACES].len;
    for (size_t cand : {56u, 52u, 48u}) {
      if (!fp || flen % cand != 0) continue;
      n = flen / cand;
      if (n == 0 || n > kMaxSaneCount) continue;
      bool valid = true;
      // sampled validation of edge spans
      for (size_t i = 0; i < n && valid; i += 64 + 1) {
        const uint8_t* r = fp + i * cand;
        int32_t firstEdge = io::s32at(r + 4);
        int32_t numEdges = io::s16at(r + 8);
        if (numEdges < 3) continue;
        if (firstEdge < 0 ||
            (size_t)firstEdge + (size_t)numEdges > out.surfEdges.size())
          valid = false;
      }
      if (valid) { stride = cand; break; }
    }
    if (stride == 0) return fail("bad faces lump (no valid stride)");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = fp + i * stride;
      Face f;
      f.planeIndex = (int32_t)io::u16at(r);
      f.flipped = r[2] != 0;
      int32_t firstEdge = io::s32at(r + 4);
      int32_t numEdges = io::s16at(r + 8);
      f.texinfo = io::s16at(r + 10);
      f.dispinfo = io::s16at(r + 12);
      f.styles[0] = r[16]; f.styles[1] = r[17];
      f.styles[2] = r[18]; f.styles[3] = r[19];
      f.lightofs = io::s32at(r + 20);
      if (f.texinfo >= (int32_t)out.texinfos.size()) f.texinfo = -1;
      if (stride >= 56) {
        f.ldrLightmMins[0] = io::s32at(r + 28);
        f.ldrLightmMins[1] = io::s32at(r + 32);
        f.ldrLightSize[0] = io::s32at(r + 36);
        f.ldrLightSize[1] = io::s32at(r + 40);
      }
      if (!BuildWinding(out.edges, out.surfEdges, firstEdge, numEdges, f.verts,
                        out.vertices.size()))
        f.verts.clear();
      out.faces.push_back(f);
    }
    out.stats.totalTriangles = CountTriangles(out.faces);
    // LUMP_FACES_HDR: the same faces with their offsets into the HDR lighting
    // (lump 53); without it the HDR lighting uses the LDR offsets
    const uint8_t* hp = lumps[S_FACES_HDR].ptr;
    const size_t hlen = lumps[S_FACES_HDR].len;
    for (size_t i = 0; i < out.faces.size(); i++)
      out.faces[i].hdrLightofs = (hp && hlen >= (i + 1) * stride) ? io::s32at(hp + i * stride + 20)
                                                                  : out.faces[i].lightofs;
  }
  // --- leafs: 32 bytes (v19+); 56 bytes (v17/18: same first 28 bytes, then
  // ambient cube samples). The first 28 bytes have one layout in both.
  {
    size_t stride = 0, n = 0;
    const uint8_t* p = lumps[S_LEAFS].ptr;
    for (size_t cand : {32u, 56u}) {
      if (!p || lumps[S_LEAFS].len % cand != 0) continue;
      n = lumps[S_LEAFS].len / cand;
      if (n == 0 || n > kMaxSaneCount) continue;
      stride = cand;
      break;
    }
    if (stride == 0) return fail("bad leafs lump (no valid stride)");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = p + i * stride;
      Leaf l;
      l.contents = io::s32at(r);
      l.cluster = io::s16at(r + 4);
      {
        // area:9 + flags:7 packed in one u16 (dleaf_t)
        const uint16_t af = io::u16at(r + 6);
        l.area = (int32_t)(af & 0x1FF);
        l.flags = (uint8_t)(af >> 9);
        l.mins = Vec3((float)io::s16at(r + 8), (float)io::s16at(r + 10),
                      (float)io::s16at(r + 12));
        l.maxs = Vec3((float)io::s16at(r + 14), (float)io::s16at(r + 16),
                      (float)io::s16at(r + 18));
        l.faceStart = io::u16at(r + 20);
        l.faceCount = io::u16at(r + 22);
        if (stride == 32) l.leafWaterDataID = io::s16at(r + 28);
        l.firstLeafBrush = io::u16at(r + 24);
        l.numLeafBrushes = io::u16at(r + 26);
      }
      out.leaves.push_back(l);
      // v17/v18 (56-byte leaves) keep one ambient cube in the leaf itself, after
      // the water data id: six RGBExp32 colours from byte 30
      if (stride == 56) {
        AmbientSample a;
        a.pos = (l.mins + l.maxs) * 0.5f;
        for (int k = 0; k < 6; k++) a.cube[k] = RgbExpToLinear(r + 30 + k * 4);
        out.leafAmbientFirst.push_back((uint32_t)out.ambientSamples.size());
        out.leafAmbientCount.push_back(1);
        out.ambientSamples.push_back(a);
      }
    }
  }
  // --- leaf brushes (17): u16 brush indices, listed per leaf ---
  {
    size_t n = 0;
    const uint8_t* p = lumpRow(17, 2, n);
    if (p) {
      out.leafBrushes.resize(n);
      for (size_t i = 0; i < n; i++) out.leafBrushes[i] = io::u16at(p + i * 2);
    }
  }
  // --- areas (20, 8 bytes each) + areaportals (21, 12 bytes each) ---
  // Source keeps one list of portals per area; the entity's "portalnumber" is
  // m_PortalKey. All the geometric facts come from the compiled lumps; only
  // the open/closed state is run-time (func_areaportal / *_window).
  {
    size_t na = 0;
    const uint8_t* ap = lumpRow(S_AREAS, 8, na);
    if (ap && na > 0 && na < 256) {
      out.areaCount = (int)na;
      size_t np = 0;
      const uint8_t* pp = lumpRow(S_AREAPORTALS, 12, np);
      if (pp && np < kMaxSaneCount) {
        out.areaPortals.reserve(np);
        for (size_t a = 0; a < na; a++) {
          const int first = io::s32at(ap + a * 8 + 4);
          const int count = io::s32at(ap + a * 8);
          for (int k = 0; k < count; k++) {
            const int idx = first + k;
            if (idx < 0 || (size_t)idx >= np) continue;
            const uint8_t* r = pp + (size_t)idx * 12;
            AreaPortal port;
            port.key = io::u16at(r);
            port.otherArea = io::s16at(r + 2);
            const uint32_t firstVert = io::u16at(r + 4), nVert = io::u16at(r + 6);
            port.plane = io::s32at(r + 8);
            if (port.plane >= 0 && (size_t)port.plane < out.planes.size()) {
              port.normal = out.planes[(size_t)port.plane].normal;
              port.dist = out.planes[(size_t)port.plane].dist;
            }
            if (firstVert + nVert <= out.vertices.size() && nVert > 0) {
              for (uint32_t v = 0; v < nVert; v++)
                port.center = port.center + out.vertices[firstVert + v];
              port.center = port.center * (1.f / (float)nVert);
              for (uint32_t v = 0; v < nVert; v++)
                port.radius = std::max(port.radius, (port.center - out.vertices[firstVert + v]).Length());
            }
            port.area = (int)a;
            out.areaPortals.push_back(port);
          }
        }
      }
    }
  }
  // --- nodes (32 bytes): the BSP tree, for point-in-leaf queries ---
  {
    size_t n = 0;
    const uint8_t* p = lumpRow(S_NODES, 32, n);
    if (p) {
      out.nodes.resize(n);
      for (size_t i = 0; i < n; i++) {
        const uint8_t* r = p + i * 32;
        out.nodes[i].plane = io::s32at(r);
        out.nodes[i].children[0] = io::s32at(r + 4);
        out.nodes[i].children[1] = io::s32at(r + 8);
      }
    }
  }
  // --- v19+: leaf ambient light in its own lumps: per leaf {count u16, first u16},
  // samples of 28 bytes (six RGBExp32 colours, then the position as fractions of
  // the leaf's box in three bytes). LDR lumps first, HDR when the map has only those.
  if (out.leafAmbientCount.empty()) {
    for (int pass = 0; pass < 2 && out.leafAmbientCount.empty(); pass++) {
      const int idxLump = pass == 0 ? S_LEAF_AMBIENT_INDEX : S_LEAF_AMBIENT_INDEX_HDR;
      const int smpLump = pass == 0 ? S_LEAF_AMBIENT_LIGHTING : S_LEAF_AMBIENT_LIGHTING_HDR;
      size_t ni = 0, ns = 0;
      const uint8_t* pi = lumpRow(idxLump, 4, ni);
      const uint8_t* ps = lumpRow(smpLump, 28, ns);
      if (!pi || !ps || ni != out.leaves.size()) continue;
      out.ambientSamples.resize(ns);
      std::vector<int32_t> owner(ns, -1);
      out.leafAmbientFirst.resize(ni);
      out.leafAmbientCount.resize(ni);
      for (size_t i = 0; i < ni; i++) {
        out.leafAmbientCount[i] = io::u16at(pi + i * 4);
        out.leafAmbientFirst[i] = io::u16at(pi + i * 4 + 2);
        for (uint32_t k = 0; k < out.leafAmbientCount[i]; k++) {
          const size_t si = out.leafAmbientFirst[i] + k;
          if (si < ns) owner[si] = (int32_t)i;
        }
      }
      for (size_t i = 0; i < ns; i++) {
        const uint8_t* r = ps + i * 28;
        AmbientSample& a = out.ambientSamples[i];
        for (int k = 0; k < 6; k++) a.cube[k] = RgbExpToLinear(r + k * 4);
        const Leaf* lf = owner[i] >= 0 ? &out.leaves[(size_t)owner[i]] : nullptr;
        if (lf) {
          const Vec3 ext = lf->maxs - lf->mins;
          a.pos = Vec3(lf->mins.x + ext.x * (r[24] / 255.f), lf->mins.y + ext.y * (r[25] / 255.f),
                       lf->mins.z + ext.z * (r[26] / 255.f));
        }
      }
    }
  }
  // --- LEAFFACES (16, u16) + leaf span clamping ---
  {
    const int S_LEAFFACES = 16;
    if (const uint8_t* p = rawLump(S_LEAFFACES)) {
      size_t cnt = lumps[S_LEAFFACES].len / 2;
      out.leafFaces.reserve(cnt);
      for (size_t i = 0; i < cnt; i++) out.leafFaces.push_back(io::u16at(p + i * 2));
      for (Leaf& l : out.leaves) {
        if ((size_t)l.faceStart + l.faceCount > out.leafFaces.size()) {
          l.faceStart = 0; l.faceCount = 0;
        } else {
          uint32_t clamped = 0;
          for (uint32_t k = 0; k < l.faceCount; k++)
            if (out.leafFaces[l.faceStart + k] < out.faces.size()) clamped++;
          l.faceCount = clamped;
        }
      }
    }
  }
  // --- models (48) ---
  { size_t n; const uint8_t* p = lumpRow(S_MODELS, 48, n);
    if (!p) return fail("bad models lump");
    for (size_t i = 0; i < n; i++) {
      const uint8_t* r = p + i * 48;
      BspModel m;
      m.mins = Vec3(io::f32at(r), io::f32at(r + 4), io::f32at(r + 8));
      m.maxs = Vec3(io::f32at(r + 12), io::f32at(r + 16), io::f32at(r + 20));
      m.origin = Vec3(io::f32at(r + 24), io::f32at(r + 28), io::f32at(r + 32));
      m.headnode = io::s32at(r + 36);
      m.firstFace = io::s32at(r + 40);
      m.numFaces = io::s32at(r + 44);
      out.models.push_back(m);
    }
  }
  // --- brushes (12) ---
  { size_t n; const uint8_t* p = lumpRow(S_BRUSHES, 12, n);
    if (p) {
      for (size_t i = 0; i < n; i++) {
        const uint8_t* r = p + i * 12;
        Brush b;
        b.firstSide = io::u32at(r);
        b.numSides = io::u32at(r + 4);
        b.contents = io::s32at(r + 8);
        out.brushes.push_back(b);
      }
    }
  }
  // --- displacements: ddispinfo (176 bytes), ddispvert (20 bytes) ---
  { size_t n; const uint8_t* p = lumpRow(S_DISPINFO, 176, n);
    if (p) {
      for (size_t i = 0; i < n; i++) {
        const uint8_t* r = p + i * 176;
        DispInfo d;
        d.startPosition = Vec3(io::f32at(r), io::f32at(r + 4), io::f32at(r + 8));
        d.vertStart = io::s32at(r + 12);
        d.power = io::s32at(r + 20);
        d.mapFace = io::u16at(r + 36);
        out.dispInfos.push_back(d);
      }
    }
  }
  { size_t n; const uint8_t* p = lumpRow(S_DISP_VERTS, 20, n);
    if (p) {
      for (size_t i = 0; i < n; i++) {
        const uint8_t* r = p + i * 20;
        DispVert v;
        v.vec = Vec3(io::f32at(r), io::f32at(r + 4), io::f32at(r + 8));
        v.dist = io::f32at(r + 12);
        v.alpha = io::f32at(r + 16);  // the WorldVertexTransition blend, 0..255
        out.dispVerts.push_back(v);
      }
    }
  }
  // --- brushsides (8) ---
  { size_t n; const uint8_t* p = lumpRow(S_BRUSHSIDES, 8, n);
    if (p) {
      for (size_t i = 0; i < n; i++) {
        const uint8_t* r = p + i * 8;
        BrushSide bs;
        bs.planeIndex = io::u16at(r);
        bs.texinfo = io::s16at(r + 2);
        bs.dispinfo = io::s16at(r + 4);
        bs.bevel = io::s16at(r + 6);
        if (bs.planeIndex >= out.planes.size()) bs.planeIndex = 0;
        out.brushSides.push_back(bs);
      }
      for (Brush& b : out.brushes) {
        if ((size_t)b.firstSide + b.numSides > out.brushSides.size()) {
          b.firstSide = 0;
          b.numSides = 0;
        }
      }
    }
  }
  // --- cubemaps (16) ---
  { size_t n; const uint8_t* p = lumpRow(S_CUBEMAPS, 16, n);
    if (p) {
      for (size_t i = 0; i < n; i++) {
        const uint8_t* r = p + i * 16;
        CubemapSample cm;
        cm.origin = Vec3(io::f32at(r), io::f32at(r + 4), io::f32at(r + 8));
        cm.sizeClass = r[12];
        out.cubemaps.push_back(cm);
      }
    }
  }
  // --- entities ---
  {
    const LumpRef& s = lumps[S_ENTITIES];
    if (s.ptr && s.len && s.len < 64 * 1024 * 1024 &&
        !(version >= 20 && s.uncompressedSize != 0))
      out.entityBlock.assign((const char*)s.ptr, s.len);
  }
  // --- raw light + visibility ---
  if (const uint8_t* p = rawLump(S_LIGHTING))
    out.raw.lightingLDR.assign(p, p + lumps[S_LIGHTING].len);
  if (const uint8_t* p = rawLump(S_LIGHTING_HDR)) {
    out.raw.lightingHDR.assign(p, p + lumps[S_LIGHTING_HDR].len);
    out.raw.hasHDR = true;
  }
  if (const uint8_t* p = rawLump(S_VISIBILITY))
    out.raw.visibility.assign(p, p + lumps[S_VISIBILITY].len);
  // TODO(P2): Source PVS decompression (cluster count = max cluster id + 1)

  AssignBrushModels(out);         // world brushes vs brush-entity brushes
  SetupBrushEntities(out);        // which brush entities block, and where they sit
  AddDisplacementCollision(out);  // displacement terrain becomes brushes
  return true;
}

} // namespace xs
