// XS-Physics behaviour tests: the vphysics (IVP) behaviours XS-Physics adds over
// Box3D. SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <vector>

#include "xsource/physics.hpp"

using namespace xs;
using namespace xs::phys;

static int g_fail = 0;
#define CHECK(cond, msg)                                         \
  do {                                                           \
    if (!(cond)) { std::printf("FAIL: %s\n", msg); g_fail++; }   \
    else std::printf("ok: %s\n", msg);                           \
  } while (0)

static std::vector<Vec3> Box(Vec3 lo, Vec3 hi) {
  std::vector<Vec3> p;
  for (int c = 0; c < 8; c++) p.push_back(Vec3(c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y, c & 4 ? hi.z : lo.z));
  return p;
}
static IPhysicsObject* Crate(IPhysicsEnvironment* env, Vec3 at, float half, float mass, int surf) {
  ObjectDesc d;
  d.type = PhysType::Dynamic;
  d.shape = PhysShape::Convex;
  d.convexes.push_back(Box(Vec3(-half, -half, -half), Vec3(half, half, half)));
  d.position = at;
  d.mass = mass;
  d.surfaceIndex = surf;
  return env->CreateObject(d);
}
static void Run(IPhysicsEnvironment* env, float seconds) {
  for (float t = 0.f; t < seconds; t += 1.f / 66.666f) env->Step(1.f / 66.666f, 4);
}

int main() {
  IPhysicsSurfaceProps* props = PhysCreateSurfaceProps();
  const int wood = props->GetSurfaceIndex("wood"), metal = props->GetSurfaceIndex("metal");

  // the air drag: a light big box falls slower than a heavy one of the same size
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, -9.8f));
    IPhysicsObject* light = Crate(env, Vec3(0, 0, 0), 0.5f, 1.f, wood);
    IPhysicsObject* heavy = Crate(env, Vec3(5, 0, 0), 0.5f, 500.f, wood);
    Run(env, 3.f);
    const float vl = -light->GetLinearVelocity().z, vh = -heavy->GetLinearVelocity().z;
    std::printf("   fall speed after 3 s: light %.2f, heavy %.2f m/s\n", vl, vh);
    CHECK(vl < vh * 0.6f, "the air drag slows a light body more (drag basis = area / mass)");
    light->EnableDrag(false);
    CHECK(!light->IsDragEnabled(), "EnableDrag(false)");
    delete env;
  }
  // the speed limits: 2000 in/s and 3600 deg/s
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, 0));
    IPhysicsObject* o = Crate(env, Vec3(0, 0, 0), 0.2f, 5.f, metal);
    o->EnableDrag(false);
    o->SetLinearVelocity(Vec3(500.f, 0, 0));
    o->SetAngularVelocity(Vec3(0, 0, 500.f));
    Run(env, 0.05f);
    CHECK(o->GetLinearVelocity().Length() <= 2000.f * 0.0254f + 0.01f, "linear speed limited to 2000 in/s");
    CHECK(o->GetAngularVelocity().Length() <= 62.84f, "angular speed limited to 3600 deg/s");
    delete env;
  }
  // buoyancy: wood floats, metal sinks
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, -9.8f));
    FluidDesc f;
    f.mins = Vec3(-50, -50, -20);
    f.maxs = Vec3(50, 50, 0);
    f.surfaceZ = 0.f;
    env->AddFluid(f);
    IPhysicsObject* w = Crate(env, Vec3(0, 0, -2), 0.3f, 20.f, wood);
    IPhysicsObject* m = Crate(env, Vec3(3, 0, -2), 0.3f, 20.f, metal);
    Run(env, 6.f);
    std::printf("   after 6 s: wood z %.2f (sub %.2f), metal z %.2f\n", w->GetPosition().z, w->GetSubmergedFraction(),
                m->GetPosition().z);
    CHECK(w->GetPosition().z > -0.3f && w->GetSubmergedFraction() < 1.f, "wood floats up to the surface");
    CHECK(m->GetPosition().z < -5.f, "metal sinks");
    delete env;
  }
  // ComputeShadowControl brings a body to its target
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, -9.8f));
    IPhysicsObject* o = Crate(env, Vec3(0, 0, 0), 0.2f, 1.f, wood);
    IPhysicsShadowController* sc = env->CreateShadowController(o, true, true);
    PhysQuat q;
    q.z = std::sin(0.5f);
    q.w = std::cos(0.5f);  // 1 radian about z
    for (int i = 0; i < 120; i++) {
      sc->UpdateShadow(Vec3(2, 1, 3), q, true, 1.f / 66.666f);
      env->Step(1.f / 66.666f, 4);
    }
    const Vec3 p = o->GetPosition();
    const PhysQuat r = o->GetRotation();
    CHECK((p - Vec3(2, 1, 3)).Length() < 0.05f, "the shadow controller holds the target position");
    CHECK(std::fabs(r.z * q.z + r.w * q.w) > 0.99f, "and the target rotation");
    delete env;
  }
  // a length constraint (a rope) holds a body under its anchor and breaks over its force limit
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, -9.8f));
    IPhysicsObject* lamp = Crate(env, Vec3(0, 0, 0), 0.2f, 10.f, metal);
    ConstraintDesc c;
    c.type = ConstraintType::Length;
    c.objA = nullptr;  // the world
    c.objB = lamp;
    c.anchor = Vec3(0, 0, 3);
    c.anchorB = Vec3(0, 0, 0.2f);
    IPhysicsConstraint* rope = env->CreateConstraint(c);
    CHECK(rope != nullptr, "length constraint created");
    Run(env, 3.f);
    std::printf("   hanging lamp z %.2f\n", lamp->GetPosition().z);
    CHECK(lamp->GetPosition().z > -0.2f, "the rope holds the lamp up");
    IPhysicsObject* weak = Crate(env, Vec3(4, 0, 0), 0.2f, 10.f, metal);
    c.objB = weak;
    c.anchor = Vec3(4, 0, 3);
    c.anchorB = Vec3(4, 0, 0.2f);
    c.forceLimit = 30.f;  // the weight is ~98 N
    IPhysicsConstraint* weakRope = env->CreateConstraint(c);
    Run(env, 1.f);
    std::vector<IPhysicsConstraint*> broken;
    env->TakeBrokenConstraints(broken);
    CHECK(weakRope && weakRope->IsBroken() && broken.size() == 1, "an overloaded constraint breaks");
    CHECK(weak->GetPosition().z < -1.f, "and its body falls");
    delete env;
  }
  // a ball socket keeps the pivot
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, -9.8f));
    IPhysicsObject* o = Crate(env, Vec3(1, 0, 0), 0.1f, 2.f, metal);
    ConstraintDesc c;
    c.type = ConstraintType::BallSocket;
    c.objB = o;
    c.anchor = Vec3(0, 0, 0);
    CHECK(env->CreateConstraint(c) != nullptr, "ball socket created");
    Run(env, 2.f);
    CHECK(std::fabs(o->GetPosition().Length() - 1.f) < 0.05f, "the body swings at its distance from the pivot");
    delete env;
  }
  // EnableMotion(false) freezes a body
  {
    IPhysicsEnvironment* env = PhysCreateEnvironment();
    env->SetSurfaceProps(props);
    env->SetGravity(Vec3(0, 0, -9.8f));
    IPhysicsObject* o = Crate(env, Vec3(0, 0, 5), 0.2f, 3.f, wood);
    o->EnableMotion(false);
    Run(env, 1.f);
    CHECK(std::fabs(o->GetPosition().z - 5.f) < 1e-3f && !o->IsMotionEnabled(), "a motion-disabled body stays");
    o->EnableMotion(true);
    Run(env, 1.f);
    CHECK(o->GetPosition().z < 2.f && std::fabs(o->GetMass() - 3.f) < 1e-3f, "and falls again with its mass");
    delete env;
  }
  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
