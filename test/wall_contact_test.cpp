// Regression test: a player touching a wall is not "stuck in" it, moving into it
// is blocked at contact, sliding and moving away are free, and a player deep inside
// geometry is moved out (movement::Unstick). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>

#include "xsource/collision.hpp"
#include "xsource/player_move.hpp"
#include "xsource/xworld.hpp"

using namespace xs;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}

// one box brush: x in [x0,x1], y in [y0,y1], z in [z0,z1]
void AddBox(XWorld& w, float x0, float x1, float y0, float y1, float z0, float z1) {
  const Vec3 n[6] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
  const float d[6] = {-x0, x1, -y0, y1, -z0, z1};
  Brush b;
  b.firstSide = (uint32_t)w.brushSides.size();
  b.numSides = 6;
  b.contents = 1;
  for (int i = 0; i < 6; i++) {
    w.planes.push_back(Plane{n[i], d[i], -1});
    BrushSide bs;
    bs.planeIndex = (uint16_t)(w.planes.size() - 1);
    w.brushSides.push_back(bs);
  }
  w.brushes.push_back(b);
}
}  // namespace

int main() {
  XWorld w;
  AddBox(w, 0, 10, -100, 100, -100, 100);  // a wall at x in [0, 10]
  const Vec3 mins(-16, -16, 0), maxs(16, 16, 72);
  auto box = [&](const Vec3& a, const Vec3& b) {
    return collision::TraceBoxBrushes(w, mins, maxs, a, b);
  };

  // standing exactly against the wall: not inside it
  Check(!box(Vec3(-16, 0, 30), Vec3(-16, 0, 30)).startSolid, "touching a wall is not start-solid");
  // moving into the wall from contact: blocked at once
  auto into = box(Vec3(-16, 0, 30), Vec3(14, 0, 30));
  Check(into.hit && into.fraction < 0.01f, "moving into the wall from contact is blocked");
  // sliding along the wall, and moving away from it: no hit
  Check(!box(Vec3(-16, 0, 30), Vec3(-16, 40, 30)).hit, "sliding along the wall is free");
  Check(!box(Vec3(-16, 0, 30), Vec3(-60, 0, 30)).hit, "moving away from the wall is free");
  // a few units away: the hit is where the box meets the face
  auto near = box(Vec3(-40, 0, 30), Vec3(-10, 0, 30));
  Check(near.hit && near.fraction > 0.5f && near.fraction < 0.9f, "a hit a few units away is at the face");

  // deep inside: Unstick moves the player to a free point outside the wall
  movement::State st;
  st.origin = Vec3(5, 0, 30);
  Check(movement::Unstick(st, box), "Unstick moves a player out of the wall");
  Check(!box(st.origin, st.origin).startSolid, "the new position is free");
  // a free player is not moved
  movement::State ok;
  ok.origin = Vec3(-60, 0, 30);
  Check(!movement::Unstick(ok, box) && ok.origin.x == -60.f, "Unstick leaves a free player alone");

  std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
