// xsource: the world's visibility, as Source's engine marks it each frame
// (gl_rsurf.cpp R_MarkLeaves / R_RecursiveWorldNode, cmodel.cpp CM_DecompressVis;
// checked against SDK 2013 and the leaked engine, the code is ours): the view
// leaf's cluster selects a row of the precomputed PVS (LUMP_VISIBILITY, run-length
// coded), the leaves of the visible clusters are tested against the view frustum,
// and their faces (LUMP_LEAFFACES) are the surfaces drawn this frame.
// Faces no leaf lists (displacements) are put in the leaves their bounds touch.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/xworld.hpp"

namespace xs::vis {

// the view frustum's planes (inside: n . p + d >= 0), from a GL-style
// view-projection matrix (clip -w..w): left, right, bottom, top, near
struct Frustum {
  Vec3 n[5];
  float d[5] = {0.f, 0.f, 0.f, 0.f, 0.f};
  int count = 0;
  // true when the box lies entirely outside one plane
  bool BoxOutside(const Vec3& mins, const Vec3& maxs) const;
};
Frustum FrustumFromViewProj(const Mat4& viewProj);

// decompresses one PVS row of a raw visibility lump (int numclusters, then
// numclusters x {pvs offset, pas offset}, the rows run-length coded: a zero
// byte is followed by a count of zero bytes). The row has (numclusters + 7) / 8
// bytes; false when the lump or the cluster is out of range.
bool DecompressPvs(const std::vector<uint8_t>& visLump, int cluster, std::vector<uint8_t>& row);
int PvsClusterCount(const std::vector<uint8_t>& visLump);

class WorldVis {
 public:
  WorldVis() { ClearAreaBits(); }
  // drawn: the faces the world pass draws (others are never marked); the
  // displacement faces and any face no leaf lists go into the leaves their
  // bounds touch (a face touching none is always drawn when in the frustum)
  void Build(const XWorld& w, const std::vector<bool>& drawn);
  // marks the faces visible from the eye this frame. novis: every leaf counts
  // (r_novis); a view outside the map (cluster -1) sees every leaf, as Source.
  // lockPvs keeps the cluster of the last unlocked frame (r_lockpvs).
  void Mark(const XWorld& w, const Vec3& eye, const Frustum& frustum, bool novis, bool lockPvs = false);
  // Source's m_chAreaBits (32 bytes = 256 areas): a leaf is drawn only when its
  // area bit is set. All bits start set, so a map without area data (or a caller
  // that never computes them) keeps the old always-draw behaviour.
  void SetAreaBits(const uint8_t bits[32]) { std::memcpy(areaBits_, bits, 32); }
  void ClearAreaBits() { std::memset(areaBits_, 0xFF, 32); }
  bool AreaVisible(int area) const {
    return area < 0 || (area < 256 && (areaBits_[area >> 3] & (1u << (area & 7))) != 0);
  }
  bool FaceVisible(uint32_t face) const { return face < faceFrame_.size() && faceFrame_[face] == frame_; }
  int ViewCluster() const { return viewCluster_; }
  int VisibleLeaves() const { return visibleLeaves_; }
  int VisibleFaces() const { return visibleFaces_; }
  bool Built() const { return built_; }

 private:
  bool built_ = false;
  std::vector<std::vector<uint32_t>> leafExtra_;  // per leaf: faces placed by their bounds
  std::vector<uint32_t> loose_;                   // faces in no leaf: frustum only
  std::vector<Vec3> looseMin_, looseMax_;
  std::vector<uint8_t> faceInWorld_;              // the world pass draws the face
  std::vector<uint32_t> faceFrame_;
  uint32_t frame_ = 0;
  std::vector<uint8_t> pvs_;
  uint8_t areaBits_[32];  // all 0xFF until the caller narrows them
  int pvsCluster_ = -2;
  int viewCluster_ = -1;
  int visibleLeaves_ = 0, visibleFaces_ = 0;
};

}  // namespace xs::vis
