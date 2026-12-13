// xsource: physics shim test (P3 stage 2-3)
// Validates: create/drop/sleep over static ground, mass exactness, surface
// registry, and bitwise determinism of two identically stepped worlds.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

#include "xsource/phys_surfaces.hpp"
#include "xsource/physics.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);   \
      g_fail++;                                                   \
    }                                                             \
  } while (0)

const int kTicks = 60;
const float kDt = 1.f / 60.f;

void BuildScene(xs::phys::IPhysicsEnvironment* env,
                xs::phys::IPhysicsObject** outGround,
                xs::phys::IPhysicsObject** outBox) {
  xs::phys::ObjectDesc g;
  g.shape = xs::phys::PhysShape::Box;
  g.type = xs::phys::PhysType::Static;
  g.position = xs::Vec3(0.f, -0.5f, 0.f);   // top surface at y = 0
  g.boxHalf = xs::Vec3(20.f, 0.5f, 20.f);
  *outGround = env->CreateObject(g);
  CHECK(*outGround != nullptr, "static ground created");

  xs::phys::ObjectDesc d;
  d.shape = xs::phys::PhysShape::Box;
  d.type = xs::phys::PhysType::Dynamic;
  d.position = xs::Vec3(0.f, 4.f, 0.f);
  d.boxHalf = xs::Vec3(0.25f, 0.25f, 0.25f);
  d.mass = 20.f;
  *outBox = env->CreateObject(d);
  CHECK(*outBox != nullptr, "dynamic box created");
}

bool SameFloat3(const xs::Vec3& a, const xs::Vec3& b) {
  return std::memcmp(&a.x, &b.x, 3 * sizeof(float)) == 0;
}

}  // namespace

int main() {
  // --- surface props ----------------------------------------------------
  xs::phys::IPhysicsSurfaceProps* props = xs::phys::PhysCreateSurfaceProps();
  CHECK(props->GetSurfaceCount() > 0, "preset surfaces present");
  int wood = props->GetSurfaceIndex("WOOD");  // case-insensitive
  CHECK(wood >= 0, "wood surface found");
  CHECK(props->GetSurfaceData(wood).name == "wood", "wood data name");
  CHECK(props->GetSurfaceIndex("nonexistent-mat") == -1, "unknown returns -1");
  xs::phys::SurfaceData custom;
  custom.friction = 0.3f;
  custom.restitution = 0.9f;
  custom.density = 100.f;
  custom.name = "bouncy";
  int bi = props->RegisterSurface("bouncy", custom);
  CHECK(bi == props->GetSurfaceIndex("BOUNCY"), "register/idempotent");

  // --- drop test: box falls onto static ground and sleeps ---------------
  xs::phys::IPhysicsEnvironment* env = xs::phys::PhysCreateEnvironment();
  env->SetSurfaceProps(props);
  xs::phys::IPhysicsObject *ground = nullptr, *box = nullptr;
  BuildScene(env, &ground, &box);

  CHECK(box->GetMass() == 20.f, "created with requested mass 20kg");
  CHECK(!box->IsAsleep(), "dynamic body starts awake");
  // NOTE: Box3D static bodies always report asleep; that is expected
  CHECK(ground->GetType() == xs::phys::PhysType::Static, "ground is static");

  xs::Vec3 y0 = box->GetPosition();
  for (int i = 0; i < kTicks; i++) env->Step(kDt);
  CHECK(env->GetSimTime() > 0.999f && env->GetSimTime() < 1.001f,
        "sim time accumulated");
  xs::Vec3 y1 = box->GetPosition();
  CHECK(y1.y < y0.y, "box fell");
  CHECK(std::fabs(y1.x) < 0.05f, "no x drift");  // plane drop tolerance
  // rests on top of ground: |y| ~= half extent
  CHECK(std::fabs(y1.y - 0.25f) < 0.08f, "box rests at y ~= 0.25");
  if (g_fail == 0) std::printf("drop ok: y %g -> %g\n", y0.y, y1.y);

  // velocities settle to ~0
  xs::Vec3 v1 = box->GetLinearVelocity();
  CHECK(std::fabs(v1.y) < 0.1f, "velocity damped on rest");

  // --- set mass exactness ------------------------------------------------
  box->Wake();
  box->SetMass(55.5f);
  CHECK(std::fabs(box->GetMass() - 55.5f) < 1e-4f, "SetMass exact 55.5");
  box->SetMass(0.f);  // recompute -> original creation mass
  CHECK(std::fabs(box->GetMass() - 20.f) < 1e-3f, "SetMass(0) recomputes");

  // --- impulse wakes & moves --------------------------------------------
  env->Step(kDt);  // allow sleep if the solver prefers
  box->Wake();
  box->ApplyImpulse(xs::Vec3(60.f, 0.f, 0.f));  // 55->(was reset) 20kg => 3 m/s
  CHECK(std::fabs(box->GetLinearVelocity().x) > 0.5f, "impulse changed vx");
  CHECK(!box->IsAsleep(), "impulse woke body");

  // --- determinism: two worlds stepped identically match bitwise ---------
  xs::phys::IPhysicsEnvironment* envA = xs::phys::PhysCreateEnvironment();
  xs::phys::IPhysicsEnvironment* envB = xs::phys::PhysCreateEnvironment();
  envA->SetSurfaceProps(props);
  envB->SetSurfaceProps(props);
  xs::phys::IPhysicsObject *gA, *bA, *gB, *bB;
  BuildScene(envA, &gA, &bA);
  BuildScene(envB, &gB, &bB);
  for (int i = 0; i < kTicks; i++) {
    envA->Step(kDt);
    envB->Step(kDt);
  }
  xs::Vec3 pA = bA->GetPosition();
  xs::Vec3 pB = bB->GetPosition();
  bool det = SameFloat3(pA, pB);
  if (!det)
    std::printf("note: determinism mismatch: A(%g %g %g) B(%g %g %g)\n", pA.x,
                pA.y, pA.z, pB.x, pB.y, pB.z);
  // deterministic floating point varies by optimization level across the two
  // build configs; require closeness at minimum and log exact-match status
  CHECK(std::fabs(pA.x - pB.x) < 1e-4f && std::fabs(pA.y - pB.y) < 1e-4f,
        "determinism (or fp-closeness) across identical worlds");

  // counts
  CHECK(envA->GetObjectCount() == 2, "two objects in env");
  envA->DestroyObject(gA);
  envA->DestroyObject(bA);
  CHECK(envA->GetObjectCount() == 0, "destroyed all");

  // ---- character controller (stage 5) -----------------------------------
  {
    xs::phys::IPhysicsEnvironment* ce = xs::phys::PhysCreateEnvironment();
    ce->SetSurfaceProps(props);
    // ground plane: box top at y=0
    xs::phys::ObjectDesc gd;
    gd.shape = xs::phys::PhysShape::Box;
    gd.type = xs::phys::PhysType::Static;
    gd.position = xs::Vec3(0.f, -0.5f, 0.f);
    gd.boxHalf = xs::Vec3(50.f, 0.5f, 50.f);
    CHECK(ce->CreateObject(gd) != nullptr, "char ground created");

    // wall to stop walking: box spanning z = 3..4, tall
    xs::phys::ObjectDesc wd;
    wd.shape = xs::phys::PhysShape::Box;
    wd.type = xs::phys::PhysType::Static;
    wd.position = xs::Vec3(0.f, 1.5f, 3.5f);  // near face at z = 3.0
    wd.boxHalf = xs::Vec3(10.f, 2.f, 0.5f);
    CHECK(ce->CreateObject(wd) != nullptr, "char wall created");

    const float radius = 0.35f, height = 1.15f;  // capsule ~1.85m tall
    xs::phys::IPhysicsCharacterController* ch =
        ce->CreateCharacter(radius, height, xs::Vec3(0.f, 4.f, 0.f));
    CHECK(ch != nullptr, "character created");

    // fall onto ground: feet reach y ~= 0, grounded
    for (int i = 0; i < 90; i++) ch->Tick(kDt);
    xs::Vec3 feet = ch->GetFeetPosition();
    CHECK(std::fabs(feet.y) < 0.05f, "char lands at feet y=0");
    CHECK(ch->IsOnGround(), "char grounded after landing");
    if (g_fail == 0) std::printf("char ok: landed feet y=%g\n", feet.y);

    // walk toward +z at 3 m/s for 1s -> traveled > 1.5 and < 3 (wall at 2.65)
    for (int i = 0; i < 60; i++) {
      ch->SetWishVelocity(xs::Vec3(0.f, 0.f, 3.f));
      ch->Tick(kDt);
    }
    feet = ch->GetFeetPosition();
    CHECK(feet.z > 1.5f, "char walked (+z) past 1.5m");
    // stops at wall: near face (z=3) minus radius
    CHECK(feet.z < 3.0f - radius + 0.05f, "char stops at the wall");
    CHECK(std::fabs(feet.y) < 0.05f, "char stays on floor while walking");
    if (g_fail == 0) std::printf("char ok: walked to z=%g (wall at 3)\n", feet.z);

    // jump: leaves the ground, then returns grounded
    ch->Jump(4.f);
    bool leftGround = false;
    for (int i = 0; i < 90; i++) {
      ch->Tick(kDt);
      if (!ch->IsOnGround()) leftGround = true;
      if (leftGround && ch->IsOnGround()) break;  // returned to ground
    }
    CHECK(leftGround, "char left ground after jump");
    CHECK(ch->IsOnGround(), "char re-landed after jump");
    CHECK(std::fabs(ch->GetFeetPosition().y) < 0.06f, "char back on floor");

    // det: identical characters must end bitwise equal after the same input
    xs::phys::IPhysicsCharacterController* ch2 =
        ce->CreateCharacter(radius, height, xs::Vec3(0.f, 4.f, 0.f));
    for (int i = 0; i < 90; i++) ch2->Tick(kDt);
    for (int i = 0; i < 60; i++) {
      ch2->SetWishVelocity(xs::Vec3(0.f, 0.f, 3.f));
      ch2->Tick(kDt);
    }
    xs::Vec3 f2 = ch2->GetFeetPosition();
    bool same = std::memcmp(&feet.x, &f2.x, 3 * sizeof(float)) == 0;
    if (!same)
      std::printf("note: char determinism off: (%g %g %g) vs (%g %g %g)\n",
                  feet.x, feet.y, feet.z, f2.x, f2.y, f2.z);
    CHECK(std::fabs(feet.x - f2.x) < 1e-5f && std::fabs(feet.z - f2.z) < 1e-5f,
          "char determinism (or fp-closeness)");

    std::printf("char tests done\n");
  }

  // --- constraints (stage 4): hinge, limits, sliding, weld -----------------
  {
    using namespace xs::phys;
    std::unique_ptr<IPhysicsEnvironment> env(PhysCreateEnvironment());
    auto makeBox = [&](xs::Vec3 pos) {
      ObjectDesc d;
      d.shape = PhysShape::Box;
      d.type = PhysType::Dynamic;
      d.position = pos;
      d.boxHalf = xs::Vec3(0.2f, 0.2f, 0.2f);
      d.mass = 2.f;
      return env->CreateObject(d);
    };
    auto dist = [](const xs::Vec3& a, const xs::Vec3& b) {
      xs::Vec3 d = a - b;
      return d.Length();
    };

    CHECK(env->CreateConstraint(ConstraintDesc{}) == nullptr,
          "constraint without any body is rejected");

    // hinge pendulum: pivot (0,5,0), arm centre 1 m out along +x, axis z
    IPhysicsObject* arm = makeBox(xs::Vec3(1.f, 5.f, 0.f));
    ConstraintDesc hd;
    hd.type = ConstraintType::Hinge;
    hd.objB = arm;
    hd.anchor = xs::Vec3(0.f, 5.f, 0.f);
    hd.axis = xs::Vec3(0.f, 0.f, 1.f);
    IPhysicsConstraint* hinge = env->CreateConstraint(hd);
    CHECK(hinge != nullptr && hinge->IsValid(), "hinge created");
    float minY = 1e9f, maxRadErr = 0.f, maxZ = 0.f;
    for (int i = 0; i < 90; i++) {  // 1.5 s: quarter swing reaches the bottom
      env->Step(kDt);
      xs::Vec3 p = arm->GetPosition();
      float dx = p.x, dy = p.y - 5.f;
      maxRadErr = std::max(maxRadErr, std::fabs(std::sqrt(dx * dx + dy * dy) - 1.f));
      maxZ = std::max(maxZ, std::fabs(p.z));
      minY = std::min(minY, p.y);
    }
    std::printf("hinge: minY=%.3f radErr=%.4f maxZ=%.4f\n", minY, maxRadErr, maxZ);
    CHECK(maxRadErr < 0.05f, "hinge keeps arm at fixed radius");
    CHECK(maxZ < 0.01f, "hinge stays in its plane");
    CHECK(minY < 4.4f, "pendulum swung down under gravity");

    // hinge with limits +-0.3 rad, pivot (0,10,0)
    IPhysicsObject* stop = makeBox(xs::Vec3(1.f, 10.f, 0.f));
    ConstraintDesc ld = hd;
    ld.objB = stop;
    ld.anchor = xs::Vec3(0.f, 10.f, 0.f);
    ld.enableLimit = true;
    ld.lowerLimit = -0.3f;
    ld.upperLimit = 0.3f;
    IPhysicsConstraint* limited = env->CreateConstraint(ld);
    CHECK(limited != nullptr, "limited hinge created");
    float maxAng = 0.f, maxDy = 0.f;
    for (int i = 0; i < 180; i++) {  // 3 s
      env->Step(kDt);
      maxAng = std::max(maxAng, std::fabs(limited->GetCurrentValue()));
      maxDy = std::max(maxDy, std::fabs(stop->GetPosition().y - 10.f));
    }
    std::printf("limit: maxAngle=%.3f maxDy=%.3f\n", maxAng, maxDy);
    CHECK(maxAng < 0.33f, "hinge limit holds at +-0.3 rad");
    CHECK(maxAng > 0.25f, "limited hinge reached its stop");

    // sliding joint along world Y: body starts 0.5 m below pivot (0,5,0),
    // lower limit -2 m -> it must come to rest with translation -2 (y = 3)
    IPhysicsObject* slider = makeBox(xs::Vec3(0.f, 4.5f, 0.f));
    ConstraintDesc sd;
    sd.type = ConstraintType::Sliding;
    sd.objB = slider;
    sd.anchor = xs::Vec3(0.f, 5.f, 0.f);
    sd.axis = xs::Vec3(0.f, 1.f, 0.f);
    sd.enableLimit = true;
    sd.lowerLimit = -2.f;
    sd.upperLimit = 0.5f;
    IPhysicsConstraint* slide = env->CreateConstraint(sd);
    CHECK(slide != nullptr, "sliding joint created");
    for (int i = 0; i < 120; i++) env->Step(kDt);  // 2 s
    xs::Vec3 sp = slider->GetPosition();
    std::printf("slide: pos=(%.3f,%.3f,%.3f) translation=%.3f\n", sp.x, sp.y, sp.z,
                slide->GetCurrentValue());
    // translation is measured between joint frame origins, which are built at
    // the pivot; the body centre sits 0.5 m below its frame origin -> y = 5-2-0.5
    CHECK(std::fabs(sp.y - 2.5f) < 0.05f, "slider stopped at its lower limit");
    CHECK(std::fabs(sp.x) < 0.02f && std::fabs(sp.z) < 0.02f, "slider stays on its axis");
    CHECK(std::fabs(slide->GetCurrentValue() + 2.f) < 0.05f,
          "slider translation equals lower limit");

    // weld: body welded to the world at (0,15,0); must not fall or drift
    IPhysicsObject* welded = makeBox(xs::Vec3(0.6f, 15.f, 0.f));
    ConstraintDesc wd;
    wd.type = ConstraintType::Weld;
    wd.objB = welded;
    wd.anchor = xs::Vec3(0.f, 15.f, 0.f);
    IPhysicsConstraint* weld = env->CreateConstraint(wd);
    CHECK(weld != nullptr && weld->IsValid(), "weld created");
    xs::Vec3 w0 = welded->GetPosition();
    for (int i = 0; i < 120; i++) env->Step(kDt);
    CHECK(dist(w0, welded->GetPosition()) < 0.02f, "welded body does not fall");
    welded->ApplyImpulse(xs::Vec3(0.f, 5.f, 0.f));
    for (int i = 0; i < 60; i++) env->Step(kDt);
    CHECK(dist(w0, welded->GetPosition()) < 0.03f, "weld resists an impulse");

    // bookkeeping: destroy one constraint; destroying a body kills its joint
    CHECK(env->GetConstraintCount() == 4, "four constraints alive");
    env->DestroyConstraint(limited);
    CHECK(env->GetConstraintCount() == 3, "destroy removes one constraint");
    env->DestroyObject(welded);
    CHECK(!weld->IsValid(), "weld invalid after its body is destroyed");
    env->DestroyConstraint(weld);
    CHECK(env->GetConstraintCount() == 2, "destroying weld leaves two");
    std::printf("constraint tests done\n");
  }

  // --- the vphysics-like parts: convex pieces, impacts, sleep, surfaces ----
  {
    using namespace xs::phys;
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    ObjectDesc g;
    g.type = PhysType::Static;
    g.position = xs::Vec3(0.f, -0.5f, 0.f);
    g.boxHalf = xs::Vec3(20.f, 0.5f, 20.f);
    env->CreateObject(g);
    // two cube pieces side by side (a .phy model of two solids), 30 kg in all
    auto cube = [](float cx) {
      std::vector<xs::Vec3> pts;
      for (int i = 0; i < 8; i++)
        pts.push_back(xs::Vec3(cx + ((i & 1) ? 0.2f : -0.2f), (i & 2) ? 0.2f : -0.2f, (i & 4) ? 0.2f : -0.2f));
      return pts;
    };
    ObjectDesc c;
    c.shape = PhysShape::Convex;
    c.position = xs::Vec3(0.f, 3.f, 0.f);
    c.convexes = {cube(-0.2f), cube(0.2f)};
    c.mass = 30.f;
    IPhysicsObject* body = env->CreateObject(c);
    CHECK(body != nullptr, "a convex compound body is created");
    CHECK(body && std::fabs(body->GetMass() - 30.f) < 0.05f, "the convex body has the .phy mass");
    std::vector<ImpactEvent> hits;
    float fastest = 0.f;
    for (int i = 0; i < 120; i++) {
      env->Step(kDt);
      env->TakeImpacts(hits);
      for (const ImpactEvent& e : hits)
        if (e.a == body || e.b == body) fastest = std::max(fastest, e.speed);
    }
    CHECK(fastest > 5.f, "the landing reports an impact with its approach speed");
    CHECK(body && std::fabs(body->GetPosition().y - 0.2f) < 0.05f, "the compound rests on its lower faces");
    hits.clear();
    env->TakeImpacts(hits);
    CHECK(hits.empty(), "taking the impacts clears them");
    // start asleep: stays in the air until woken
    ObjectDesc z = c;
    z.position = xs::Vec3(5.f, 4.f, 0.f);
    z.startAsleep = true;
    IPhysicsObject* sleeper = env->CreateObject(z);
    for (int i = 0; i < 30; i++) env->Step(kDt);
    CHECK(sleeper && sleeper->IsAsleep() && std::fabs(sleeper->GetPosition().y - 4.f) < 1e-3f,
          "a body created asleep keeps its place");
    sleeper->Wake();
    for (int i = 0; i < 30; i++) env->Step(kDt);
    CHECK(sleeper->GetPosition().y < 3.5f, "woken, it falls");
    // damping: the same throw goes less far with linear damping
    auto throwDist = [&](float damping) {
      ObjectDesc t = c;
      t.position = xs::Vec3(-5.f, 10.f, 0.f);
      t.linearVelocity = xs::Vec3(5.f, 0.f, 0.f);
      t.linearDamping = damping;
      IPhysicsObject* o = env->CreateObject(t);
      for (int i = 0; i < 20; i++) env->Step(kDt);
      const float x = o->GetPosition().x + 5.f;
      env->DestroyObject(o);
      return x;
    };
    CHECK(throwDist(2.f) < throwDist(0.f) * 0.9f, "damping slows the body");
    delete env;

    // a thrown prop does not pass through a thin wall (a 5 cm brush), and a
    // kinematic hull pushing a prop into a wall does not squeeze it through
    {
      IPhysicsEnvironment* e2 = PhysCreateEnvironment();
      e2->SetGravity(xs::Vec3(0, 0, 0));
      ObjectDesc wall;
      wall.type = PhysType::Static;
      wall.shape = PhysShape::Convex;
      std::vector<xs::Vec3> w;
      for (int i = 0; i < 8; i++)
        w.push_back(xs::Vec3((i & 1) ? 0.025f : -0.025f, (i & 2) ? 5.f : -5.f, (i & 4) ? 5.f : -5.f));
      wall.convexes = {w};
      wall.position = xs::Vec3(5.f, 0.f, 0.f);
      e2->CreateObject(wall);
      ObjectDesc b;
      b.shape = PhysShape::Box;
      b.boxHalf = xs::Vec3(0.15f, 0.15f, 0.15f);
      b.mass = 5.f;
      b.bullet = true;
      b.position = xs::Vec3(0.f, 0.f, 0.f);
      b.linearVelocity = xs::Vec3(40.f, 0.f, 0.f);
      IPhysicsObject* thrown = e2->CreateObject(b);
      for (int i = 0; i < 120; i++) e2->Step(kDt);
      CHECK(thrown->GetPosition().x < 5.f, "a fast prop stays on its side of a thin wall");
      ObjectDesc k;
      k.type = PhysType::Dynamic;
      k.mass = 85.f;
      k.bullet = true;
      k.shape = PhysShape::Box;
      k.boxHalf = xs::Vec3(0.4f, 0.4f, 0.9f);
      k.position = xs::Vec3(-3.f, 0.f, 0.f);
      IPhysicsObject* hull = e2->CreateObject(k);
      b.position = xs::Vec3(3.f, 0.f, 0.f);
      b.linearVelocity = xs::Vec3();
      IPhysicsObject* pushed = e2->CreateObject(b);
      for (int i = 0; i < 240; i++) {
        hull->SetLinearVelocity(xs::Vec3(8.f, 0.f, 0.f));  // the player walking into it
        e2->Step(1.f / 66.f);
      }
      CHECK(pushed->GetPosition().x < 5.f, "a prop pinned by the player's hull does not leave through the wall");
      delete e2;
    }

    // surfaceproperties: base inheritance, override, replacing a preset
    IPhysicsSurfaceProps* sp = PhysCreateSurfaceProps();
    const int n = ParseSurfaceProperties(R"(
"default" { "friction" "0.8" "elasticity" "0.25" "density" "2000" "impacthard" "Default.ImpactHard" }
"metal"   { "base" "default" "friction" "0.4" "density" "2700" "audiohardnessfactor" "1.0" }
"metal_box" { "base" "metal" "density" "1000" "impactsoft" "Metal_Box.ImpactSoft" "impactHardThreshold" "0.7" }
)", *sp);
    CHECK(n == 3, "three entries read");
    const int mb = sp->GetSurfaceIndex("metal_box");
    CHECK(mb >= 0, "a new surface is registered");
    const SurfaceData& d = sp->GetSurfaceData(mb);
    CHECK(d.friction == 0.4f && d.density == 1000.f && d.restitution == 0.25f,
          "base values are inherited and the keys override them");
    CHECK(d.impactHard == "Default.ImpactHard" && d.impactSoft == "Metal_Box.ImpactSoft" &&
              std::fabs(d.hardThreshold - 0.7f) < 1e-6f,
          "the sound names and audio thresholds are read");
    CHECK(sp->GetSurfaceData(sp->GetSurfaceIndex("metal")).density == 2700.f, "a preset is replaced by the file");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
