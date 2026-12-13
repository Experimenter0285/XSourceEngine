// xs_demo: a small derived navigation mesh and A* path layer for the NPC
// combatants. No Source .nav file is required: the host supplies a floor
// sampler and a clear-line test (the BSP collision in the demo), the mesh makes
// convex grid areas, links neighbours, and A* returns a smoothed path. This is
// the obstacle-aware movement layer under ChooseSchedule/Combat.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <vector>
#include <cstdint>
#include <cstring>

#include "xsource/math.hpp"

namespace xs::nav {

struct Area {
  int id = -1;  // Source .nav area id (grid meshes leave it -1)
  Vec3 center;
  float floorZ = 0.f;
  bool walkable = false;
  std::vector<int> links;
};

class Mesh {
 public:
  using FloorFn = std::function<bool(float x, float y, float& floorZ)>;
  using ClearFn = std::function<bool(const Vec3& a, const Vec3& b)>;

  void Clear() {
    areas_.clear();
    nx_ = ny_ = 0;
    cell_ = 0.f;
    minX_ = minY_ = 0.f;
    clear_ = {};
  }

  // Load a Source 1 navigation file (magic FEEDFACE, versions 13..16) and use
  // its area rectangles and explicit connections. The sample/derived grid is
  // replaced by the file's convex areas; A* then follows the authored links.
  bool LoadSourceNav(const std::vector<uint8_t>& data, const ClearFn& clear = {}) {
    Clear();
    clear_ = clear;
    size_t p = 0;
    auto need = [&](size_t n) { return p + n <= data.size(); };
    auto u8 = [&]() -> uint8_t { return need(1) ? data[p++] : 0; };
    auto u16 = [&]() -> uint16_t {
      if (!need(2)) return 0;
      uint16_t v = (uint16_t)(data[p] | (data[p + 1] << 8)); p += 2; return v;
    };
    auto u32 = [&]() -> uint32_t {
      if (!need(4)) return 0;
      uint32_t v = (uint32_t)data[p] | ((uint32_t)data[p + 1] << 8) | ((uint32_t)data[p + 2] << 16) |
                   ((uint32_t)data[p + 3] << 24);
      p += 4;
      return v;
    };
    auto f32 = [&]() -> float {
      const uint32_t v = u32();
      float f;
      std::memcpy(&f, &v, sizeof f);
      return f;
    };
    auto skip = [&](size_t n) { p += std::min(n, data.size() - std::min(p, data.size())); };
    if (u32() != 0xFEEDFACEu) return false;
    const unsigned version = u32();
    if (version < 13 || version > 16) return false;
    unsigned subVersion = 0;
    if (version >= 10) subVersion = u32();
    (void)subVersion;
    if (version >= 4) (void)u32();  // source BSP size
    if (version >= 14) (void)u8();  // analyzed flag
    if (version >= 5) {
      const unsigned places = u16();
      for (unsigned i = 0; i < places; i++) {
        const unsigned len = u16();
        skip(len);
      }
      if (version > 11) (void)u8();
    }
    const unsigned count = u32();
    if (!count || count > 100000) return false;
    struct Pending { int id; std::vector<int> links; };
    std::vector<Pending> pending;
    pending.reserve(count);
    areas_.resize(count);
    for (unsigned i = 0; i < count; i++) {
      Pending pa;
      pa.id = (int)u32();
      if (version <= 8) (void)u8();
      else if (version < 13) (void)u16();
      else (void)u32();  // flags
      const float nwx = f32(), nwy = f32(), nwz = f32();
      const float sex = f32(), sey = f32(), sez = f32();
      const float nez = f32(), swz = f32();
      for (int d = 0; d < 4; d++) {
        const unsigned n = u32();
        for (unsigned k = 0; k < n; k++) pa.links.push_back((int)u32());
      }
      const unsigned hiding = u8();
      for (unsigned k = 0; k < hiding; k++) {
        (void)u32();
        (void)f32(); (void)f32(); (void)f32();
        (void)u8();
      }
      if (version < 15) {
        const unsigned approaches = u8();
        skip((size_t)approaches * (4 + 4 + 1 + 4 + 1));
      }
      const unsigned encounters = u32();
      for (unsigned k = 0; k < encounters; k++) {
        (void)u32(); (void)u8(); (void)u32(); (void)u8();
        const unsigned spots = u8();
        skip((size_t)spots * (4 + 1));
      }
      if (version >= 5) (void)u16();  // place
      if (version >= 7) {
        for (int d = 0; d < 2; d++) {
          const unsigned n = u32();
          skip((size_t)n * 4);
        }
      }
      if (version >= 8) skip(2 * 4);
      if (version >= 11) skip(4 * 4);
      if (version >= 16) {
        const unsigned vis = u32();
        skip((size_t)vis * 5);
        (void)u32();
      }
      Area& a = areas_[i];
      a.id = pa.id;
      a.center = Vec3((nwx + sex) * 0.5f, (nwy + sey) * 0.5f, (nwz + sez + nez + swz) * 0.25f);
      a.floorZ = a.center.z;
      a.walkable = true;
      pending.push_back(std::move(pa));
    }
    if (!need(0) || areas_.size() != count) return false;
    for (size_t i = 0; i < pending.size(); i++)
      for (int id : pending[i].links) {
        for (size_t j = 0; j < pending.size(); j++)
          if (pending[j].id == id) { areas_[i].links.push_back((int)j); break; }
      }
    return !areas_.empty();
  }

  // centre/halfExtent in world inches, cellSize in inches. The floor callback
  // returns false for a non-walkable cell (wall, steep floor, no headroom).
  void Build(const Vec3& centre, float halfExtent, float cellSize, const FloorFn& floor, const ClearFn& clear) {
    Clear();
    cell_ = std::max(8.f, cellSize);
    minX_ = centre.x - halfExtent;
    minY_ = centre.y - halfExtent;
    nx_ = ny_ = std::max(1, (int)std::floor(halfExtent * 2.f / cell_));
    clear_ = clear;
    areas_.resize((size_t)nx_ * (size_t)ny_);
    for (int y = 0; y < ny_; y++) {
      for (int x = 0; x < nx_; x++) {
        Area& a = areas_[(size_t)y * (size_t)nx_ + (size_t)x];
        const float wx = minX_ + (x + 0.5f) * cell_;
        const float wy = minY_ + (y + 0.5f) * cell_;
        float z = 0.f;
        if (floor && floor(wx, wy, z)) {
          a.walkable = true;
          a.floorZ = z;
          a.center = Vec3(wx, wy, z);
        } else {
          a.center = Vec3(wx, wy, z);
        }
      }
    }
    const int dx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    const int dy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    for (int y = 0; y < ny_; y++) {
      for (int x = 0; x < nx_; x++) {
        const int i = y * nx_ + x;
        Area& a = areas_[(size_t)i];
        if (!a.walkable) continue;
        for (int k = 0; k < 8; k++) {
          const int nx = x + dx[k], ny = y + dy[k];
          if (nx < 0 || ny < 0 || nx >= nx_ || ny >= ny_) continue;
          const int j = ny * nx_ + nx;
          const Area& b = areas_[(size_t)j];
          if (!b.walkable || std::fabs(a.floorZ - b.floorZ) > 18.f) continue;
          if (clear_ && !clear_(a.center, b.center)) continue;
          a.links.push_back(j);
        }
      }
    }
  }

  size_t Count() const { return areas_.size(); }
  size_t WalkableCount() const {
    size_t n = 0;
    for (const Area& a : areas_) n += a.walkable ? 1 : 0;
    return n;
  }
  const std::vector<Area>& Areas() const { return areas_; }

  int Nearest(const Vec3& p) const {
    int best = -1;
    float bestD = std::numeric_limits<float>::max();
    for (size_t i = 0; i < areas_.size(); i++) {
      if (!areas_[i].walkable) continue;
      const Vec3 d = areas_[i].center - p;
      const float dist = d.x * d.x + d.y * d.y;
      if (dist < bestD) { bestD = dist; best = (int)i; }
    }
    return best;
  }

  // A* over the convex areas; the result starts at the area nearest `start`
  // and ends at `goal` (or is empty when unreachable). Path smoothing drops
  // intermediate points whose segment is clear.
  std::vector<Vec3> FindPath(const Vec3& start, const Vec3& goal) const {
    std::vector<Vec3> out;
    const int s = Nearest(start), g = Nearest(goal);
    if (s < 0 || g < 0) return out;
    if (s == g) {
      out.push_back(start);
      if ((goal - start).Length() > 1.f) out.push_back(goal);
      return out;
    }
    struct Node {
      float f;
      int id;
      bool operator<(const Node& o) const { return f > o.f; }
    };
    std::vector<float> gScore(areas_.size(), std::numeric_limits<float>::max());
    std::vector<int> parent(areas_.size(), -1);
    std::vector<bool> closed(areas_.size(), false);
    std::priority_queue<Node> open;
    auto heuristic = [&](int i) { return (areas_[(size_t)i].center - areas_[(size_t)g].center).Length(); };
    gScore[(size_t)s] = 0.f;
    open.push({heuristic(s), s});
    while (!open.empty()) {
      const Node cur = open.top();
      open.pop();
      if (closed[(size_t)cur.id]) continue;
      closed[(size_t)cur.id] = true;
      if (cur.id == g) break;
      for (int j : areas_[(size_t)cur.id].links) {
        if (closed[(size_t)j]) continue;
        const float step = (areas_[(size_t)j].center - areas_[(size_t)cur.id].center).Length();
        const float ng = gScore[(size_t)cur.id] + step;
        if (ng < gScore[(size_t)j]) {
          gScore[(size_t)j] = ng;
          parent[(size_t)j] = cur.id;
          open.push({ng + heuristic(j), j});
        }
      }
    }
    if (parent[(size_t)g] < 0 && s != g) return out;
    std::vector<int> rev;
    for (int i = g; i >= 0; i = parent[(size_t)i]) {
      rev.push_back(i);
      if (i == s) break;
    }
    std::reverse(rev.begin(), rev.end());
    std::vector<Vec3> raw;
    for (int i : rev) raw.push_back(areas_[(size_t)i].center);
    raw.push_back(goal);
    // string pulling: keep the farthest visible point from the current one
    if (!clear_) {
      out = raw;
    } else {
      size_t at = 0;
      out.push_back(start);
      while (at + 1 < raw.size()) {
        size_t best = at + 1;
        for (size_t k = at + 2; k < raw.size(); k++)
          if (clear_(out.back(), raw[k])) best = k;
        out.push_back(raw[best]);
        at = best;
      }
    }
    return out;
  }

 private:
  std::vector<Area> areas_;
  int nx_ = 0, ny_ = 0;
  float cell_ = 0.f, minX_ = 0.f, minY_ = 0.f;
  ClearFn clear_;
};

// Move an agent along a path with a clear-line test for each segment; returns
// true when the feet changed, false when the path is finished or blocked.
inline bool MoveAlongPath(xs::Vec3& feet, xs::Vec3& eye, std::vector<xs::Vec3>& path, size_t& index,
                          float speed, float dt, const std::function<bool(const xs::Vec3&, const xs::Vec3&)>& clear) {
  if (path.empty()) return false;
  while (index < path.size() && (path[index] - feet).Length() < 16.f) index++;
  if (index >= path.size()) return false;
  const xs::Vec3 next = path[index];
  if (clear && !clear(feet + xs::Vec3(0, 0, 36), next + xs::Vec3(0, 0, 36))) return false;
  xs::Vec3 delta = next - feet;
  const float len = delta.Length();
  if (len < 1e-3f) { index++; return false; }
  const float step = std::min(len, std::max(0.f, speed) * dt);
  feet = feet + delta * (step / len);
  eye = feet + xs::Vec3(0, 0, 36);
  return step > 0.f;
}

}  // namespace xs::nav
