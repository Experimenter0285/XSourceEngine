// Ducking tests for the demo-level SourcePlayer (apps/xs_demo/play_mode.hpp):
// the hull switch 72->36, the eye lerp 64->28 over 0.2 s, the ducked ground
// speed cropped to a third, unducking blocked under a low ceiling.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "play_mode.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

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
  AddBox(w, -5000, 5000, -5000, 5000, -100, 0);          // the floor, top at z = 0
  AddBox(w, -200, 200, -100, 300, 40, 600);              // a low ceiling (40 over the floor)
  const float dt = 1.f / 60.f;

  play::SourcePlayer p;
  std::string err;
  const float spawn[3] = {0.f, -400.f, 0.1f};  // an open spot, far from the ceiling
  CHECK(p.Init(w, spawn, &err), "the player initializes");
  p.SetSuit(true);  // the HL2 speeds with the HEV suit (190 walk; without it 150)
  CHECK(std::fabs(p.EyeHeight() - 64.f) < 0.01f, "the stand eye sits at 64");

  // duck on the ground (CGameMovement::Duck): the stand hull stays while the
  // eye sinks over TIME_TO_DUCK 0.4 s, then the hull switches
  p.SetDuck(true);
  p.Tick(dt);
  CHECK(!p.IsDucked(), "the ground duck does not switch the hull at once");
  const float eyeMid = p.EyeHeight();
  CHECK(eyeMid < 64.f && eyeMid > 28.f, "the eye lerps down while ducking in");
  for (int i = 0; i < 30; i++) p.Tick(dt);  // half a second: done
  CHECK(p.IsDucked(), "the duck finishes after 0.4 s");
  CHECK(std::fabs(p.EyeHeight() - 28.f) < 0.01f, "the ducked eye rests at 28");

  // the ducked ground speed: a third of the walk speed (HandleDuckingSpeedCrop)
  p.SetWish(1.f, 0.f, false);
  p.SetGravity(800.f);
  for (int i = 0; i < 90; i++) p.Tick(dt);
  float vel[3];
  p.Velocity(vel);
  const float duckSpeed = std::sqrt(vel[0] * vel[0] + vel[1] * vel[1]);
  CHECK(duckSpeed > 50.f && duckSpeed < 75.f,
        "the ducked walk runs at about a third of the walk speed");
  p.SetWish(0.f, 0.f, false);
  for (int i = 0; i < 60; i++) p.Tick(dt);

  // under the 40-high ceiling (y -100..300) the stand hull does not fit: walk
  // in ducked from the open side, then release the button
  const float nearCeil[3] = {0.f, -140.f, 0.1f};
  p.Teleport(nearCeil);
  p.SetDuck(true);
  for (int i = 0; i < 40; i++) p.Tick(dt);
  CHECK(p.IsDucked(), "ducked next to the ceiling");
  p.SetWish(0.f, 1.f, false);
  for (int i = 0; i < 120; i++) p.Tick(dt);  // ~2 s at a third of the speed
  p.SetWish(0.f, 0.f, false);
  float f0[3];
  p.Feet(f0);
  CHECK(f0[1] > -100.f, "the ducked player went under the ceiling");
  p.SetDuck(false);
  for (int i = 0; i < 30; i++) p.Tick(dt);
  CHECK(p.IsDucked(), "unducking under a low ceiling is refused");
  CHECK(p.EyeHeight() < 40.f, "the blocked unduck keeps the eye low");

  // unducking in the open: the eye rises over TIME_TO_UNDUCK, the hull grows back
  const float open[3] = {0.f, -400.f, 0.1f};
  p.Teleport(open);
  p.SetDuck(true);
  for (int i = 0; i < 40; i++) p.Tick(dt);
  p.SetDuck(false);
  bool sawMid = false;
  for (int i = 0; i < 60; i++) {
    p.Tick(dt);
    if (p.EyeHeight() > 28.5f && p.EyeHeight() < 63.f) sawMid = true;
  }
  CHECK(!p.IsDucked(), "unducking in the open succeeds");
  CHECK(std::fabs(p.EyeHeight() - 64.f) < 0.01f, "the eye returns to 64");
  CHECK(sawMid, "the eye passes through the lerp values on the way up");

  // the duck in the air finishes at once and pulls the feet up by 36 (the
  // crouch jump); the release in the air drops them back
  p.Teleport(open);
  p.SetGravity(600.f);
  for (int i = 0; i < 10; i++) p.Tick(dt);
  p.Jump();
  p.Tick(dt);
  float a0[3];
  p.SimFeet(a0);
  p.SetDuck(true);
  p.Tick(dt);
  float a1[3];
  p.SimFeet(a1);
  CHECK(p.IsDucked(), "the duck in the air finishes at once");
  CHECK(a1[2] - a0[2] > 30.f, "the feet come up by the hull difference");
  float apex = a1[2];
  for (int i = 0; i < 40; i++) {
    p.Tick(dt);
    float f[3];
    p.Feet(f);
    apex = std::max(apex, f[2]);
  }
  CHECK(apex > 21.f + 30.f, "the crouch jump lifts the feet past 50 units");
  p.SetDuck(false);
  for (int i = 0; i < 120; i++) p.Tick(dt);
  CHECK(!p.IsDucked() && p.OnGround(), "the player lands standing");

  // a jump pressed while the hull is growing back is blocked (duckingUp)
  p.Teleport(open);
  p.SetDuck(true);
  for (int i = 0; i < 40; i++) p.Tick(dt);
  p.SetDuck(false);
  p.Jump();
  p.Tick(dt);
  float v0[3];
  p.Velocity(v0);
  CHECK(v0[2] < 100.f, "a jump during unducking is blocked");
  for (int i = 0; i < 60; i++) p.Tick(dt);
  CHECK(p.OnGround(), "the player settles after the blocked jump");
  p.Jump();
  p.Tick(dt);
  float v1[3];
  p.Velocity(v1);
  CHECK(v1[2] > 140.f, "a jump after unducking completes works (HL2: 160)");

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
