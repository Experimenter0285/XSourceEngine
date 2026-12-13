// xsource: collision of static props (see prop_collision.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/prop_collision.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

#include "xsource/studio_model.hpp"

namespace xs {

namespace {

constexpr int kSolidNone = 0;
constexpr int kSolidBox = 2;
constexpr int kSolidPhysics = 6;

// the 12 triangles of the box mins..maxs, as corners 0..7 (bit 0 x, bit 1 y, bit 2 z)
const uint32_t kBoxTris[36] = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                               2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};

struct ModelCollision {
  bool loaded = false;
  std::vector<StudioHull> hulls;  // empty: no .phy
  Vec3 mins, maxs;                // the drawn mesh's box
  bool haveBox = false;
};

}  // namespace

void AddConvexBrush(XWorld& w, const std::vector<Vec3>& pts, const std::vector<uint32_t>& tris) {
  if (pts.size() < 4 || tris.size() < 12) return;
  Vec3 centre(0.f, 0.f, 0.f);
  for (const Vec3& p : pts) centre = centre + p;
  centre = centre * (1.f / (float)pts.size());
  std::vector<Plane> planes;
  for (size_t t = 0; t + 2 < tris.size(); t += 3) {
    const Vec3& a = pts[tris[t]];
    Vec3 n = (pts[tris[t + 1]] - a).Cross(pts[tris[t + 2]] - a);
    const float len = n.Length();
    if (len < 1e-6f) continue;
    n = n * (1.f / len);
    if (n.Dot(centre - a) > 0.f) n = n * -1.f;  // away from the inside
    const float dist = n.Dot(a);
    bool same = false;
    for (const Plane& q : planes)
      if (q.normal.Dot(n) > 0.9999f && std::fabs(q.dist - dist) < 0.01f) same = true;
    if (!same) planes.push_back(Plane{n, dist, -1});
  }
  if (planes.size() < 4) return;  // flat or broken: not a solid
  // axial bevel planes at the hull's extremes (VBSP adds them to every brush):
  // without them the box-grown planes of slanted faces reach past the hull's
  // corners, the player hangs in the air near edges and loses the ground
  Vec3 lo = pts[0], hi = pts[0];
  for (const Vec3& p : pts) {
    lo = Vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
    hi = Vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
  }
  const Plane axial[6] = {{Vec3(1, 0, 0), hi.x, 0},  {Vec3(-1, 0, 0), -lo.x, 0},
                          {Vec3(0, 1, 0), hi.y, 1},  {Vec3(0, -1, 0), -lo.y, 1},
                          {Vec3(0, 0, 1), hi.z, 2},  {Vec3(0, 0, -1), -lo.z, 2}};
  for (const Plane& ax : axial) {
    bool same = false;
    for (const Plane& q : planes)
      if (q.normal.Dot(ax.normal) > 0.9999f && std::fabs(q.dist - ax.dist) < 0.01f) same = true;
    if (!same) planes.push_back(ax);
  }
  Brush b;
  b.firstSide = (uint32_t)w.brushSides.size();
  b.numSides = (uint32_t)planes.size();
  b.contents = 1;  // solid
  b.model = 0;     // part of the static world collision (at the origin)
  for (const Plane& p : planes) {
    w.planes.push_back(p);
    BrushSide side;
    side.planeIndex = (uint32_t)(w.planes.size() - 1);
    w.brushSides.push_back(side);
  }
  w.brushes.push_back(b);
}

void AddStaticPropCollision(XWorld& w, const std::vector<StaticProp>& props,
                            const source::GameFileSystem& fs, PropCollisionStats* stats) {
  PropCollisionStats st;
  std::map<std::string, ModelCollision> models;
  for (const StaticProp& sp : props) {
    if (sp.solid == kSolidNone) {
      st.notSolid++;
      continue;
    }
    ModelCollision& mc = models[sp.model];
    if (!mc.loaded) {
      mc.loaded = true;
      LoadStudioCollision(fs, sp.model, mc.hulls);
      StudioModel m;
      if (LoadStudioModel(fs, sp.model, m)) {
        mc.mins = m.mins;
        mc.maxs = m.maxs;
        mc.haveBox = true;
      }
    }
    float r[3][3];
    AngleMatrix(sp.angles, r);
    auto place = [&](const Vec3& p) {
      const Vec3 q = p * sp.scale;
      return Vec3(r[0][0] * q.x + r[0][1] * q.y + r[0][2] * q.z + sp.origin.x,
                  r[1][0] * q.x + r[1][1] * q.y + r[1][2] * q.z + sp.origin.y,
                  r[2][0] * q.x + r[2][1] * q.y + r[2][2] * q.z + sp.origin.z);
    };
    if (sp.solid == kSolidPhysics && !mc.hulls.empty()) {
      for (const StudioHull& h : mc.hulls) {
        std::vector<Vec3> pts;
        pts.reserve(h.points.size());
        for (const Vec3& p : h.points) pts.push_back(place(p));
        const size_t before = w.brushes.size();
        AddConvexBrush(w, pts, h.tris);
        if (w.brushes.size() > before) st.pieces++;
      }
      st.props++;
    } else if (mc.haveBox && (sp.solid == kSolidBox || sp.solid == kSolidPhysics)) {
      // the bounding box, turned with the prop (also for physics props without a .phy)
      std::vector<Vec3> pts;
      for (int c = 0; c < 8; c++)
        pts.push_back(place(Vec3((c & 1) ? mc.maxs.x : mc.mins.x, (c & 2) ? mc.maxs.y : mc.mins.y,
                                 (c & 4) ? mc.maxs.z : mc.mins.z)));
      AddConvexBrush(w, pts, std::vector<uint32_t>(kBoxTris, kBoxTris + 36));
      st.boxes++;
      st.props++;
      st.pieces++;
    } else {
      st.failed++;
    }
  }
  if (stats) *stats = st;
}

}  // namespace xs
