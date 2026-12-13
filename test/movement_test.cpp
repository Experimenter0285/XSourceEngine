// Walking movement tests against a synthetic floor/walls world: friction,
// step climbing, StayOnGround on a stair, air control cap. The movement model
// itself is in include/xsource/player_move.hpp. SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>

#include "xsource/collision.hpp"
#include "xsource/player_move.hpp"
#include "play_mode.hpp"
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
  AddBox(w, -5000, 5000, -5000, 5000, -100, 0);         // the floor, top at z = 0
  AddBox(w, 600, 700, -100, 100, 0, 300);              // a wall to stop against
  // a stair going up: steps of 8 units (under the 18 step height); the top
  // step runs on, so the walk up stays on it instead of dropping off
  AddBox(w, 0, 200, 300, 600, -100, 8);
  AddBox(w, 200, 400, 300, 600, -100, 16);
  AddBox(w, 400, 1500, 300, 600, -100, 24);
  AddBox(w, -300, 100, 900, 1200, -100, 64);           // a raised shelf: 64 tall
  AddBox(w, 300, 500, 900, 1200, -100, 26);            // a step: 26 tall (over the step height)
  const Vec3 mins(-16, -16, 0), maxs(16, 16, 72);
  auto box = [&](const Vec3& a, const Vec3& b) {
    return collision::TraceBoxBrushes(w, mins, maxs, a, b);
  };
  auto trace = [&](const Vec3& a, const Vec3& b) { return box(a, b); };
  movement::Params p;

  // 1) friction: a push then coasting to a full stop on the ground
  movement::State s;
  s.origin = Vec3(0, 0, 0.1f);
  s.onGround = true;
  for (int i = 0; i < 30; i++)
    movement::Step(s, Vec3(1, 0, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  CHECK(s.velocity.x > 100.f, "the player accelerates while walking");
  for (int i = 0; i < 600; i++)
    movement::Step(s, Vec3(0, 0, 0), 0.f, false, 1.f / 60.f, p, trace);
  CHECK(s.velocity.Length() < 0.1f, "friction stops the player completely");
  CHECK(s.onGround, "the stopped player stays on the ground");

  // 2) the jump speed is the set value at the first ground tick of the jump
  movement::State j;
  j.origin = Vec3(0, 0, 0.1f);
  movement::Step(j, Vec3(0, 0, 0), 0.f, true, 1.f / 60.f, p, trace);
  const float jumpV = std::sqrt(2.f * p.gravity * 21.f);  // 160 at the HL2 gravity
  CHECK(j.velocity.z > jumpV - 15.f, "the jump applies the jump speed on ground");
  CHECK(j.jumped, "the step reports the jump");
  // the second press in the air must not jump again
  movement::Step(j, Vec3(0, 0, 0), 0.f, true, 1.f / 60.f, p, trace);
  CHECK(j.velocity.z < jumpV - 8.f && !j.jumped, "a jump pressed in air does not re-launch");

  // 3) the air control cap: the wish speed in air never jumps to max instantly
  movement::State a;
  a.origin = Vec3(-200, 0, 100);  // in the air, falling
  movement::Step(a, Vec3(0, 0, 0), 0.f, false, 1.f / 60.f, p, trace);  // one falling tick
  for (int i = 0; i < 5; i++)
    movement::Step(a, Vec3(1, 0, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  const float wishDot = a.velocity.Dot(Vec3(1, 0, 0));
  CHECK(wishDot < movement::Params{}.airWishCap + 30.f,
        "air acceleration stays limited per tick");

  // 4) stairs up: the step climb carries the player onto each step
  movement::State st;
  st.origin = Vec3(100, 450, 0.1f);  // before the 8-unit step going +x
  for (int i = 0; i < 600 && st.origin.x < 500.f; i++)
    movement::Step(st, Vec3(1, 0, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  CHECK(st.origin.x > 480.f, "the player walks up over the whole stair");
  CHECK(std::fabs(st.origin.z - 24.f) < 4.f, "the player ends on the top step");
  CHECK(st.onGround, "the stair walk stays grounded");

  // 5) walks down the stair grounded too (StayOnGround)
  movement::State sd = st;
  for (int i = 0; i < 600 && sd.origin.x > 40.f; i++)
    movement::Step(sd, Vec3(-1, 0, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  CHECK(sd.origin.x <= 40.f, "the player walks back down the stair");
  CHECK(sd.onGround, "the walk down stays grounded (no hops)");

  // 6) a tall step (26) does not climb: the wall stops the walk from the side
  movement::State t26;
  t26.origin = Vec3(700, 1050, 0.1f);
  for (int i = 0; i < 180; i++)
    movement::Step(t26, Vec3(-1, 0, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  CHECK(t26.origin.x > 500.f, "a step over the step height blocks the walk");
  CHECK(t26.origin.z < 2.f, "the blocked walk does not climb");

  // 7) the 64 shelf stops too
  movement::State sh;
  sh.origin = Vec3(0, 850, 0.1f);
  for (int i = 0; i < 180; i++)
    movement::Step(sh, Vec3(0, 1, 0), p.maxSpeed, false, 1.f / 60.f, p, trace);
  CHECK(sh.origin.y < 890.f, "a 64-unit shelf blocks the walk");

  // 8) water contents: the player enters swim mode and can rise with jump
  {
    XWorld waterWorld;
    AddBox(waterWorld, -256, 256, -256, 256, -128, 128);
    waterWorld.brushes.back().contents = collision::kContentsWater;
    xs::play::SourcePlayer swimmer;
    const float feet[3] = {0.f, 0.f, 0.f};
    CHECK(swimmer.Init(waterWorld, feet), "player initializes in a non-solid water volume");
    CHECK(swimmer.GetWaterLevel() == xs::play::SourcePlayer::WaterLevel::Eyes,
          "player reports eyes submerged when all sample points are in water");
    swimmer.SetWish(1.f, 0.f, false);
    swimmer.SetJumpHeld(true);
    swimmer.Tick(0.15f);
    CHECK(swimmer.InWater(), "player remains in water during swim movement");
    float waterFeet[3];
    swimmer.SimFeet(waterFeet);
    CHECK(waterFeet[2] > 0.f, "jump/upstroke swims upward");
    const float dryFeet[3] = {0.f, 0.f, 200.f};
    swimmer.Teleport(dryFeet);
    swimmer.Tick(0.03f);
    CHECK(!swimmer.InWater(), "player leaves water state outside the volume");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
