// xsource: the world's visibility (see world_vis.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/world_vis.hpp"

#include "xsource/threads.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace xs::vis {

namespace {

int32_t I32(const std::vector<uint8_t>& b, size_t at) {
  int32_t v = 0;
  std::memcpy(&v, b.data() + at, 4);
  return v;
}

// the leaves (with a cluster) of the BSP that a box touches
void LeavesOfBox(const XWorld& w, int node, const Vec3& mn, const Vec3& mx, std::vector<int>& out, int depth = 0) {
  while (depth++ < 4096) {
    if (node < 0) {
      const int leaf = -1 - node;
      if ((size_t)leaf < w.leaves.size() && w.leaves[(size_t)leaf].cluster >= 0) out.push_back(leaf);
      return;
    }
    if ((size_t)node >= w.nodes.size()) return;
    const BspNode& nd = w.nodes[(size_t)node];
    if (nd.plane < 0 || (size_t)nd.plane >= w.planes.size()) return;
    const Plane& pl = w.planes[(size_t)nd.plane];
    // the box's extent along the plane normal
    float lo = 0.f, hi = 0.f;
    const float n[3] = {pl.normal.x, pl.normal.y, pl.normal.z};
    const float a[3] = {mn.x, mn.y, mn.z}, b[3] = {mx.x, mx.y, mx.z};
    for (int k = 0; k < 3; k++) {
      lo += n[k] * (n[k] >= 0.f ? a[k] : b[k]);
      hi += n[k] * (n[k] >= 0.f ? b[k] : a[k]);
    }
    const bool front = hi >= pl.dist, back = lo < pl.dist;
    if (front && back) {
      LeavesOfBox(w, nd.children[0], mn, mx, out, depth);
      node = nd.children[1];
    } else {
      node = nd.children[front ? 0 : 1];
    }
  }
}

}  // namespace

bool Frustum::BoxOutside(const Vec3& mins, const Vec3& maxs) const {
  for (int i = 0; i < count; i++) {
    const Vec3& p = n[i];
    const float x = p.x >= 0.f ? maxs.x : mins.x;
    const float y = p.y >= 0.f ? maxs.y : mins.y;
    const float z = p.z >= 0.f ? maxs.z : mins.z;
    if (p.x * x + p.y * y + p.z * z + d[i] < 0.f) return true;
  }
  return false;
}

Frustum FrustumFromViewProj(const Mat4& vp) {
  // rows of the column-major matrix: clip = M v
  auto row = [&](int r, float out[4]) {
    for (int c = 0; c < 4; c++) out[c] = vp.m[c * 4 + r];
  };
  float r0[4], r1[4], r2[4], r3[4];
  row(0, r0);
  row(1, r1);
  row(2, r2);
  row(3, r3);
  Frustum f;
  const float* sides[5][2] = {{r3, r0}, {r3, r0}, {r3, r1}, {r3, r1}, {r3, r2}};
  const float sign[5] = {1.f, -1.f, 1.f, -1.f, 1.f};
  for (int i = 0; i < 5; i++) {
    float p[4];
    for (int c = 0; c < 4; c++) p[c] = sides[i][0][c] + sign[i] * sides[i][1][c];
    const float len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    if (len < 1e-12f) continue;
    f.n[f.count] = Vec3(p[0] / len, p[1] / len, p[2] / len);
    f.d[f.count] = p[3] / len;
    f.count++;
  }
  return f;
}

int PvsClusterCount(const std::vector<uint8_t>& lump) {
  if (lump.size() < 4) return 0;
  return std::max(0, I32(lump, 0));
}

bool DecompressPvs(const std::vector<uint8_t>& lump, int cluster, std::vector<uint8_t>& row) {
  const int num = PvsClusterCount(lump);
  if (num <= 0 || cluster < 0 || cluster >= num) return false;
  const size_t at = 4 + (size_t)cluster * 8;
  if (at + 8 > lump.size()) return false;
  const int32_t ofs = I32(lump, at);
  if (ofs < 0 || (size_t)ofs >= lump.size()) return false;
  const size_t bytes = ((size_t)num + 7) / 8;
  row.assign(bytes, 0);
  size_t in = (size_t)ofs, out = 0;
  while (out < bytes && in < lump.size()) {
    const uint8_t b = lump[in++];
    if (b) {
      row[out++] = b;
      continue;
    }
    if (in >= lump.size()) break;
    out += lump[in++];  // a run of zero bytes (already zero)
  }
  return true;
}

void WorldVis::Build(const XWorld& w, const std::vector<bool>& drawn) {
  built_ = true;
  leafExtra_.assign(w.leaves.size(), {});
  loose_.clear();
  looseMin_.clear();
  looseMax_.clear();
  faceInWorld_.assign(w.faces.size(), 0);
  for (size_t f = 0; f < w.faces.size() && f < drawn.size(); f++) faceInWorld_[f] = drawn[f] ? 1 : 0;
  faceFrame_.assign(w.faces.size(), 0);
  frame_ = 0;
  pvsCluster_ = -2;
  std::vector<uint8_t> listed(w.faces.size(), 0);
  for (const Leaf& l : w.leaves)
    for (uint32_t k = 0; k < l.faceCount; k++) {
      const size_t lf = (size_t)l.faceStart + k;
      if (lf < w.leafFaces.size() && w.leafFaces[lf] < listed.size()) listed[w.leafFaces[lf]] = 1;
    }
  const int head = w.models.empty() ? -1 : w.models[0].headnode;
  std::vector<int> leaves;
  for (size_t f = 0; f < w.faces.size(); f++) {
    if (!faceInWorld_[f] || listed[f]) continue;
    // the face's bounds: a displacement by its displaced grid, else its polygon
    Vec3 mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
    auto grow = [&](const Vec3& v) {
      mn = Vec3(std::min(mn.x, v.x), std::min(mn.y, v.y), std::min(mn.z, v.z));
      mx = Vec3(std::max(mx.x, v.x), std::max(mx.y, v.y), std::max(mx.z, v.z));
    };
    DispGrid grid;
    if (w.faces[f].dispinfo >= 0 && BuildDispGrid(w, f, grid)) {
      for (const Vec3& v : grid.pos) grow(v);
    } else {
      for (uint32_t vi : w.faces[f].verts)
        if (vi < w.vertices.size()) grow(w.vertices[vi]);
    }
    if (mn.x > mx.x) continue;
    // a hair of slack: a face lying on a leaf's boundary touches both sides
    mn = mn - Vec3(1.f, 1.f, 1.f);
    mx = mx + Vec3(1.f, 1.f, 1.f);
    leaves.clear();
    if (head >= 0) LeavesOfBox(w, head, mn, mx, leaves);
    if (leaves.empty()) {
      loose_.push_back((uint32_t)f);
      looseMin_.push_back(mn);
      looseMax_.push_back(mx);
      continue;
    }
    for (int l : leaves) leafExtra_[(size_t)l].push_back((uint32_t)f);
  }
}

void WorldVis::Mark(const XWorld& w, const Vec3& eye, const Frustum& fr, bool novis, bool lockPvs) {
  if (!built_) return;
  if (++frame_ == 0) {  // the stamp wrapped: start over
    std::fill(faceFrame_.begin(), faceFrame_.end(), 0u);
    frame_ = 1;
  }
  if (!lockPvs) {
    const int leaf = FindLeaf(w, eye);
    viewCluster_ = leaf >= 0 ? w.leaves[(size_t)leaf].cluster : -1;
  }
  bool all = novis || viewCluster_ < 0 || w.raw.visibility.empty();
  if (!all && pvsCluster_ != viewCluster_) {
    if (DecompressPvs(w.raw.visibility, viewCluster_, pvs_)) pvsCluster_ = viewCluster_;
    else all = true;
  }
  visibleLeaves_ = visibleFaces_ = 0;
  auto mark = [&](uint32_t f) {
    if (f < faceFrame_.size() && faceInWorld_[f] && faceFrame_[f] != frame_) {
      faceFrame_[f] = frame_;
      visibleFaces_++;
    }
  };
  // Build 0023: a big map's leaf pass runs on the pool. A face can be listed by
  // several visible leaves, so each mark is a compare-exchange on its stamp
  // (std::atomic_ref: only this region accesses the array as atomic, and the
  // pool has joined before the next serial pass touches it).
  constexpr size_t kParallelLeaves = 4096;
  if (w.leaves.size() + loose_.size() >= kParallelLeaves) {
    std::atomic<int> faces{0}, leaves{0};
    auto markPar = [&](uint32_t f) {
      if (f >= faceFrame_.size() || !faceInWorld_[f]) return;
      std::atomic_ref<uint32_t> cell(faceFrame_[f]);
      uint32_t cur = cell.load(std::memory_order_relaxed);
      while (cur != frame_) {
        if (cell.compare_exchange_weak(cur, frame_, std::memory_order_relaxed)) {
          faces.fetch_add(1, std::memory_order_relaxed);
          return;
        }
      }
    };
    xs::threads::ParallelFor(w.leaves.size(), [&](size_t li) {
      const Leaf& l = w.leaves[li];
      if (l.cluster < 0 || !AreaVisible(l.area)) return;
      if (!all) {
        const size_t byte = (size_t)l.cluster >> 3;
        if (byte >= pvs_.size() || !(pvs_[byte] & (1u << (l.cluster & 7)))) return;
      }
      if (fr.count && fr.BoxOutside(l.mins, l.maxs)) return;
      leaves.fetch_add(1, std::memory_order_relaxed);
      for (uint32_t k = 0; k < l.faceCount; k++) {
        const size_t lf = (size_t)l.faceStart + k;
        if (lf < w.leafFaces.size()) markPar(w.leafFaces[lf]);
      }
      for (uint32_t f : leafExtra_[li]) markPar(f);
    });
    for (size_t i = 0; i < loose_.size(); i++)
      if (!fr.count || !fr.BoxOutside(looseMin_[i], looseMax_[i])) markPar(loose_[i]);
    visibleLeaves_ = leaves.load(std::memory_order_relaxed);
    visibleFaces_ = faces.load(std::memory_order_relaxed);
    return;
  }
  for (size_t li = 0; li < w.leaves.size(); li++) {
    const Leaf& l = w.leaves[li];
    if (l.cluster < 0 || !AreaVisible(l.area)) continue;
    if (!all) {
      const size_t byte = (size_t)l.cluster >> 3;
      if (byte >= pvs_.size() || !(pvs_[byte] & (1u << (l.cluster & 7)))) continue;
    }
    if (fr.count && fr.BoxOutside(l.mins, l.maxs)) continue;
    visibleLeaves_++;
    for (uint32_t k = 0; k < l.faceCount; k++) {
      const size_t lf = (size_t)l.faceStart + k;
      if (lf < w.leafFaces.size()) mark(w.leafFaces[lf]);
    }
    for (uint32_t f : leafExtra_[li]) mark(f);
  }
  for (size_t i = 0; i < loose_.size(); i++)
    if (!fr.count || !fr.BoxOutside(looseMin_[i], looseMax_[i])) mark(loose_[i]);
}

}  // namespace xs::vis
