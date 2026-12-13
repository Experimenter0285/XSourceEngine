// Derived navmesh/A* tests: convex grid areas, obstacle blocking, path
// smoothing and NPC movement along a path.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "nav_mesh.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

// a synthetic 512x512 floor with a solid 80x80 pillar at the origin
bool Floor(float x, float y, float& z) {
  if (std::fabs(x) < 40.f && std::fabs(y) < 40.f) return false;
  z = 0.f;
  return true;
}
bool Clear(const xs::Vec3& a, const xs::Vec3& b) {
  for (int i = 0; i <= 16; i++) {
    const float t = (float)i / 16.f;
    const float x = a.x + (b.x - a.x) * t;
    const float y = a.y + (b.y - a.y) * t;
    if (std::fabs(x) < 40.f && std::fabs(y) < 40.f) return false;
  }
  return true;
}

void TestObstaclePath() {
  xs::nav::Mesh mesh;
  mesh.Build(xs::Vec3(0, 0, 0), 240.f, 32.f, Floor, Clear);
  CHECK(mesh.Count() > 0, "navmesh has convex areas");
  CHECK(mesh.WalkableCount() > 0 && mesh.WalkableCount() < mesh.Count(), "pillar cells are not walkable");
  const auto path = mesh.FindPath(xs::Vec3(-200, 0, 0), xs::Vec3(200, 0, 0));
  CHECK(path.size() >= 3, "A* returns a multi-segment path around the pillar");
  bool detour = false;
  for (const xs::Vec3& p : path)
    if (std::fabs(p.y) > 40.f) detour = true;
  CHECK(detour, "path leaves the straight line to avoid the obstacle");
  CHECK(Clear(path.front(), path.back()) == false, "the raw start-goal line is blocked");
  for (size_t i = 0; i + 1 < path.size(); i++)
    CHECK(Clear(path[i], path[i + 1]), "each smoothed segment is clear");
}

void TestMovement() {
  const std::vector<xs::Vec3> path = {xs::Vec3(100, 0, 0), xs::Vec3(200, 0, 0)};
  std::vector<xs::Vec3> p = path;
  xs::Vec3 feet(0, 0, 0), eye(0, 0, 36);
  size_t idx = 0;
  const auto clearAll = [](const xs::Vec3&, const xs::Vec3&) { return true; };
  CHECK(xs::nav::MoveAlongPath(feet, eye, p, idx, 100.f, 0.5f, clearAll), "path movement step");
  CHECK(std::fabs(feet.x - 50.f) < 0.01f, "movement uses speed * dt");
  CHECK(std::fabs(eye.z - 36.f) < 0.01f, "eye follows feet");
  CHECK(xs::nav::MoveAlongPath(feet, eye, p, idx, 100.f, 2.f, clearAll), "second path step");
  CHECK(std::fabs(feet.x - 100.f) < 0.01f, "second path step reaches the first waypoint");
}

void PutU32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (i * 8)));
}
void PutF(std::vector<uint8_t>& b, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  PutU32(b, v);
}
void PutArea(std::vector<uint8_t>& b, uint32_t id, float nwx, float nwy, float sex, float sey,
             uint32_t eastLink) {
  PutU32(b, id);
  PutU32(b, 0);  // flags
  PutF(b, nwx); PutF(b, nwy); PutF(b, 0.f);
  PutF(b, sex); PutF(b, sey); PutF(b, 0.f);
  PutF(b, 0.f); PutF(b, 0.f);  // ne/sw heights
  for (int d = 0; d < 4; d++) {
    PutU32(b, d == 1 && eastLink ? 1u : 0u);
    if (d == 1 && eastLink) PutU32(b, eastLink);
  }
  b.push_back(0);  // hiding spots
  PutU32(b, 0);    // encounters
  b.push_back(0); b.push_back(0);  // place
  PutU32(b, 0); PutU32(b, 0);      // ladders
  PutF(b, 0.f); PutF(b, 0.f);      // earliest occupy
  PutF(b, 0.f); PutF(b, 0.f); PutF(b, 0.f); PutF(b, 0.f);  // light
  PutU32(b, 0);  // visible areas
  PutU32(b, 0);  // inherit
}

void TestSourceNavLoad() {
  std::vector<uint8_t> b;
  PutU32(b, 0xFEEDFACEu);
  PutU32(b, 16);   // version
  PutU32(b, 0);    // sub-version
  PutU32(b, 0);    // BSP size
  b.push_back(0);  // analyzed
  b.push_back(0); b.push_back(0);  // place directory count
  b.push_back(0);  // has unnamed areas (version > 11)
  PutU32(b, 2);    // two areas
  PutArea(b, 1, -100, -20, -20, 20, 2);
  PutArea(b, 2, 20, -20, 100, 20, 1);
  xs::nav::Mesh mesh;
  CHECK(mesh.LoadSourceNav(b), "load Source v16 nav file");
  CHECK(mesh.Count() == 2 && mesh.WalkableCount() == 2, "source nav areas loaded");
  const auto path = mesh.FindPath(xs::Vec3(-50, 0, 0), xs::Vec3(50, 0, 0));
  CHECK(path.size() >= 2, "A* follows the loaded source links");
}

void TestSyntheticNoPath() {
  xs::nav::Mesh mesh;
  const auto wallFloor = [](float x, float, float& z) {
    if (std::fabs(x) < 40.f) return false;
    z = 0.f;
    return true;
  };
  const auto wallClear = [](const xs::Vec3& a, const xs::Vec3& b) {
    for (int i = 0; i <= 16; i++) {
      const float t = (float)i / 16.f;
      if (std::fabs(a.x + (b.x - a.x) * t) < 40.f) return false;
    }
    return true;
  };
  mesh.Build(xs::Vec3(0, 0, 0), 64.f, 32.f, wallFloor, wallClear);
  const auto path = mesh.FindPath(xs::Vec3(-100, 0, 0), xs::Vec3(100, 0, 0));
  CHECK(path.empty() || path.size() == 1, "no path through a full-height wall");
}

}  // namespace

int main() {
  TestObstaclePath();
  TestSourceNavLoad();
  TestMovement();
  TestSyntheticNoPath();
  if (g_fail == 0) std::printf("navmesh tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
