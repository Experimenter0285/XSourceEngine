// xsource: world representation for Source BSP (VBSP v17-v21)
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xsource/math.hpp"

namespace xs {

// Which BSP family + version a world came from
enum class WorldFormat {
  Unknown = 0,
  Source17,
  Source18,
  Source19,
  Source20,
  Source21,
};

struct Plane {
  Vec3 normal;
  float dist = 0.f;
  int32_t type = -1; // axis plane category (both engines use 0..5)
};

struct Edge {
  uint32_t v[2];
};

// A paintable/logical surface; the concrete winding is stored in `verts`
// (ordered edge-walk of surfedges, already reconstructed).
struct Face {
  int32_t planeIndex = -1;
  bool    flipped = false;    // face lies on plane's backside
  int32_t texinfo  = -1;
  int32_t dispinfo = -1;      // Source only (-1 = none)
  uint8_t styles[4] = {255, 255, 255, 255};
  int32_t lightofs = -1;      // offset into raw LDR lighting lump
  int32_t hdrLightofs = -1;   // offset into the HDR lighting lump (LUMP_FACES_HDR)
  int32_t ldrLightmMins[2] = {0, 0};
  int32_t ldrLightSize[2]  = {0, 0};
  std::vector<uint32_t> verts; // ordered CCW vertex indices
};

struct TexInfo {
  float texvecs[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};   // texture uv axes
  float lmvecs[2][4]  = {{0, 0, 0, 0}, {0, 0, 0, 0}};   // lightmap axes (Source)
  int32_t flags = 0;
  std::string textureName; // resolved: string-table name (Source)
  int32_t width = 0, height = 0;
  int32_t viewWidth = 0, viewHeight = 0; // Source only
};

struct Leaf {
  int32_t contents = -1;
  int32_t cluster = -1;   // PVS cluster id
  int32_t area = -1;
  // Source's dleaf_t::flags:7 (the high bits of the area u16). Bits checked
  // against public/bspfile.h: LEAF_FLAGS_SKY 0x01 (the leaf sees the 3D
  // skybox), LEAF_FLAGS_RADIAL 0x02, LEAF_FLAGS_SKY2D 0x04 (2D sky only).
  uint8_t flags = 0;
  Vec3 mins, maxs;
  uint32_t faceStart = 0; // (Source: firstleafface) span into world faces,
  uint32_t faceCount = 0;
  int32_t leafWaterDataID = -1; // Source
  uint32_t firstLeafBrush = 0;   // span into XWorld::leafBrushes
  uint32_t numLeafBrushes = 0;
};

struct BspModel {
  Vec3 mins, maxs, origin;
  int32_t headnode = -1;   // Source: single head node of the model
  int32_t firstFace = 0;
  int32_t numFaces = 0;
};

struct BrushSide {
  uint32_t planeIndex = 0;
  int32_t texinfo  = -1;
  int32_t dispinfo = -1;
  int32_t bevel    = 0;
};

struct Brush {
  uint32_t firstSide = 0;
  uint32_t numSides  = 0;
  int32_t contents = 0;
  // the model the brush belongs to: 0 = the world, >0 = a brush entity's model
  // (doors, triggers, ...), -1 = in no model's leaves (set by AssignBrushModels
  // from the BSP tree; a world built by hand keeps 0). Only the world and the
  // brush entities that block are traced (as in Source)
  int32_t model = 0;
};

// Source displacement (terrain-like) face: a (2^power+1)^2 grid of points that
// is offset from the bilinear surface of the face's four corners.
struct DispInfo {
  Vec3 startPosition;      // the corner of the face the grid starts at
  int32_t vertStart = 0;   // first index into dispVerts
  int32_t power = 2;       // grid is (2^power + 1) points per side
  int32_t mapFace = 0;
};
struct DispVert {
  Vec3 vec;                // unit offset direction
  float dist = 0.f;        // offset along vec
  float alpha = 0.f;       // 0..255: the second texture's share (WorldVertexTransition)
};

// A triangle of a displacement surface (collision only): the renderer meshes
// come from the faces; this soup makes the terrain solid for traces.
// a BSP node: a child below zero is the leaf -1 - child
struct BspNode {
  int32_t plane = 0;
  int32_t children[2] = {0, 0};
};

// the ambient light at a point of a leaf: six linear colours, +x -x +y -y +z -z
struct AmbientSample {
  Vec3 pos;
  Vec3 cube[6];
};

struct DispTri {
  int32_t texinfo = -1;  // the displacement face's texinfo (its material)
  Vec3 v[3];
  Vec3 out;  // the side the air is on (the displacement face's normal)
};

// Source's dareaportal_t (public/bspfile.h): the portal key is bound to the
// entity's "portalnumber"; its plane and clip vertices come from the BSP.
struct AreaPortal {
  uint16_t key = 0;           // m_PortalKey
  int32_t area = -1;          // the area whose darea_t lists this portal
  int32_t otherArea = -1;
  int32_t plane = -1;
  Vec3 normal{0.f, 0.f, 1.f}; // the BSP plane's normal (front = open side)
  float dist = 0.f;           // plane's dist
  Vec3 center{0.f, 0.f, 0.f}; // centre of the clip-portal vertices
  float radius = 0.f;         // their bounding radius (distance culling)
};

struct CubemapSample { // Source only
  Vec3 origin;
  uint8_t sizeClass = 0;
};

// Raw lumps kept for later passes (renderer / trace / physics)
struct WorldRaw {
  std::vector<uint8_t> lightingLDR;
  std::vector<uint8_t> lightingHDR;  // Source: lump 53
  bool hasHDR = false;
  std::vector<uint8_t> visibility;   // raw visibility lump
  std::vector<uint8_t> texdataStringData; // Source: texture name blob
  std::vector<uint32_t> texdataStringTable; // Source
};

struct XWorldStats {
  uint32_t totalTriangles = 0; // fan-triangulated world faces
};

struct XWorld {
  WorldFormat format = WorldFormat::Unknown;
  int32_t version = 0;
  int32_t mapRevision = 0;

  std::vector<Plane>      planes;
  std::vector<Vec3>       vertices;
  std::vector<Edge>       edges;
  std::vector<int32_t>    surfEdges;    // signed edge indices
  std::vector<Face>       faces;
  std::vector<TexInfo>    texinfos;
  std::vector<Leaf>       leaves;
  std::vector<BspNode>    nodes;
  std::vector<uint16_t>   leafBrushes;       // LUMP_LEAFBRUSHES: brush indices per leaf
  // per BSP model: whether its brushes block movement, and where the model sits
  // (a brush entity's geometry is stored around its "origin" key). Model 0 (the
  // world) is solid at the origin; SetupBrushEntities fills the rest.
  std::vector<uint8_t>    modelSolid;
  std::vector<Vec3>       modelOffset;
  std::vector<uint32_t>   leafAmbientFirst;  // per leaf: first sample in ambientSamples
  std::vector<uint32_t>   leafAmbientCount;  // per leaf: number of samples
  std::vector<AmbientSample> ambientSamples;
  std::vector<BspModel>   models;
  std::vector<Brush>      brushes;      // Source only
  std::vector<BrushSide>  brushSides;   // Source only
  std::vector<DispInfo>   dispInfos;    // Source only: displacement grids
  std::vector<DispVert>   dispVerts;    // Source only: offsets of the grid points
  std::vector<DispTri>    dispTris;     // Source only: the terrain triangles
  std::vector<CubemapSample> cubemaps;  // Source only
  // Source only: LUMP_AREAS (20) + LUMP_AREAPORTALS (21). Each portal carries
  // the area it was listed under; the graph is that area -> otherArea.
  std::vector<AreaPortal>  areaPortals;
  int                      areaCount = 0;  // darea_t count (0 = no area data)

  // v17-21 helpers
  std::vector<int32_t> texdataNameIds;       // texdata row -> string table id
  std::vector<std::string> stringTableResolution; // LUMP_TEXDATA_STRING_*
  std::vector<uint32_t> leafFaces;           // LUMP_LEAFFACES

  std::string entityBlock;   // raw k/v text (unified "entities" lump)
  WorldRaw raw;

  XWorldStats stats;
};

inline uint32_t CountTriangles(const std::vector<Face>& faces) {
  uint32_t n = 0;
  for (const auto& f : faces)
    if (f.verts.size() >= 3) n += (uint32_t)(f.verts.size() - 2);
  return n;
}

// Source: adds the walkable triangles of displacements to the brush list so the
// brush trace collides with them (called by the Source loader).
void AddDisplacementCollision(XWorld& world);

// marks every brush with the model whose leaves list it (Brush::model)
void AssignBrushModels(XWorld& world);
// reads the brush entities of the entity block: their offsets ("origin") and
// which of them block the player in their spawn state (doors, func_brush,
// breakables, physboxes, ... yes; triggers, func_illusionary, clip volumes for
// physics only, smoke ... no), as in Source
void SetupBrushEntities(XWorld& world);
// whether a brush entity class blocks the player, given its key values
// (classname, spawnflags, Solidity, StartDisabled)
bool BrushEntityIsSolid(const std::string& classname, int spawnflags, int solidity,
                        bool startDisabled);
// whether the box mins..maxs at `origin` overlaps a brush of model `model`
// (brush entities: triggers, doors); false when the model has no brushes
bool BoxTouchesModel(const XWorld& world, int model, const Vec3& origin, const Vec3& mins,
                     const Vec3& maxs);

// the leaf that contains point p (walking the BSP tree of the world model), or -1
int FindLeaf(const XWorld& world, const Vec3& p);
// the ambient light sample of p's leaf nearest to p; false when the map has none
bool AmbientCubeAt(const XWorld& world, const Vec3& p, Vec3 cube[6]);
// the light an ambient cube gives a surface with unit normal n (Source's weighting:
// each axis contributes by the square of the normal's component)
Vec3 AmbientLight(const Vec3 cube[6], const Vec3& n);

// The grid of a displacement face in Source's layout: point i*n+j lies at step i
// along the corner edge P0->P1 and at step j from that edge towards the edge
// P3->P2; P0 is the face corner nearest the displacement's start position.
// Drawing and collision both use it, so what is seen is what is walked on.
struct DispGrid {
  int n = 0;                // points per side: 2^power + 1
  Vec3 corners[4];          // P0..P3
  std::vector<Vec3> pos;    // the displaced points
  std::vector<Vec3> flat;   // the same points on the flat base face (texture coordinates)
};
bool BuildDispGrid(const XWorld& world, size_t faceIndex, DispGrid& out);
// the triangles of an n x n grid (three indices each), each cell split the way
// Source splits it: by the parity of the cell's first point
void DispGridTriangles(int n, std::vector<uint32_t>& out);

// Unified loader: detects the version and dispatches.
// Returns false and fills `error` for malformed files.
bool LoadXWorld(const std::vector<uint8_t>& fileData, XWorld& out, std::string& error);
bool LoadBspSource(const std::vector<uint8_t>& file, XWorld& out, std::string& error);
// Source BSP lump 40 (PAKFILE): the embedded ZIP with map-local materials.
// Returns false (and empty pak) when the map has no such lump.
bool ExtractSourcePakLump(const std::vector<uint8_t>& file, std::vector<uint8_t>& pak);
const char* WorldFormatName(WorldFormat f);

} // namespace xs
