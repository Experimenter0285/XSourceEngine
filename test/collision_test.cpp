// Box collision and walking movement on a synthetic floor brush (no game data).
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>

#include "xsource/collision.hpp"
#include "xsource/player_move.hpp"
#include "xsource/xworld.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

// one box brush: x in [x0,x1], y in [y0,y1], z in [z0,z1]
void AddBox(xs::XWorld& w, float x0, float x1, float y0, float y1, float z0, float z1) {
  using namespace xs;
  const Vec3 n[6] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
  const float d[6] = {-x0, x1, -y0, y1, -z0, z1};
  Brush b;
  b.firstSide = (uint32_t)w.brushSides.size();
  b.numSides = 6;
  b.contents = 1;
  for (int i = 0; i < 6; i++) {
    w.planes.push_back(Plane{n[i], d[i], -1});
    BrushSide bs;
    bs.planeIndex = (uint32_t)(w.planes.size() - 1);
    w.brushSides.push_back(bs);
  }
  w.brushes.push_back(b);
}
}  // namespace

int main() {
  using namespace xs;
  XWorld w;
  AddBox(w, -5000, 5000, -5000, 5000, -100, 0);  // the floor: its top face is at z = 0 (wide: the walk runs far)
  const Vec3 mins(-16, -16, 0), maxs(16, 16, 72);  // the player's box, origin at the feet
  auto box = [&](const Vec3& a, const Vec3& b) {
    return collision::TraceBoxBrushes(w, mins, maxs, a, b);
  };

  // trace down onto the floor
  collision::TraceResult t = box(Vec3(0, 0, 50), Vec3(0, 0, -50));
  CHECK(t.hit, "downward trace hits the floor");
  CHECK(std::fabs(t.fraction - 0.5f) < 0.01f, "hit at the middle of the segment");
  CHECK(std::fabs(t.planeNormal.z - 1.f) < 1e-4f, "normal points up");
  CHECK(!box(Vec3(0, 0, 50), Vec3(0, 0, 10)).hit, "segment above the floor is clear");
  CHECK(box(Vec3(0, 0, -5), Vec3(0, 0, 5)).startSolid, "start inside the floor is reported");

  // point contents: water is non-solid but is reported by the convex brush query
  {
    XWorld water;
    AddBox(water, -32, 32, -32, 32, -16, 16);
    water.brushes.back().contents = collision::kContentsWater;
    CHECK((collision::PointContents(water, Vec3(0, 0, 0)) & collision::kContentsWater) != 0,
          "point contents reports water inside a brush");
    CHECK(collision::PointContents(water, Vec3(40, 0, 0)) == 0,
          "point contents reports empty space outside a brush");
    CHECK((collision::PointContents(water, Vec3(32, 0, 0)) & collision::kContentsWater) != 0,
          "point contents includes a point on the water boundary");
    CHECK(!collision::TraceBoxBrushes(water, Vec3(0, 0, 0), Vec3(0, 0, 0), Vec3(-40, 0, 0), Vec3(40, 0, 0)).hit,
          "water contents do not become solid movement collision");
  }

  auto trace = [&](const Vec3& a, const Vec3& b) { return box(a, b); };
  movement::Params p;
  movement::State s;
  s.origin = Vec3(0, 0, 200);
  for (int i = 0; i < 180; i++) movement::Step(s, Vec3(0, 0, 0), 0.f, false, 1.f / 60.f, p, trace);
  CHECK(s.onGround, "player lands on the floor");
  CHECK(std::fabs(s.origin.z) < 1.5f, "player rests at floor height");

  const float x0 = s.origin.x;
  for (int i = 0; i < 60; i++)
    movement::Step(s, Vec3(1, 0, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  CHECK(s.origin.x - x0 > 150.f, "walking covers a good distance in a second");
  CHECK(std::fabs(s.origin.z) < 1.5f, "walking keeps the player on the floor");

  movement::Step(s, Vec3(0, 0, 0), 0.f, true, 1.f / 60.f, p, trace);
  float apex = 0.f;
  for (int i = 0; i < 120; i++) {
    movement::Step(s, Vec3(0, 0, 0), 0.f, false, 1.f / 60.f, p, trace);
    if (s.origin.z > apex) apex = s.origin.z;
  }
  CHECK(apex > 17.f && apex < 25.f, "jump apex is about v^2 / 2g (~21 units, HL2: 160 at 600)");
  CHECK(s.onGround, "player lands again after the jump");

  // a static prop's .phy piece of many planes (a cliff rock): BrushPoints must
  // give its corners (it once returned none above 64 sides, and the piece was
  // missing from the physics world while the player's trace still had it)
  {
    XWorld rock;
    Brush b;
    b.firstSide = 0;
    b.contents = 1;
    b.model = 0;
    const int sides = 90;
    const Vec3 c(4000.f, -3000.f, 120.f);  // far from the origin, as the rocks are
    for (int i = 0; i < sides; i++) {
      const float a = 6.2831853f * (float)i / (float)sides;
      const Vec3 n(std::cos(a), std::sin(a), 0.f);
      rock.planes.push_back(Plane{n, n.Dot(c) + 64.f, -1});
    }
    rock.planes.push_back(Plane{Vec3(0, 0, 1), c.z + 32.f, 2});
    rock.planes.push_back(Plane{Vec3(0, 0, -1), -(c.z - 32.f), 2});
    for (uint32_t i = 0; i < rock.planes.size(); i++) {
      BrushSide bs;
      bs.planeIndex = i;
      rock.brushSides.push_back(bs);
    }
    b.numSides = (uint32_t)rock.planes.size();
    rock.brushes.push_back(b);
    const std::vector<Vec3> pts = collision::BrushPoints(rock, rock.brushes[0]);
    CHECK(pts.size() == (size_t)sides * 2, "a 92-sided brush has its 180 corners");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
