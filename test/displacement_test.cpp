// Displacements: the grid layout of Source (no transposition), the cell split,
// and collision slabs that stay bounded for any slope (a vertical wall must not
// claim points far away; a flat floor must be landed on). Synthetic data only.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <vector>

#include "xsource/collision.hpp"
#include "xsource/xworld.hpp"

using namespace xs;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
bool Near(const Vec3& a, const Vec3& b) { return (a - b).Length() < 1e-3f; }

// a 256x256 floor face at z = 0 with a power-2 displacement (5x5 points)
XWorld FloorWorld(const std::vector<float>& dist) {
  XWorld w;
  w.vertices = {Vec3(0, 0, 0), Vec3(0, 256, 0), Vec3(256, 256, 0), Vec3(256, 0, 0)};
  w.planes.push_back(Plane{Vec3(0, 0, 1), 0.f, -1});
  Face f;
  f.verts = {0, 1, 2, 3};
  f.planeIndex = 0;
  f.dispinfo = 0;
  w.faces.push_back(f);
  DispInfo di;
  di.startPosition = Vec3(0, 0, 0);
  di.power = 2;
  di.vertStart = 0;
  w.dispInfos.push_back(di);
  for (int k = 0; k < 25; k++) {
    DispVert v;
    v.vec = Vec3(0, 0, 1);
    v.dist = dist.empty() ? 0.f : dist[(size_t)k];
    w.dispVerts.push_back(v);
  }
  return w;
}
}  // namespace

int main() {
  // layout: point i*n+j is step i along P0->P1 and step j towards P3->P2
  std::vector<float> d(25, 0.f);
  d[5] = 10.f;  // i = 1, j = 0
  XWorld w = FloorWorld(d);
  DispGrid g;
  Check(BuildDispGrid(w, 0, g) && g.n == 5, "a power-2 displacement is a 5x5 grid");
  Check(Near(g.flat[5], Vec3(0, 64, 0)), "point 5 lies a quarter along the edge P0->P1");
  Check(Near(g.pos[5], Vec3(0, 64, 10)), "point 5 carries its own offset (not transposed)");
  Check(Near(g.flat[1], Vec3(64, 0, 0)), "point 1 lies a quarter towards the edge P3->P2");

  // the split: an even cell goes from its first point to its fourth, an odd one
  // from its second point to its third (as Source does)
  std::vector<uint32_t> t;
  DispGridTriangles(3, t);
  const uint32_t want[] = {0, 3, 4, 0, 4, 1, 1, 4, 2, 2, 4, 5};
  bool same = t.size() >= 12;
  for (int k = 0; k < 12 && same; k++) same = t[(size_t)k] == want[k];
  Check(same, "cell split by the parity of the first point");

  // collision on a flat displacement: landed on from above, not claimed from far away
  XWorld floor = FloorWorld({});
  AddDisplacementCollision(floor);
  const Vec3 mins(-16, -16, 0), maxs(16, 16, 72);
  auto down = collision::TraceBoxBrushes(floor, mins, maxs, Vec3(128, 128, 50), Vec3(128, 128, -50));
  Check(down.hit && !down.startSolid && std::fabs(down.endPos.z) < 0.5f, "a flat displacement is landed on");
  auto above = collision::TraceBoxBrushes(floor, mins, maxs, Vec3(128, 128, 40), Vec3(128, 128, 40));
  Check(!above.startSolid, "a point above the floor is not inside it");

  // a vertical wall of triangles: bounded, it must not claim a point far from it
  XWorld wall;
  DispTri tri;
  tri.v[0] = Vec3(0, 0, 0);
  tri.v[1] = Vec3(0, 0, 200);
  tri.v[2] = Vec3(0, 200, 0);
  tri.out = Vec3(1, 0, 0);
  wall.dispTris.push_back(tri);
  auto farPoint = collision::TraceBoxBrushes(wall, Vec3(-1, -1, -1), Vec3(1, 1, 1),
                                             Vec3(0, 3000, 50), Vec3(0, 3000, 50));
  Check(!farPoint.startSolid, "a vertical triangle does not claim points far away");
  auto into = collision::TraceBoxBrushes(wall, Vec3(-1, -1, -1), Vec3(1, 1, 1), Vec3(40, 40, 40),
                                         Vec3(-40, 40, 40));
  Check(into.hit && into.endPos.x > 0.5f, "a vertical triangle stops a box from the air side");

  std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
