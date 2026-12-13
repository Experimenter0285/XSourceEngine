// xsource: collision of a box with the world brushes (Source). The box is traced as
// its origin against brush planes pushed out by the box, so brushes need no
// expansion step at load time. Displacement terrain is traced through the
// same pipeline: every triangle of the surface is a small convex solid with
// its real, sloped plane. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/collision.hpp"

#include <algorithm>
#include <cmath>

namespace xs::collision {

namespace {
// a brush is grown by this much, so a point touching a face is outside
constexpr float kDistEpsilon = 0.03125f;
// how deep below the geometric surface the terrain solid extends
constexpr float kDispDepth = 16.f;

// Broadphase: the brushes and terrain triangles binned by their bounds into a 2D
// grid of 256-unit cells, so a trace only tests what lies near its swept box
// (the linear scan over every brush made walking several times slower than
// flying). Built lazily per world and rebuilt when the world's collision
// changes (prop brushes added after the load).
constexpr float kCell = 256.f;
struct Accel {
  const XWorld* world = nullptr;
  size_t nBrushes = 0, nDisp = 0, nSides = 0, nPlanes = 0;
  float x0 = 0, y0 = 0;
  int nx = 0, ny = 0;
  std::vector<std::vector<uint32_t>> cells;  // item ids: brush i, or disp tri (nBrushes + j)
  std::vector<uint32_t> global;              // unbounded items (tested always)
  std::vector<Vec3> lo, hi;                  // item bounds
  // the brushes of brush entities (model > 0): tested always, their bounds kept
  // in the model's frame and moved by its current origin at each trace (doors
  // and lifts move: a grid built at the spawn pose would lose them)
  std::vector<uint8_t> entity;
  std::vector<uint32_t> stamp;
  uint32_t frame = 0;
};
Accel& AccelFor(const XWorld& w) {
  static Accel a;
  if (a.world == &w && a.nBrushes == w.brushes.size() && a.nDisp == w.dispTris.size() &&
      a.nSides == w.brushSides.size() && a.nPlanes == w.planes.size())
    return a;
  a = Accel{};
  a.world = &w;
  a.nBrushes = w.brushes.size();
  a.nDisp = w.dispTris.size();
  a.nSides = w.brushSides.size();
  a.nPlanes = w.planes.size();
  const size_t n = a.nBrushes + a.nDisp;
  a.lo.assign(n, Vec3(-1e30f, -1e30f, -1e30f));
  a.hi.assign(n, Vec3(1e30f, 1e30f, 1e30f));
  std::vector<bool> bounded(n, false);
  a.entity.assign(n, 0);
  for (size_t i = 0; i < a.nBrushes; i++) {
    const Brush& b = w.brushes[i];
    if (b.model > 0) {  // a brush entity's: its own-frame box, always tested
      const std::vector<Vec3> pts = BrushPoints(w, b);
      if (!pts.empty()) {
        Vec3 lo = pts[0], hi = pts[0];
        for (const Vec3& q : pts) {
          lo = Vec3(std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z));
          hi = Vec3(std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z));
        }
        a.lo[i] = lo - Vec3(1.f, 1.f, 1.f);
        a.hi[i] = hi + Vec3(1.f, 1.f, 1.f);
        a.entity[i] = 1;
      }
      continue;  // not bounded: in the global list
    }
    float v[6] = {-1e30f, -1e30f, -1e30f, 1e30f, 1e30f, 1e30f};  // lo xyz, hi xyz
    int found = 0;
    for (uint32_t k = 0; k < b.numSides; k++) {
      const size_t si = (size_t)b.firstSide + k;
      if (si >= w.brushSides.size()) break;
      const Plane& pl = w.planes[w.brushSides[si].planeIndex];
      for (int ax = 0; ax < 3; ax++) {
        const float c = ax == 0 ? pl.normal.x : ax == 1 ? pl.normal.y : pl.normal.z;
        // exactly axial planes only: a nearly axial (tilted) plane's dist is
        // not the brush's extent, and a too tight box hides the brush from
        // the short queries (a point test said "free" where every sweep
        // started inside: the player could never move again)
        const float o1 = ax == 0 ? pl.normal.y : pl.normal.x, o2 = ax == 2 ? pl.normal.y : pl.normal.z;
        if (o1 != 0.f || o2 != 0.f) continue;
        if (c == 1.f) { v[3 + ax] = std::min(v[3 + ax] == 1e30f ? pl.dist : v[3 + ax], pl.dist); found |= 8 << ax; }
        if (c == -1.f) { v[ax] = std::max(v[ax] == -1e30f ? -pl.dist : v[ax], -pl.dist); found |= 1 << ax; }
      }
    }
    const bool offset = b.model > 0 && (size_t)b.model < w.modelOffset.size() &&
                        (w.modelOffset[(size_t)b.model].x != 0.f || w.modelOffset[(size_t)b.model].y != 0.f ||
                         w.modelOffset[(size_t)b.model].z != 0.f);
    if (found == 63 && !offset) {
      a.lo[i] = Vec3(v[0], v[1], v[2]);
      a.hi[i] = Vec3(v[3], v[4], v[5]);
      bounded[i] = true;
    } else if (!offset) {
      // no full set of axial sides (a static prop's hull piece): the box of
      // its corner points, padded a little
      const std::vector<Vec3> pts = BrushPoints(w, b);
      if (!pts.empty()) {
        Vec3 lo = pts[0], hi = pts[0];
        for (const Vec3& q : pts) {
          lo = Vec3(std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z));
          hi = Vec3(std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z));
        }
        a.lo[i] = lo - Vec3(1.f, 1.f, 1.f);
        a.hi[i] = hi + Vec3(1.f, 1.f, 1.f);
        bounded[i] = true;
      }
    }
  }
  for (size_t j = 0; j < a.nDisp; j++) {
    const DispTri& t = w.dispTris[j];
    Vec3 lo = t.v[0], hi = t.v[0];
    for (const Vec3& q : t.v) {
      lo = Vec3(std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z));
      hi = Vec3(std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z));
    }
    const Vec3 pad(kDispDepth, kDispDepth, kDispDepth);
    a.lo[a.nBrushes + j] = lo - pad;
    a.hi[a.nBrushes + j] = hi + pad;
    bounded[a.nBrushes + j] = true;
  }
  float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
  for (size_t i = 0; i < n; i++)
    if (bounded[i]) {
      minx = std::min(minx, a.lo[i].x); miny = std::min(miny, a.lo[i].y);
      maxx = std::max(maxx, a.hi[i].x); maxy = std::max(maxy, a.hi[i].y);
    }
  if (minx > maxx) { minx = miny = 0.f; maxx = maxy = kCell; }
  a.x0 = minx;
  a.y0 = miny;
  a.nx = std::clamp((int)((maxx - minx) / kCell) + 1, 1, 4096);
  a.ny = std::clamp((int)((maxy - miny) / kCell) + 1, 1, 4096);
  a.cells.assign((size_t)a.nx * a.ny, {});
  for (size_t i = 0; i < n; i++) {
    if (!bounded[i]) { a.global.push_back((uint32_t)i); continue; }
    const int cx0 = std::clamp((int)((a.lo[i].x - a.x0) / kCell), 0, a.nx - 1);
    const int cx1 = std::clamp((int)((a.hi[i].x - a.x0) / kCell), 0, a.nx - 1);
    const int cy0 = std::clamp((int)((a.lo[i].y - a.y0) / kCell), 0, a.ny - 1);
    const int cy1 = std::clamp((int)((a.hi[i].y - a.y0) / kCell), 0, a.ny - 1);
    if ((size_t)(cx1 - cx0 + 1) * (cy1 - cy0 + 1) > 4096) { a.global.push_back((uint32_t)i); continue; }
    for (int cy = cy0; cy <= cy1; cy++)
      for (int cx = cx0; cx <= cx1; cx++) a.cells[(size_t)cy * a.nx + cx].push_back((uint32_t)i);
  }
  a.stamp.assign(n, 0);
  return a;
}
}  // namespace

TraceResult TraceBoxBrushes(const XWorld& world, const Vec3& mins, const Vec3& maxs,
                            const Vec3& start, const Vec3& end, uint32_t solidMask, bool bruteForce,
                            bool anyHit) {
  TraceResult best;
  best.endPos = end;
  // one convex-solid test shared by brushes and displacement triangles: the
  // same entry/leave window logic over a grown plane list
  struct Pl {
    Vec3 n;
    float dist;
    int32_t texinfo = -1;
  };
  auto firstHit = [&](const Pl* planes, int count, const Vec3& a, const Vec3& b) {
    bool startOut = false, skip = false;
    float enterFrac = -1.f, leaveFrac = 1.f;
    Vec3 hitNormal;
    int32_t hitTex = -1;
    for (int pi = 0; pi < count; pi++) {
      const Vec3& n = planes[pi].n;
      const float d1 = n.Dot(a) - planes[pi].dist;
      const float d2 = n.Dot(b) - planes[pi].dist;
      if (d1 > 0.f) startOut = true;
      if (d1 > 0.f && d2 >= 0.f) { skip = true; break; }  // wholly in front
      if (d1 <= 0.f && d2 <= 0.f) continue;               // wholly behind
      if (d1 > d2) {
        const float f = std::max((d1 - 0.03125f) / (d1 - d2), 0.f);
        if (f > enterFrac) { enterFrac = f; hitNormal = n; hitTex = planes[pi].texinfo; }
      } else {
        const float f = std::min((d1 + 0.03125f) / (d1 - d2), 1.f);
        if (f < leaveFrac) leaveFrac = f;
      }
    }
    if (skip) return;
    if (!startOut) {  // the start is inside this solid
      best.startSolid = true;
      best.fraction = 0.f;
      best.endPos = a;
      best.hit = true;
      best.planeNormal = Vec3(0.f, 0.f, 0.f);
      return;
    }
    if (enterFrac < leaveFrac && enterFrac >= 0.f && enterFrac < best.fraction) {
      best.hit = true;
      best.fraction = enterFrac;
      best.planeNormal = hitNormal;
      best.texinfo = hitTex;
      best.endPos = start + (end - start) * enterFrac;
    }
  };
  // the brush planes grown by the box corner that lies furthest into the solid
  auto grow = [](Pl& p, const Vec3& mins, const Vec3& maxs) {
    p.dist -= (p.n.x > 0.f ? p.n.x * mins.x : p.n.x * maxs.x) +
              (p.n.y > 0.f ? p.n.y * mins.y : p.n.y * maxs.y) +
              (p.n.z > 0.f ? p.n.z * mins.z : p.n.z * maxs.z) + kDistEpsilon;
  };
  auto testBrush = [&](const Brush& brush) {
    if (((uint32_t)brush.contents & solidMask) == 0 || brush.numSides == 0) return;
    // only the world and the brush entities that block (not triggers etc.); an
    // entity's brushes are traced in its own frame (translated by its origin)
    if (brush.model < 0) return;
    const size_t mi = (size_t)brush.model;
    if (mi > 0 && (mi >= world.modelSolid.size() || !world.modelSolid[mi])) return;
    const Vec3 off = mi < world.modelOffset.size() ? world.modelOffset[mi] : Vec3(0.f, 0.f, 0.f);
    Pl planes[256];
    int count = 0;
    bool bad = false;
    for (uint32_t si = 0; si < brush.numSides; si++) {
      const uint32_t sideIdx = brush.firstSide + si;
      if (sideIdx >= world.brushSides.size()) { bad = true; break; }
      const Plane& pl = world.planes[world.brushSides[sideIdx].planeIndex];
      if (count >= 256) { bad = true; break; }
      planes[count].n = pl.normal;
      planes[count].dist = pl.dist;
      planes[count].texinfo = world.brushSides[sideIdx].texinfo;
      grow(planes[count], mins, maxs);
      count++;
    }
    if (bad || count == 0) return;
    firstHit(planes, count, start - off, end - off);
  };
  // displacement terrain: a slab under every triangle of the real surface. The
  // slab is built in the triangle's own frame: the top is the triangle's plane
  // (its normal on the air side, taken from the face), the bottom is kDispDepth
  // below it along that normal, and the three sides stand on the edges at right
  // angles to the triangle. This stays a bounded solid for any slope, cliffs and
  // overhangs included (sides built from the ground footprint collapse for steep
  // triangles and could face inwards, which made far-away points "inside").
  auto testDisp = [&](const DispTri& tri) {
    Vec3 n = (tri.v[1] - tri.v[0]).Cross(tri.v[2] - tri.v[0]);
    const float nl = n.Length();
    if (nl < 1e-6f) return;  // no area
    n = n * (1.f / nl);
    if (n.Dot(tri.out) < 0.f) n = n * -1.f;  // the air side is outside
    Pl planes[11];
    planes[0].n = n;
    planes[0].dist = n.Dot(tri.v[0]);
    planes[0].texinfo = tri.texinfo;
    grow(planes[0], mins, maxs);
    planes[1].n = n * -1.f;
    planes[1].dist = -(n.Dot(tri.v[0]) - kDispDepth);
    grow(planes[1], mins, maxs);
    const Vec3 centroid = (tri.v[0] + tri.v[1] + tri.v[2]) * (1.f / 3.f);
    bool degenerate = false;
    for (int e = 0; e < 3; e++) {
      const Vec3& va = tri.v[e];
      const Vec3& vb = tri.v[(e + 1) % 3];
      Vec3 m = n.Cross(vb - va);  // in the triangle's plane, at right angles to the edge
      const float ml = m.Length();
      if (ml < 1e-6f) { degenerate = true; break; }
      m = m * (1.f / ml);
      if (m.Dot(centroid - va) > 0.f) m = m * -1.f;  // face away from the triangle
      planes[2 + e].n = m;
      planes[2 + e].dist = m.Dot(va);
      grow(planes[2 + e], mins, maxs);
    }
    if (degenerate) return;
    // axial bevels around the slab (as VBSP bevels brushes): a box corner next
    // to a sloped triangle must not catch on the grown side planes in the air
    {
      Vec3 lo = tri.v[0], hi = tri.v[0];
      for (int k = 0; k < 3; k++)
        for (const Vec3& q : {tri.v[k], tri.v[k] - n * kDispDepth}) {
          lo = Vec3(std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z));
          hi = Vec3(std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z));
        }
      const Vec3 axes[6] = {Vec3(1, 0, 0), Vec3(-1, 0, 0), Vec3(0, 1, 0),
                            Vec3(0, -1, 0), Vec3(0, 0, 1), Vec3(0, 0, -1)};
      const float d[6] = {hi.x, -lo.x, hi.y, -lo.y, hi.z, -lo.z};
      for (int k = 0; k < 6; k++) {
        planes[5 + k].n = axes[k];
        planes[5 + k].dist = d[k];
        grow(planes[5 + k], mins, maxs);
      }
    }
    firstHit(planes, 11, start, end);
  };

  if (bruteForce) {
    for (const Brush& b : world.brushes) {
      testBrush(b);
      if (best.startSolid || (anyHit && best.hit)) return best;
    }
    return best;
  }
  // the candidates: the grid cells under the swept box, plus the unbounded items
  Accel& acc = AccelFor(world);
  const Vec3 sLo(std::min(start.x, end.x) + mins.x - 1.f, std::min(start.y, end.y) + mins.y - 1.f,
                 std::min(start.z, end.z) + mins.z - 1.f);
  const Vec3 sHi(std::max(start.x, end.x) + maxs.x + 1.f, std::max(start.y, end.y) + maxs.y + 1.f,
                 std::max(start.z, end.z) + maxs.z + 1.f);
  if (++acc.frame == 0) { std::fill(acc.stamp.begin(), acc.stamp.end(), 0u); acc.frame = 1; }
  auto visit = [&](uint32_t id) {
    if (acc.stamp[id] == acc.frame) return;
    acc.stamp[id] = acc.frame;
    if (acc.entity[id]) {  // a brush entity's box at the model's current origin
      const int32_t mi = world.brushes[id].model;
      const Vec3 off = mi > 0 && (size_t)mi < world.modelOffset.size() ? world.modelOffset[(size_t)mi] : Vec3(0, 0, 0);
      const Vec3 lo = acc.lo[id] + off, hi = acc.hi[id] + off;
      if (lo.x > sHi.x || hi.x < sLo.x || lo.y > sHi.y || hi.y < sLo.y || lo.z > sHi.z || hi.z < sLo.z) return;
    } else if (acc.lo[id].x > sHi.x || acc.hi[id].x < sLo.x || acc.lo[id].y > sHi.y ||
               acc.hi[id].y < sLo.y || acc.lo[id].z > sHi.z || acc.hi[id].z < sLo.z) {
      return;
    }
    if (id < acc.nBrushes) testBrush(world.brushes[id]);
    else testDisp(world.dispTris[id - acc.nBrushes]);
  };
  for (uint32_t id : acc.global) {
    visit(id);
    if (best.startSolid || (anyHit && best.hit)) return best;
  }
  const int cx0 = std::clamp((int)((sLo.x - acc.x0) / kCell), 0, acc.nx - 1);
  const int cx1 = std::clamp((int)((sHi.x - acc.x0) / kCell), 0, acc.nx - 1);
  const int cy0 = std::clamp((int)((sLo.y - acc.y0) / kCell), 0, acc.ny - 1);
  const int cy1 = std::clamp((int)((sHi.y - acc.y0) / kCell), 0, acc.ny - 1);
  for (int cy = cy0; cy <= cy1; cy++)
    for (int cx = cx0; cx <= cx1; cx++)
      for (uint32_t id : acc.cells[(size_t)cy * acc.nx + cx]) {
        visit(id);
        if (best.startSolid || (anyHit && best.hit)) return best;
      }

  return best;
}

uint32_t PointContents(const XWorld& world, const Vec3& point) {
  uint32_t result = 0;
  for (const Brush& b : world.brushes) {
    if (b.firstSide + b.numSides > world.brushSides.size()) continue;
    bool inside = true;
    for (uint32_t i = 0; i < b.numSides; i++) {
      const uint32_t si = b.firstSide + i;
      const uint32_t pi = world.brushSides[si].planeIndex;
      if (pi >= world.planes.size()) { inside = false; break; }
      const Plane& p = world.planes[pi];
      if (p.normal.Dot(point) - p.dist > kDistEpsilon) { inside = false; break; }
    }
    if (inside) result |= (uint32_t)b.contents;
  }
  return result;
}

std::vector<Vec3> BrushPoints(const XWorld& world, const Brush& b) {
  // no cap on the side count: a static prop's .phy piece (a cliff rock) has 60-200
  // planes, and a piece dropped here is a hole in the physics world that the
  // player's own trace (planes, no points) still has. Doubles: the rocks are far
  // from the origin, and the meeting points of near-parallel planes drift in floats.
  std::vector<Vec3> out;
  const uint32_t n = b.numSides;
  if (n < 4 || b.firstSide + n > world.brushSides.size()) return out;
  struct P { double nx, ny, nz, d; };
  std::vector<P> pl;
  pl.reserve(n);
  for (uint32_t i = 0; i < n; i++) {
    const uint32_t pi = world.brushSides[b.firstSide + i].planeIndex;
    if (pi < world.planes.size()) {
      const Plane& q = world.planes[pi];
      pl.push_back(P{q.normal.x, q.normal.y, q.normal.z, q.dist});
    }
  }
  const size_t m = pl.size();
  for (size_t i = 0; i < m; i++)
    for (size_t j = i + 1; j < m; j++) {
      const P &a = pl[i], &bb = pl[j];
      for (size_t k = j + 1; k < m; k++) {
        const P& c = pl[k];
        // b x c, c x a, a x b
        const double bcx = bb.ny * c.nz - bb.nz * c.ny, bcy = bb.nz * c.nx - bb.nx * c.nz, bcz = bb.nx * c.ny - bb.ny * c.nx;
        const double det = a.nx * bcx + a.ny * bcy + a.nz * bcz;
        if (std::fabs(det) < 1e-6) continue;
        const double cax = c.ny * a.nz - c.nz * a.ny, cay = c.nz * a.nx - c.nx * a.nz, caz = c.nx * a.ny - c.ny * a.nx;
        const double abx = a.ny * bb.nz - a.nz * bb.ny, aby = a.nz * bb.nx - a.nx * bb.nz, abz = a.nx * bb.ny - a.ny * bb.nx;
        const double inv = 1.0 / det;
        const double px = (bcx * a.d + cax * bb.d + abx * c.d) * inv;
        const double py = (bcy * a.d + cay * bb.d + aby * c.d) * inv;
        const double pz = (bcz * a.d + caz * bb.d + abz * c.d) * inv;
        bool inside = true;
        for (size_t q = 0; q < m && inside; q++)
          if (pl[q].nx * px + pl[q].ny * py + pl[q].nz * pz - pl[q].d > 0.05) inside = false;
        if (!inside) continue;
        const Vec3 p((float)px, (float)py, (float)pz);
        bool dup = false;
        for (const Vec3& o : out)
          if ((o - p).Dot(o - p) < 0.01f) { dup = true; break; }
        if (!dup) out.push_back(p);
      }
    }
  return out;
}

}  // namespace xs::collision
