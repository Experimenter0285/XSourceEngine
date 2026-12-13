// mktestmap: generates minimal-but-valid Source (VBSP v20) test maps so the
// loaders can be tested without any game content. Also serves as format
// self-documentation (writing side of the format).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

inline void PutW(std::vector<uint8_t>& v, uint8_t a) { v.push_back(a); }
inline void PutS(std::vector<uint8_t>& v, int16_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
}
inline void PutU(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
}
inline void PutI(std::vector<uint8_t>& v, int32_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
inline void PutF(std::vector<uint8_t>& v, float f) {
  int32_t i; static_assert(sizeof(i) == sizeof(f), "float size");
  std::memcpy(&i, &f, 4);
  PutI(v, i);
}
void PutVec3(std::vector<uint8_t>& v, float x, float y, float z) {
  PutF(v, x); PutF(v, y); PutF(v, z);
}

// simple axis-aligned room: 6 faces, one texinfo, single leaf visible area
struct RoomGeo {
  // faces: +x, -x, +y, -y, +z (top), -z (bottom)
  static constexpr int kFaces = 6;
};

// build a unit cube room centered at origin, half-size 64
// face vertex ordering CCW as seen from inside the room (viewing -axis)
struct PlaneDef { float nx, ny, nz, dist; };

void WritePlaneRows(std::vector<uint8_t>& out, const PlaneDef* planes, int n) {
  for (int i = 0; i < n; i++) {
    PutVec3(out, planes[i].nx, planes[i].ny, planes[i].nz);
    PutF(out, planes[i].dist);
    // type: axis-aligned
    int t = planes[i].nx != 0 ? 0 : (planes[i].ny != 0 ? 1 : 2);
    PutI(out, t);
  }
}

} // namespace

static void WriteEntities(std::vector<uint8_t>& v, bool vbsp) {
  std::string e;
  e += "{\n\"classname\" \"worldspawn\"\n";
  if (vbsp) {
    e += "\"maxpropscreenframerate\" \"1\"\n\"skyname\" \"tren_night\"\n";
  } else {
    e += "\"skyname\" \"desert\"\n\"classname\" \"worldspawn\"\n";
    e = "{\n\"classname\" \"worldspawn\"\n\"skyname\" \"desert\"\n";
  }
  e += "}\n{\n\"classname\" \"light\"\n\"origin\" \"0 0 48\"\n\"light\" \"300\"\n}\n";
  v.insert(v.end(), e.begin(), e.end());
}

static bool WriteRoomBsp20(const char* path) {
  // VBSP (v20) with the same room; source-format lump table (64 lumps)
  std::vector<uint8_t> ents, planesL, vertsL, edgesL, surfE, texi, texdata,
      texdataStr, texdataTable, facesL, leafsL, leaffacesL, modelsL, brushL,
      brushSideL, visL, lightL;

  WriteEntities(ents, true);

  PlaneDef planes[6] = {
    { 1, 0, 0, 64}, {-1, 0, 0, 64}, { 0, 1, 0, 64},
    { 0,-1, 0, 64}, { 0, 0, 1, 64}, { 0, 0,-1, 64},
  };
  WritePlaneRows(planesL, planes, 6);

  static const float verts[8][3] = {
    {-64,-64,-64},{64,-64,-64},{64,64,-64},{-64,64,-64},
    {-64,-64, 64},{64,-64, 64},{64,64, 64},{-64,64, 64},
  };
  static const int faceVerts[6][4] = {
    {1,2,6,5},{4,7,3,0},{2,3,7,6},{5,4,0,1},{6,7,4,5},{0,3,2,1},
  };
  for (int i = 0; i < 8; i++) PutVec3(vertsL, verts[i][0], verts[i][1], verts[i][2]);
  edgesL.clear();
  for (int f = 0; f < 6; f++)
    for (int k = 0; k < 4; k++) {
      PutU(edgesL, (uint16_t)faceVerts[f][k]);
      PutU(edgesL, (uint16_t)faceVerts[f][(k + 1) % 4]);
    }
  for (int f = 0; f < 24; f++) PutI(surfE, f);

  // texinfo (72 bytes)
  PutF(texi, 1.f / 32); PutF(texi, 0); PutF(texi, 0); PutF(texi, 0);
  PutF(texi, 0); PutF(texi, 1.f / 32); PutF(texi, 0); PutF(texi, 0);
  for (int i = 0; i < 8; i++) PutF(texi, i == 1 ? 1.f / 16 : 0.f); // lmvecs
  PutI(texi, 0);   // flags
  PutI(texi, 0);   // texdata index 0

  // texdata row (32 bytes): reflectivity, nameStringTableID, width, height, view
  PutF(texdata, 0); PutF(texdata, 0); PutF(texdata, 0); // reflectivity
  PutI(texdata, 0); // nameStringTableID 0
  PutI(texdata, 64); PutI(texdata, 64);               // width height
  PutI(texdata, 64); PutI(texdata, 64);               // view dims
  // string table
  const char* matName = "BRICK/BRICKWALL003A";
  for (const char* p = matName; *p; p++) PutW(texdataStr, (uint8_t)*p);
  PutW(texdataStr, 0);
  PutI(texdataTable, 0);

  // faces (56-byte rows)
  for (int f = 0; f < 6; f++) {
    PutU(facesL, (uint16_t)(f));       // planenum
    PutW(facesL, 0);                   // side
    PutW(facesL, 0);                   // onNode
    PutI(facesL, f * 4);               // firstedge
    PutS(facesL, 4);                   // numedges
    PutS(facesL, 0);                   // texinfo
    PutS(facesL, -1);                  // dispinfo
    PutS(facesL, -1);                  // surfaceFogVolumeID
    PutW(facesL, 0); PutW(facesL, 255); PutW(facesL, 255); PutW(facesL, 255); // styles
    PutI(facesL, f * 64);              // lightofs
    PutF(facesL, 64.f);                // area
    PutI(facesL, 0); PutI(facesL, 0);  // lightmap mins
    PutI(facesL, 15); PutI(facesL, 15);// sizes
    PutI(facesL, f);                   // origFace
    PutU(facesL, 0);                   // numPrims
    PutU(facesL, 0);                   // firstPrimID
    PutI(facesL, 0);                   // smoothingGroups
  }

  // leafs (32-byte rows, VBSP v19+): leaf0 solid, leaf1 empty
  auto LeafS = [&](int contents, int cluster, int area, int minz, int maxz,
                   uint16_t firstLf, uint16_t numLf, int waterId) {
    PutI(leafsL, contents);
    PutS(leafsL, (int16_t)cluster);
    PutS(leafsL, (int16_t)(area & 0x1FF));   // area:9 (flags in top bits)
    PutS(leafsL, -64); PutS(leafsL, -64); PutS(leafsL, (int16_t)minz);
    PutS(leafsL, 64);  PutS(leafsL, 64);  PutS(leafsL, (int16_t)maxz);
    PutU(leafsL, firstLf); PutU(leafsL, numLf);
    PutU(leafsL, 0); PutU(leafsL, 0);        // leafbrushes
    PutS(leafsL, (int16_t)waterId);
    PutS(leafsL, 0);                         // padding to 32 bytes
  };
  LeafS(1, -1, 0, -64, -64, 0, 0, -1);   // SOLID
  LeafS(0, 0, 0, -64, 64, 0, 6, -1);     // EMPTY (air); leaffaces 0..5
  for (uint16_t i = 0; i < 6; i++) PutU(leaffacesL, i);

  // models (48)
  PutVec3(modelsL, -64, -64, -64);
  PutVec3(modelsL, 64, 64, 64);
  PutVec3(modelsL, 0, 0, 0);
  PutI(modelsL, 0);  // headnode
  PutI(modelsL, 0); PutI(modelsL, 6); // firstface, numfaces

  // brushes: one solid brush for the room box (6 sides)
  PutI(brushL, 0); PutI(brushL, 6); PutI(brushL, 1 /*CONTENTS_SOLID*/);
  for (int i = 0; i < 6; i++) {
    PutU(brushSideL, (uint16_t)i); // planenum
    PutS(brushSideL, 0);
    PutS(brushSideL, -1);
    PutS(brushSideL, 0);
  }

  // lighting: zeros for the 6 faces
  for (int i = 0; i < 6 * 64; i++) PutW(lightL, 0);

  // ---- assemble ----
  std::vector<uint8_t> out;
  PutI(out, (int32_t)0x50534256u); // "VBSP"
  PutI(out, 20);
  std::vector<uint8_t> lumpTable(64 * 16, 0);
  out.insert(out.end(), lumpTable.begin(), lumpTable.end());
  PutI(out, 1); // mapRevision

  std::vector<uint8_t>* sections[64] = {};
  sections[0] = &ents;
  sections[1] = &planesL;
  sections[2] = &texdata;
  sections[3] = &vertsL;
  sections[4] = &visL;
  sections[6] = &texi;
  sections[7] = &facesL;
  sections[8] = &lightL;
  sections[10] = &leafsL;
  sections[12] = &edgesL;
  sections[13] = &surfE;
  sections[14] = &modelsL;
  sections[16] = &leaffacesL;
  sections[18] = &brushL;
  sections[19] = &brushSideL;
  sections[43] = &texdataStr;
  sections[44] = &texdataTable;

  int32_t ofs = (int32_t)out.size();
  for (int i = 0; i < 64; i++) {
    if (!sections[i]) continue;
    int32_t so = ofs, sl = (int32_t)sections[i]->size();
    out.insert(out.end(), sections[i]->begin(), sections[i]->end());
    ofs += sl;
    *(int32_t*)&out[8 + i * 16] = so;
    *(int32_t*)&out[8 + i * 16 + 4] = sl;
    *(int32_t*)&out[8 + i * 16 + 8] = 0;
    *(int32_t*)&out[8 + i * 16 + 12] = 0;
  }

  FILE* f = std::fopen(path, "wb");
  if (!f) return false;
  bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
  std::fclose(f);
  return ok;
}

int main(int argc, char** argv) {
  const char* outDir = argc > 1 ? argv[1] : ".";
  std::string p20 = std::string(outDir) + "/testroom_v20.bsp";
  bool ok = WriteRoomBsp20(p20.c_str());
  if (!ok) { std::fprintf(stderr, "mktestmap failed\n"); return 1; }
  std::printf("wrote %s\n", p20.c_str());
  return 0;
}
