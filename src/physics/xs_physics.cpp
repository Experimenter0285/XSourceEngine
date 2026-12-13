// xsource: xphysics implementation over Box3D (P3 stage 2-3)
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/build_config.hpp"
#include "xsource/physics.hpp"

#include <algorithm>
#include <thread>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <vector>

#include "box3d/box3d.h"

namespace xs::phys {

namespace {

b3Vec3 To3(const Vec3& v) { return b3Vec3{v.x, v.y, v.z}; }
Vec3 From3(const b3Vec3& v) { return Vec3(v.x, v.y, v.z); }
b3Quat ToQ(const PhysQuat& q) { return b3Quat{b3Vec3{q.x, q.y, q.z}, q.w}; }
PhysQuat FromQ(const b3Quat& q) { return PhysQuat{q.v.x, q.v.y, q.v.z, q.s}; }

// ---------------- surface props ----------------------------------------
class SurfaceProps : public IPhysicsSurfaceProps {
 public:
  SurfaceProps() {
    // built-in preset set (vphysics-alike names; values are ours)
    SurfaceData d;
    d.name = "default"; d.friction = 0.8f; d.restitution = 0.05f; d.density = 2000.f;
    Add(d);
    d.name = "wood"; d.friction = 0.55f; d.restitution = 0.08f; d.density = 650.f;
    Add(d);
    d.name = "metal"; d.friction = 0.4f; d.restitution = 0.18f; d.density = 7800.f;
    Add(d);
    d.name = "concrete"; d.friction = 0.85f; d.restitution = 0.02f; d.density = 2400.f;
    Add(d);
    d.name = "glass"; d.friction = 0.25f; d.restitution = 0.15f; d.density = 2500.f;
    Add(d);
    d.name = "ice"; d.friction = 0.05f; d.restitution = 0.02f; d.density = 950.f;
    Add(d);
    d.name = "rubber"; d.friction = 1.0f; d.restitution = 0.6f; d.density = 1200.f;
    Add(d);
  }

  int GetSurfaceIndex(const char* name) override {
    std::string key = Lower(name);
    auto it = byName_.find(key);
    if (it != byName_.end()) return it->second;
    return -1;
  }

  const SurfaceData& GetSurfaceData(int index) const override {
    if (index < 0 || index >= (int)surfaces_.size()) return surfaces_[0];
    return surfaces_[(size_t)index];
  }

  size_t GetSurfaceCount() const override { return surfaces_.size(); }

  void ReplaceSurface(int index, const SurfaceData& data) override {
    if (index < 0 || index >= (int)surfaces_.size()) return;
    const std::string keep = surfaces_[(size_t)index].name;
    surfaces_[(size_t)index] = data;
    surfaces_[(size_t)index].name = keep;
  }
  int RegisterSurface(const char* name, const SurfaceData& data) override {
    int existing = GetSurfaceIndex(name);
    if (existing >= 0) return existing;
    SurfaceData d = data;
    d.name = name;
    return Add(d);
  }

 private:
  static std::string Lower(const char* s) {
    std::string r;
    for (const char* p = s ? s : ""; *p; ++p)
      r.push_back((char)std::tolower((unsigned char)*p));
    return r;
  }
  int Add(const SurfaceData& d) {
    int idx = (int)surfaces_.size();
    surfaces_.push_back(d);
    byName_[Lower(d.name.c_str())] = idx;
    return idx;
  }
  std::vector<SurfaceData> surfaces_;
  std::map<std::string, int> byName_;
};

// ---------------- physics object ----------------------------------------
class PhysicsObject;
class PhysicsEnvironment;

// quaternion rotating unit vector `from` onto unit vector `to`
b3Quat QuatFromTo(const Vec3& from, const Vec3& to) {
  float d = from.Dot(to);
  if (d < -0.999999f) {  // opposite: half turn about a perpendicular axis
    Vec3 perp = std::fabs(from.x) < 0.9f ? from.Cross(Vec3(1, 0, 0))
                                         : from.Cross(Vec3(0, 1, 0));
    perp = perp * (1.f / perp.Length());
    return b3Quat{To3(perp), 0.f};
  }
  Vec3 c = from.Cross(to);
  float s = 1.f + d;
  float len = std::sqrt(c.Dot(c) + s * s);
  return b3Quat{To3(c * (1.f / len)), s / len};
}

// constraint wrapper: Box3D joint plus an optional hidden anchor body
class ShimConstraint : public IPhysicsConstraint {
 public:
  ShimConstraint(b3JointId joint, b3BodyId anchorBody, ConstraintType type)
      : joint_(joint), anchorBody_(anchorBody), type_(type) {}

  ConstraintType GetType() const override { return type_; }
  bool IsValid() const override { return b3Joint_IsValid(joint_); }

  float GetCurrentValue() const override {
    if (!IsValid()) return 0.f;
    if (type_ == ConstraintType::Hinge) return b3RevoluteJoint_GetAngle(joint_);
    if (type_ == ConstraintType::Length) return b3DistanceJoint_GetCurrentLength(joint_);
    if (type_ == ConstraintType::Sliding) return b3PrismaticJoint_GetTranslation(joint_);
    return 0.f;
  }

  void SetMotor(float speed, float maxForce) override {
    if (!IsValid()) return;
    if (type_ == ConstraintType::Hinge) {
      b3RevoluteJoint_EnableMotor(joint_, maxForce > 0.f);
      b3RevoluteJoint_SetMotorSpeed(joint_, speed);
      b3RevoluteJoint_SetMaxMotorTorque(joint_, maxForce);
    } else if (type_ == ConstraintType::Sliding) {
      b3PrismaticJoint_EnableMotor(joint_, maxForce > 0.f);
      b3PrismaticJoint_SetMotorSpeed(joint_, speed);
      b3PrismaticJoint_SetMaxMotorForce(joint_, maxForce);
    }
  }

  bool IsBroken() const override { return broken_; }

  b3JointId joint_;
  b3BodyId anchorBody_;
  ConstraintType type_;
  float forceLimit_ = 0.f, torqueLimit_ = 0.f;
  bool broken_ = false;
};
static IPhysicsSurfaceProps* g_defaultSurfaceProps = nullptr;

class PhysicsObject : public IPhysicsObject {
 public:
  PhysicsObject(b3BodyId body, b3ShapeId shape, const ObjectDesc& desc,
                float massKg)
      : bodyId_(body), shapeId_(shape), desc_(desc), mass_(massKg) {}

  b3BodyId BodyId() const { return bodyId_; }

  PhysType GetType() const override { return desc_.type; }

  Vec3 GetPosition() const override {
    b3Pos p = b3Body_GetPosition(bodyId_);
    return Vec3((float)p.x, (float)p.y, (float)p.z);
  }
  PhysQuat GetRotation() const override { return FromQ(b3Body_GetRotation(bodyId_)); }
  Vec3 GetMassCenter() const override {
    const b3Pos p = b3Body_GetWorldCenter(bodyId_);
    return Vec3((float)p.x, (float)p.y, (float)p.z);
  }
  void SetPosition(const Vec3& pos) override {
    Wake();
    b3Body_SetTransform(bodyId_, b3Pos{pos.x, pos.y, pos.z}, b3Body_GetRotation(bodyId_));
  }
  void SetRotation(const PhysQuat& q) override {
    Wake();
    b3Body_SetTransform(bodyId_, b3Body_GetPosition(bodyId_), ToQ(q));
  }

  Vec3 GetLinearVelocity() const override {
    return From3(b3Body_GetLinearVelocity(bodyId_));
  }
  void SetLinearVelocity(const Vec3& v) override {
    Wake();
    b3Body_SetLinearVelocity(bodyId_, To3(v));
  }
  Vec3 GetAngularVelocity() const override {
    return From3(b3Body_GetAngularVelocity(bodyId_));
  }
  void SetAngularVelocity(const Vec3& w) override {
    Wake();
    b3Body_SetAngularVelocity(bodyId_, To3(w));
  }

  void ApplyForce(const Vec3& force) override {
    b3Body_ApplyForceToCenter(bodyId_, To3(force), true);
  }
  void ApplyImpulse(const Vec3& impulse) override {
    b3Body_ApplyLinearImpulseToCenter(bodyId_, To3(impulse), true);
  }
  void ApplyImpulseAt(const Vec3& impulse, const Vec3& point) override {
    b3Body_ApplyLinearImpulse(bodyId_, To3(impulse), b3Pos{point.x, point.y, point.z}, true);
  }

  float GetMass() const override { return mass_; }
  void SetMass(float kg) override {
    if (kg < 0.f) kg = 0.f;
    if (kg == 0.f) {
      // recompute from shape density
      b3MassData md = b3Shape_ComputeMassData(shapeId_);
      md.mass = desc_.mass;  // created mass
      b3Body_SetMassData(bodyId_, md);
      mass_ = md.mass;
      return;
    }
    // scale inertia proportionally so the mass is exact (kg)
    b3MassData md = b3Body_GetMassData(bodyId_);
    if (md.mass <= 0.f || mass_ <= 0.f) {
      md = b3Shape_ComputeMassData(shapeId_);
      if (md.mass <= 0.f) md.mass = 1.f;
      mass_ = md.mass;
    }
    float scale = kg / mass_;
    md = b3Body_GetMassData(bodyId_);
    md.mass *= scale;
    md.inertia.cx.x *= scale; md.inertia.cx.y *= scale; md.inertia.cx.z *= scale;
    md.inertia.cy.x *= scale; md.inertia.cy.y *= scale; md.inertia.cy.z *= scale;
    md.inertia.cz.x *= scale; md.inertia.cz.y *= scale; md.inertia.cz.z *= scale;
    b3Body_SetMassData(bodyId_, md);
    mass_ = kg;
  }

  bool IsAsleep() const override { return !b3Body_IsAwake(bodyId_); }
  void Wake() override { b3Body_SetAwake(bodyId_, true); }
  void Sleep() override { b3Body_SetAwake(bodyId_, false); }

  void* GetUserData() const override { return userData_; }
  void SetUserData(void* data) override { userData_ = data; }
  int GetSurfaceIndex() const override { return desc_.surfaceIndex; }
  void SetCollisionBits(uint64_t category, uint64_t mask) override {
    // every shape of the body (a model of several convex pieces has several)
    const int n = b3Body_GetShapeCount(bodyId_);
    if (n <= 0) return;
    std::vector<b3ShapeId> shapes((size_t)n);
    b3Body_GetShapes(bodyId_, shapes.data(), n);
    for (const b3ShapeId& sh : shapes) {
      b3Filter f = b3Shape_GetFilter(sh);
      f.categoryBits = category;
      f.maskBits = mask;
      b3Shape_SetFilter(sh, f, true);
    }
  }

  // --- XS-Physics: the rest of vphysics' object ---
  void SetDamping(const float* linear, const float* angular) override {
    if (linear) { linDamp_ = std::max(0.f, *linear); b3Body_SetLinearDamping(bodyId_, linDamp_); }
    if (angular) { angDamp_ = std::max(0.f, *angular); b3Body_SetAngularDamping(bodyId_, angDamp_); }
  }
  void GetDamping(float* linear, float* angular) const override {
    if (linear) *linear = linDamp_;
    if (angular) *angular = angDamp_;
  }
  void EnableDrag(bool enable) override { dragOn_ = enable; }
  bool IsDragEnabled() const override { return dragOn_ && dragCoef_ != 0.f; }
  void EnableGravity(bool enable) override {
    gravityOn_ = enable;
    b3Body_SetGravityScale(bodyId_, enable ? 1.f : 0.f);
  }
  bool IsGravityEnabled() const override { return gravityOn_; }
  // vphysics EnableMotion(false) pins the object where it is: a frozen body keeps
  // its collision (a kinematic body at rest), and wakes with its speeds cleared
  void EnableMotion(bool enable) override {
    if (desc_.type != PhysType::Dynamic || enable == motionOn_) return;
    motionOn_ = enable;
    b3Body_SetType(bodyId_, enable ? b3_dynamicBody : b3_kinematicBody);
    b3Body_SetLinearVelocity(bodyId_, b3Vec3_zero);
    b3Body_SetAngularVelocity(bodyId_, b3Vec3_zero);
    if (enable) {
      // the type change recomputes the mass from the shapes: keep the body's own
      if (mass_ > 0.f) { const float m = mass_; mass_ = b3Body_GetMassData(bodyId_).mass; if (mass_ > 0.f) SetMass(m); }
      Wake();
    }
  }
  bool IsMotionEnabled() const override { return motionOn_; }
  float GetInvMass() const override { return mass_ > 0.f && motionOn_ ? 1.f / mass_ : 0.f; }
  float GetVolume() const override { return volume_; }
  float GetSubmergedFraction() const override { return submerged_; }

  // vphysics ComputeShadowControl (the IVP shadow controller): the velocity is
  // steered so the body reaches the target at secondsToArrival. ComputeController:
  // the speed toward the target (the error scaled by fraction / dt, at most
  // maxSpeed) plus the current speed damped (by dampFactor, at most maxDampSpeed);
  // the same for the rotation (its axis-angle error); a teleportDistance moves a
  // body that got too far from where it should be straight to the target.
  static void ComputeController(Vec3& speed, const Vec3& delta, float maxSpeed, float maxDampSpeed, float scaleDelta,
                                float damping) {
    if (speed.Dot(speed) < 1e-6f) speed = Vec3(0.f, 0.f, 0.f);
    Vec3 accel(0.f, 0.f, 0.f);
    if (maxSpeed > 0.f) {
      accel = delta * scaleDelta;
      const float l = accel.Length();
      if (l > maxSpeed) accel = accel * (maxSpeed / l);
    }
    Vec3 damp(0.f, 0.f, 0.f);
    if (maxDampSpeed > 0.f) {
      damp = speed * -damping;
      const float l = damp.Length();
      if (l > maxDampSpeed) damp = damp * (maxDampSpeed / l);
    }
    speed = speed + damp + accel;
  }
  float ComputeShadowControl(ShadowControlParams& p, float secondsToArrival, float dt) override {
    if (dt <= 0.f) return secondsToArrival;
    float fraction = 1.f;
    if (secondsToArrival > 0.f) fraction = std::min(1.f, dt / secondsToArrival);
    secondsToArrival = std::max(0.f, secondsToArrival - dt);
    if (fraction <= 0.f) return secondsToArrival;
    const Vec3 pos = GetPosition();
    Vec3 delta = p.targetPosition - pos;
    if (p.teleportDistance > 0.f) {
      const Vec3 off = p.haveLast ? pos - p.lastPosition : delta;
      if (off.Dot(off) > p.teleportDistance * p.teleportDistance) {
        b3Body_SetTransform(bodyId_, b3Pos{p.targetPosition.x, p.targetPosition.y, p.targetPosition.z},
                            ToQ(p.targetRotation));
        delta = Vec3(0.f, 0.f, 0.f);
      }
    }
    const float invDt = 1.f / dt;
    Vec3 v = GetLinearVelocity();
    ComputeController(v, delta, p.maxSpeed, p.maxDampSpeed, fraction * invDt, p.dampFactor);
    p.lastPosition = GetPosition() + v * dt;
    p.haveLast = true;
    // the rotation error in world space: target * conj(current), the short way round
    const b3Quat cur = b3Body_GetRotation(bodyId_);
    const b3Quat tgt = ToQ(p.targetRotation);
    const b3Quat ci{b3Vec3{-cur.v.x, -cur.v.y, -cur.v.z}, cur.s};
    b3Quat e = b3MulQuat(tgt, ci);
    if (e.s < 0.f) { e.v.x = -e.v.x; e.v.y = -e.v.y; e.v.z = -e.v.z; e.s = -e.s; }
    const float sn = std::sqrt(e.v.x * e.v.x + e.v.y * e.v.y + e.v.z * e.v.z);
    Vec3 dAng(0.f, 0.f, 0.f);
    if (sn > 1e-7f) {
      const float angle = 2.f * std::atan2(sn, e.s);
      dAng = Vec3(e.v.x, e.v.y, e.v.z) * (angle / sn);
    }
    Vec3 w = GetAngularVelocity();
    ComputeController(w, dAng, p.maxAngular, p.maxDampAngular, fraction * invDt, p.dampFactor);
    if (motionOn_) {
      b3Body_SetLinearVelocity(bodyId_, To3(v));
      b3Body_SetAngularVelocity(bodyId_, To3(w));
      b3Body_SetAwake(bodyId_, true);
    }
    return secondsToArrival;
  }

  // the environment's per-tick work on this body (air drag, fluids)
  void ApplyAirDrag(float airDensity, float dt) {
    if (!IsDragEnabled() || !motionOn_ || IsAsleep()) return;
    ApplyMediumDrag(airDensity, dt, 1.f);
  }
  // vphysics' drag controller: the velocity loses -0.5 * drag(v) * density * dt of
  // itself (at most all of it), drag(v) = dragCoefficient * sum |v_local_i * basis_i|
  // with basis_i the area of the body's box across axis i over its mass; the
  // rotation the same with the angular basis (the integral of each face strip's
  // torque, over the inertia). density 2 is the air, the water is ~1000.
  void ApplyMediumDrag(float density, float dt, float fraction) {
    const b3Quat q = b3Body_GetRotation(bodyId_);
    const b3Vec3 vw = b3Body_GetLinearVelocity(bodyId_);
    const b3Vec3 vl = b3InvRotateVector(q, vw);
    const float coef = dragCoef_ != 0.f ? dragCoef_ : 1.f;
    const float drag = coef * (std::fabs(vl.x * dragBasis_[0]) + std::fabs(vl.y * dragBasis_[1]) + std::fabs(vl.z * dragBasis_[2]));
    float k = std::max(-1.f, -0.5f * drag * density * dt * fraction);
    if (k < 0.f) b3Body_SetLinearVelocity(bodyId_, b3Vec3{vw.x * (1.f + k), vw.y * (1.f + k), vw.z * (1.f + k)});
    const b3Vec3 ww = b3Body_GetAngularVelocity(bodyId_);
    const b3Vec3 wl = b3InvRotateVector(q, ww);
    const float adrag = coef * (std::fabs(wl.x * angBasis_[0]) + std::fabs(wl.y * angBasis_[1]) + std::fabs(wl.z * angBasis_[2]));
    k = std::max(-1.f, -adrag * density * dt * fraction);
    if (k < 0.f) b3Body_SetAngularVelocity(bodyId_, b3Vec3{ww.x * (1.f + k), ww.y * (1.f + k), ww.z * (1.f + k)});
  }
  // the drag bases from the body-space box of the collision (RecomputeDragBases)
  void ComputeDragBases(const Vec3& mins, const Vec3& maxs, float volume) {
    volume_ = volume;
    const Vec3 d(std::fabs(maxs.x - mins.x), std::fabs(maxs.y - mins.y), std::fabs(maxs.z - mins.z));
    const float invMass = mass_ > 0.f ? 1.f / mass_ : 0.f;
    dragBasis_[0] = d.y * d.z * invMass;
    dragBasis_[1] = d.x * d.z * invMass;
    dragBasis_[2] = d.x * d.y * invMass;
    // the inverse principal inertia (the diagonal of the local tensor)
    const b3MassData md = b3Body_GetMassData(bodyId_);
    const float ix = md.inertia.cx.x > 1e-9f ? 1.f / md.inertia.cx.x : 0.f;
    const float iy = md.inertia.cy.y > 1e-9f ? 1.f / md.inertia.cy.y : 0.f;
    const float iz = md.inertia.cz.z > 1e-9f ? 1.f / md.inertia.cz.z : 0.f;
    const Vec3 h = d * 0.5f;
    auto integral = [](float invI, float l, float w, float hh) {
      const float w2 = w * w, l2 = l * l, h2 = hh * hh;
      return invI * ((1.f / 3.f) * w2 * l * l2 + 0.5f * w2 * w2 * l + l * w2 * h2);
    };
    angBasis_[0] = integral(ix, h.x, h.y, h.z) + integral(ix, h.x, h.z, h.y);
    angBasis_[1] = integral(iy, h.y, h.x, h.z) + integral(iy, h.y, h.z, h.x);
    angBasis_[2] = integral(iz, h.z, h.x, h.y) + integral(iz, h.z, h.y, h.x);
    localMins_ = mins;
    localMaxs_ = maxs;
  }
  void SetDragCoefficient(float c) { dragCoef_ = c; dragOn_ = c != 0.f; }
  void InitDamping(float lin, float ang) { linDamp_ = lin; angDamp_ = ang; }
  float submerged_ = 0.f;
  // the last finite, in-world transform (vphysics' "bad position/velocity"
  // guard puts a body that went NaN or out of the world back there)
  b3Pos goodPos_{0.0, 0.0, 0.0};
  b3Quat goodRot_{{0.f, 0.f, 0.f}, 1.f};
  bool haveGood_ = false;

 private:
  b3BodyId bodyId_;
  b3ShapeId shapeId_;
  ObjectDesc desc_;
  float mass_ = 0.f;
  void* userData_ = nullptr;
  float linDamp_ = 0.f, angDamp_ = 0.f;
  bool dragOn_ = true, gravityOn_ = true, motionOn_ = true;
  float dragCoef_ = 1.f;
  float dragBasis_[3] = {0.f, 0.f, 0.f}, angBasis_[3] = {0.f, 0.f, 0.f};
  float volume_ = 0.f;
  Vec3 localMins_, localMaxs_;
};

static void QuietLog(const char*) {}
static void LoudLog(const char* m) { std::printf("Box3D: %s\n", m); }

// ---------------- physics environment -----------------------------------
class PhysicsEnvironment : public IPhysicsEnvironment {
 public:
  PhysicsEnvironment() {
    b3WorldDef def = b3DefaultWorldDef();
    def.hitEventThreshold = 0.5f;  // m/s; the game filters by its own threshold
    // vphysics' speed limit (k_flMaxVelocity 2000 in/s, physics_environment): no body
    // goes faster, which also keeps a punted or blasted prop within what CCD handles
    def.maximumLinearSpeed = perf_.maxVelocity;
    // A prop can be punted/blasted to the vphysics speed cap; without continuous
    // collision a thin wall is crossed in one tick. The updated Box3D has CCD
    // and speculative contacts, so turn both on explicitly instead of relying on
    // defaults (and keep the old centre-crossing guard as a last resort).
    def.enableContinuous = true;
    // IVP's material mixing: the product of both, clamped to 0..1 (ivp_material,
    // vphysics' CPhysicsMaterial::get_friction_factor / get_elasticity)
    def.frictionCallback = [](float a, uint64_t, float b, uint64_t) { return std::clamp(a * b, 0.f, 1.f); };
    def.restitutionCallback = [](float a, uint64_t, float b, uint64_t) { return std::clamp(a * b, 0.f, 1.f); };
    // the solver runs on worker threads (Box3D's own scheduler; the material
    // callbacks above are pure): hundreds of props and ragdolls stay inside
    // the tick budget. XS_PHYSTHREADS overrides (1 = serial)
    {
      const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
      unsigned n = std::clamp(hw / 2u, 1u, 6u);
      // legacy: the old single/dual-core devices keep the solver on one thread
      if (xs::build::kLegacy) n = 1;
      if (const char* e = std::getenv("XS_PHYSTHREADS")) n = (unsigned)std::max(1, std::atoi(e));
      def.workerCount = n;
    }
    world_ = b3CreateWorld(&def);
    if (b3World_IsValid(world_)) {
      b3World_EnableContinuous(world_, true);
      b3World_EnableSpeculative(world_, true);
    }
    if (!g_defaultSurfaceProps) g_defaultSurfaceProps = PhysCreateSurfaceProps();
    surfaceProps_ = g_defaultSurfaceProps;
  }
  IPhysicsObject* CreateStaticMesh(const Vec3* vertices, size_t vertexCount,
                                   const uint32_t* indices, size_t triangleCount,
                                   int surfaceIndex) override {
    if (!vertices || !indices || vertexCount < 3 || triangleCount == 0) return nullptr;
    std::vector<b3Vec3> v(vertexCount);
    for (size_t i = 0; i < vertexCount; i++) v[i] = To3(vertices[i]);
    std::vector<int32_t> idx(triangleCount * 3);
    for (size_t i = 0; i < idx.size(); i++) {
      if (indices[i] >= vertexCount) return nullptr;
      idx[i] = (int32_t)indices[i];
    }
    b3MeshDef def{};
    def.vertices = v.data();
    def.stride = 0;
    def.indices = idx.data();
    def.materialIndices = nullptr;
    def.weldTolerance = 1e-3f;
    def.vertexCount = (int)vertexCount;
    def.triangleCount = (int)triangleCount;
    def.weldVertices = true;
    def.useMedianSplit = false;
    // The updated Box3D needs the edge adjacency for its ghost handling: without
    // it, contacts on the shared edges of BSP/displacement triangles can be
    // skipped or appear inside the surface (a prop then ends up behind it).
    def.identifyEdges = true;
    def.clockWiseWinding = false;
    b3MeshData* mesh = b3CreateMesh(&def, nullptr, 0);  // copies its input
    if (!mesh) return nullptr;

    b3BodyDef bodyDef = b3DefaultBodyDef();
    bodyDef.type = b3_staticBody;
    b3BodyId body = b3CreateBody(world_, &bodyDef);
    if (!b3Body_IsValid(body)) {
      b3DestroyMesh(mesh);
      return nullptr;
    }
    b3ShapeDef shapeDef = b3DefaultShapeDef();
    shapeDef.enableSpeculativeContact = true;
    if (surfaceProps_ != nullptr) {
      const SurfaceData& sd = surfaceProps_->GetSurfaceData(surfaceIndex);
      shapeDef.baseMaterial.friction = sd.friction;
      shapeDef.baseMaterial.restitution = sd.restitution;
    }
    b3ShapeId shape = b3CreateMeshShape(body, &shapeDef, mesh, b3Vec3{1.f, 1.f, 1.f});
    if (!b3Shape_IsValid(shape)) {
      b3DestroyBody(body);
      b3DestroyMesh(mesh);
      return nullptr;
    }
    meshes_.push_back(mesh);  // the shape references this data: free it last
    ObjectDesc desc;
    desc.type = PhysType::Static;
    desc.surfaceIndex = surfaceIndex;
    auto* obj = new PhysicsObject(body, shape, desc, 0.f);
    b3Body_SetUserData(body, obj);
    objects_.push_back(obj);
    return obj;
  }

  ~PhysicsEnvironment() override {
    for (auto* sc : shadows_) delete sc;  // the world goes with its bodies
    for (auto* c : constraints_) delete c;  // no Box3D calls: world frees joints
    for (auto& o : objects_) delete o;
    if (b3World_IsValid(world_)) b3DestroyWorld(world_);
    for (b3MeshData* m : meshes_) b3DestroyMesh(m);
  }

  void SetSurfaceProps(IPhysicsSurfaceProps* props) override { surfaceProps_ = props ? props : g_defaultSurfaceProps; }
  IPhysicsSurfaceProps* GetSurfaceProps() const override { return surfaceProps_; }

  void SetGravity(const Vec3& accel) override { b3World_SetGravity(world_, To3(accel)); }
  Vec3 GetGravity() const override { return From3(b3World_GetGravity(world_)); }

  void SetSleepingEnabled(bool enabled) override { b3World_EnableSleeping(world_, enabled); }

  IPhysicsObject* CreateObject(const ObjectDesc& desc) override {
    b3BodyDef bodyDef = b3DefaultBodyDef();
    bodyDef.type = desc.type == PhysType::Static      ? b3_staticBody
                   : desc.type == PhysType::Kinematic ? b3_kinematicBody
                                                      : b3_dynamicBody;
    bodyDef.position = b3Pos{desc.position.x, desc.position.y, desc.position.z};
    bodyDef.rotation = ToQ(desc.rotation);
    bodyDef.linearVelocity = To3(desc.linearVelocity);
    bodyDef.angularVelocity = To3(desc.angularVelocity);
    bodyDef.linearDamping = desc.linearDamping;
    bodyDef.angularDamping = desc.angularDamping;
    // A prop can be punted/blasted to 2000 in/s. Box3D calls a body "fast" only
    // above safetyFactor * minExtent; 0.05 makes the CCD catch a thin wall even
    // for a small prop (the default 0.5 waits far too long).
    if (desc.type == PhysType::Dynamic) bodyDef.safetyFactor = 0.05f;
    if (desc.startAsleep) bodyDef.isAwake = false;
    bodyDef.isBullet = desc.bullet;
    // the convex pieces first: a body needs at least one valid hull
    std::vector<b3HullData*> hulls;
    int failedHulls = 0;
    float hullVolume = 0.f;
    if (desc.shape == PhysShape::Convex) {
      for (const auto& piece : desc.convexes) {
        if (piece.size() < 4) continue;
        std::vector<b3Vec3> pts;
        pts.reserve(piece.size());
        for (const Vec3& p : piece) pts.push_back(To3(p));
        // a piece of too many faces or edges for Box3D (a big rock's .phy piece) is
        // simplified to fewer vertices instead of being left out (a hole in the world)
        b3SetLogFcn(QuietLog);  // "exceeds limit" is expected for those: they are retried
        b3HullData* h = nullptr;
        for (int maxV = B3_MAX_HULL_VERTICES; !h && maxV >= 8; maxV = maxV * 3 / 4)
          h = b3CreateHull(pts.data(), (int)pts.size(), maxV);
        b3SetLogFcn(LoudLog);
        if (h) hulls.push_back(h);
        else failedHulls++;
      }
      if (failedHulls) std::printf("[xphysics] %d of %zu convex pieces failed\n", failedHulls, desc.convexes.size());
      if (hulls.empty()) return nullptr;
      for (const b3HullData* h : hulls) hullVolume += b3ComputeHullMass(h, 1.f).mass;  // at density 1: m^3
    }
    b3BodyId body = b3CreateBody(world_, &bodyDef);
    if (!b3Body_IsValid(body)) {
      for (b3HullData* h : hulls) b3DestroyHull(h);
      return nullptr;
    }

    b3ShapeDef shapeDef = b3DefaultShapeDef();
    shapeDef.enableSpeculativeContact = true;
    if (surfaceProps_ != nullptr) {
      const SurfaceData& sd = surfaceProps_->GetSurfaceData(desc.surfaceIndex);
      shapeDef.baseMaterial.friction = sd.friction;
      shapeDef.baseMaterial.restitution = sd.restitution;
    } else {
      shapeDef.baseMaterial.friction = 0.8f;
      shapeDef.baseMaterial.restitution = 0.05f;
    }
    // density fallback when creating with mass 0
    float density = 2000.f;
    if (surfaceProps_ != nullptr) {
      density = surfaceProps_->GetSurfaceData(desc.surfaceIndex).density;
    }
    if (desc.mass > 0.f) {
      // exact-mass creation: derive density from shape volume via a probe
      // shape... simpler: compute volume analytically for our two shapes.
      float volume = desc.shape == PhysShape::Sphere
                         ? 4.18879f * desc.sphereRadius * desc.sphereRadius *
                               desc.sphereRadius                       // 4/3 pi r^3
                         : 8.f * desc.boxHalf.x * desc.boxHalf.y * desc.boxHalf.z;
      if (desc.shape == PhysShape::Convex) {  // the pieces' volume: their mass at density 1
        volume = 0.f;
        for (const b3HullData* h : hulls) volume += b3ComputeHullMass(h, 1.f).mass;
      }
      volume = std::max(volume, 1e-4f);
      shapeDef.density = desc.mass / volume;
    } else {
      shapeDef.density = density;
    }

    shapeDef.enableHitEvents = desc.type == PhysType::Dynamic;  // the impact sounds
    b3ShapeId shape = {};
    if (desc.shape == PhysShape::Convex) {
      for (b3HullData* h : hulls) {
        b3ShapeId sh = b3CreateHullShape(body, &shapeDef, h);  // the world keeps a copy
        if (b3Shape_IsValid(sh) && !b3Shape_IsValid(shape)) shape = sh;
        b3DestroyHull(h);
      }
    } else if (desc.shape == PhysShape::Sphere) {
      b3Sphere sphere = {b3Vec3_zero, desc.sphereRadius};
      shape = b3CreateSphereShape(body, &shapeDef, &sphere);
    } else {
      b3BoxHull hull = b3MakeBoxHull(desc.boxHalf.x, desc.boxHalf.y, desc.boxHalf.z);
      shape = b3CreateHullShape(body, &shapeDef, &hull.base);
    }
    if (!b3Shape_IsValid(shape)) {
      b3DestroyBody(body);
      return nullptr;
    }
    const float mass = desc.shape == PhysShape::Convex ? b3Body_GetMass(body) : b3Shape_ComputeMassData(shape).mass;
    ObjectDesc kept = desc;
    kept.convexes.clear();  // the hulls live in the world
    auto* obj = new PhysicsObject(body, shape, kept, desc.type != PhysType::Dynamic ? 0.f : mass);
    obj->SetUserData(desc.userData);
    obj->InitDamping(desc.linearDamping, desc.angularDamping);
    // the drag bases and the volume (buoyancy) from the body-space collision box
    {
      Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
      auto grow = [&](const Vec3& p) {
        lo = Vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = Vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
      };
      float vol = 0.f;
      if (desc.shape == PhysShape::Convex) {
        for (const auto& piece : desc.convexes)
          for (const Vec3& p : piece) grow(p);
        vol = hullVolume;
      } else if (desc.shape == PhysShape::Sphere) {
        grow(Vec3(-desc.sphereRadius, -desc.sphereRadius, -desc.sphereRadius));
        grow(Vec3(desc.sphereRadius, desc.sphereRadius, desc.sphereRadius));
        vol = 4.18879f * desc.sphereRadius * desc.sphereRadius * desc.sphereRadius;
      } else {
        grow(desc.boxHalf * -1.f);
        grow(desc.boxHalf);
        vol = 8.f * desc.boxHalf.x * desc.boxHalf.y * desc.boxHalf.z;
      }
      if (lo.x > hi.x) lo = hi = Vec3(0.f, 0.f, 0.f);
      // vphysics: at least 5 cubic inches, or buoyancy goes unstable
      obj->ComputeDragBases(lo, hi, std::max(vol, 5.f * 1.6387e-5f));
      obj->SetDragCoefficient(desc.type == PhysType::Dynamic ? desc.dragCoefficient : 0.f);
    }
    b3Body_SetUserData(body, obj);
    objects_.push_back(obj);
    return obj;
  }

  void DestroyObject(IPhysicsObject* object) override {
    auto* obj = dynamic_cast<PhysicsObject*>(object);
    if (!obj) return;
    for (size_t i = shadows_.size(); i-- > 0;)  // its shadow controllers go with it
      if (shadows_[i]->GetObject() == obj) {
        delete shadows_[i];
        shadows_.erase(shadows_.begin() + (std::ptrdiff_t)i);
      }
    if (b3Body_IsValid(obj->BodyId())) b3DestroyBody(obj->BodyId());
    auto it = std::find(objects_.begin(), objects_.end(), obj);
    if (it != objects_.end()) objects_.erase(it);
    delete obj;
  }

  int GetObjectCount() const override { return (int)objects_.size(); }

  int GetAwakeCount() const override {
    int n = 0;
    for (const auto& o : objects_)
      if (!o->IsAsleep()) n++;
    return n;
  }

  // fixed timestep: caller passes a constant dt each tick for determinism
  void Step(float dt, int subSteps) override {
    if (dt <= 0.f) return;
    if (subSteps < 1) subSteps = 1;
    // before the solver (vphysics' controllers, run each PSI): the shadow
    // controllers steer their bodies, the air drag, the fluids
    for (ShadowController* sc : shadows_) sc->Simulate(dt);
    const b3Vec3 g = b3World_GetGravity(world_);
    for (PhysicsObject* o : objects_) {
      if (o->GetType() != PhysType::Dynamic || !o->IsMotionEnabled()) continue;
      o->submerged_ = 0.f;
      if (!fluids_.empty() && !o->IsAsleep()) SimulateFluids(*o, g, dt);
      if (o->submerged_ < 1.f) o->ApplyAirDrag(perf_.airDensity, dt);
    }
    b3World_Step(world_, dt, subSteps);
    simTime_ += dt;
    // the bad-state guard: a body whose position, rotation or speed is not a
    // finite number, or that left the world's extent (Source's +-16384 in,
    // MAX_COORD_INTEGER, with a margin), goes back to its last good place,
    // standing still; a good one records its place
    {
      const double kLimit = 16384.0 * 1.25 * 0.0254;
      for (PhysicsObject* o : objects_) {
        if (o->GetType() != PhysType::Dynamic || o->IsAsleep()) continue;
        const b3BodyId id = o->BodyId();
        const b3Pos p = b3Body_GetPosition(id);
        const b3Quat q = b3Body_GetRotation(id);
        const b3Vec3 v = b3Body_GetLinearVelocity(id);
        const b3Vec3 w = b3Body_GetAngularVelocity(id);
        const bool finite = std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(q.s) &&
                            std::isfinite(q.v.x) && std::isfinite(q.v.y) && std::isfinite(q.v.z) && std::isfinite(v.x) &&
                            std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(w.x) && std::isfinite(w.y) &&
                            std::isfinite(w.z);
        const bool inside = finite && std::fabs(p.x) < kLimit && std::fabs(p.y) < kLimit && std::fabs(p.z) < kLimit;
        if (finite && inside) {
          o->goodPos_ = p;
          o->goodRot_ = q;
          o->haveGood_ = true;
          continue;
        }
        if (o->haveGood_) b3Body_SetTransform(id, o->goodPos_, o->goodRot_);
        b3Body_SetLinearVelocity(id, b3Vec3{0.f, 0.f, 0.f});
        b3Body_SetAngularVelocity(id, b3Vec3{0.f, 0.f, 0.f});
        if (!o->haveGood_) o->EnableMotion(false);  // nowhere to go back to: pinned
        badStates_++;
      }
    }
    // after it: the angular speed limit (Box3D limits only the linear one), the
    // breakable constraints
    for (PhysicsObject* o : objects_) {
      if (o->GetType() != PhysType::Dynamic || o->IsAsleep()) continue;
      const Vec3 w = o->GetAngularVelocity();
      const float l = w.Length();
      if (l > perf_.maxAngularVelocity) b3Body_SetAngularVelocity(o->BodyId(), To3(w * (perf_.maxAngularVelocity / l)));
    }
    for (ShimConstraint* c : constraints_) {
      if (c->broken_ || !b3Joint_IsValid(c->joint_) || (c->forceLimit_ <= 0.f && c->torqueLimit_ <= 0.f)) continue;
      const b3Vec3 f = b3Joint_GetConstraintForce(c->joint_);
      const b3Vec3 t = b3Joint_GetConstraintTorque(c->joint_);
      const float fl = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z), tl = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
      if ((c->forceLimit_ > 0.f && fl > c->forceLimit_) || (c->torqueLimit_ > 0.f && tl > c->torqueLimit_)) {
        b3DestroyJoint(c->joint_, true);
        c->broken_ = true;
        broken_.push_back(c);
      }
    }
    const b3ContactEvents ev = b3World_GetContactEvents(world_);
    for (int i = 0; i < ev.hitCount; i++) {
      const b3ContactHitEvent& h = ev.hitEvents[i];
      if (!b3Shape_IsValid(h.shapeIdA) || !b3Shape_IsValid(h.shapeIdB)) continue;
      ImpactEvent e;
      e.a = static_cast<PhysicsObject*>(b3Body_GetUserData(b3Shape_GetBody(h.shapeIdA)));
      e.b = static_cast<PhysicsObject*>(b3Body_GetUserData(b3Shape_GetBody(h.shapeIdB)));
      e.point = Vec3((float)h.point.x, (float)h.point.y, (float)h.point.z);
      e.normal = From3(h.normal);
      e.speed = h.approachSpeed;
      if (e.a || e.b) impacts_.push_back(e);
    }
    if (impacts_.size() > 4096) impacts_.erase(impacts_.begin(), impacts_.end() - 4096);
  }

  void TakeImpacts(std::vector<ImpactEvent>& out) override {
    out.swap(impacts_);
    impacts_.clear();
  }

  float GetSimTime() const override { return simTime_; }

  IPhysicsConstraint* CreateConstraint(const ConstraintDesc& d) override {
    auto* a = d.objA ? dynamic_cast<PhysicsObject*>(d.objA) : nullptr;
    auto* b = d.objB ? dynamic_cast<PhysicsObject*>(d.objB) : nullptr;
    if ((d.objA && !a) || (d.objB && !b)) return nullptr;  // foreign object
    if (!a && !b) return nullptr;                           // nothing to constrain

    // joint frame: hinge rotates about its local z, slider moves along local x
    float axisLen = d.axis.Length();
    Vec3 unitAxis = axisLen > 1e-6f ? d.axis * (1.f / axisLen) : Vec3(0, 1, 0);
    b3Quat qWorld = b3Quat_identity;
    if (d.type == ConstraintType::Hinge) qWorld = QuatFromTo(Vec3(0, 0, 1), unitAxis);
    if (d.type == ConstraintType::Sliding) qWorld = QuatFromTo(Vec3(1, 0, 0), unitAxis);
    if (d.type == ConstraintType::BallSocket && d.useFrame) qWorld = ToQ(d.frame);
    const b3Transform worldFrame{To3(d.anchor), qWorld};
    // a length constraint: B's attachment is its own point (anchorB)
    const b3Transform worldFrameB{To3(d.type == ConstraintType::Length ? d.anchorB : d.anchor), qWorld};

    b3BodyId bodyA = a ? a->BodyId() : b3BodyId{};
    b3BodyId bodyB = b ? b->BodyId() : b3BodyId{};
    b3BodyId anchorBody = {};
    if (!a || !b) {  // one side fixed to the world: hidden static anchor at the pivot
      b3BodyDef bd = b3DefaultBodyDef();
      bd.type = b3_staticBody;
      // (a length constraint's world end on B's side sits at anchorB)
      const Vec3 at = (!b && d.type == ConstraintType::Length) ? d.anchorB : d.anchor;
      bd.position = b3Pos{at.x, at.y, at.z};
      bd.rotation = qWorld;
      anchorBody = b3CreateBody(world_, &bd);
      if (!b3Body_IsValid(anchorBody)) return nullptr;
      if (!a) bodyA = anchorBody;
      else bodyB = anchorBody;
    }
    const b3Transform identity{b3Vec3_zero, b3Quat_identity};
    // the anchor body sits exactly at worldFrame, so its local frame is identity
    const b3Transform localA = a ? b3InvMulTransforms(b3Body_GetTransform(bodyA), worldFrame)
                                 : identity;
    const b3Transform localB = b ? b3InvMulTransforms(b3Body_GetTransform(bodyB), worldFrameB)
                                 : (d.type == ConstraintType::Length
                                        ? b3InvMulTransforms(b3Body_GetTransform(bodyB), worldFrameB)
                                        : identity);

    b3JointId joint = {};
    if (d.type == ConstraintType::Hinge) {
      b3RevoluteJointDef def = b3DefaultRevoluteJointDef();
      def.base.bodyIdA = bodyA;
      def.base.bodyIdB = bodyB;
      def.base.localFrameA = localA;
      def.base.localFrameB = localB;
      def.base.collideConnected = d.collideConnected;
      def.enableLimit = d.enableLimit;
      def.lowerAngle = d.lowerLimit;
      def.upperAngle = d.upperLimit;
      def.enableMotor = d.enableMotor;
      def.motorSpeed = d.motorSpeed;
      def.maxMotorTorque = d.maxMotorForce;
      // hinge friction (phys_hinge's hingefriction): a motor holding speed 0 with
      // the friction torque, as vphysics' hinge friction resists the turn
      if (!d.enableMotor && d.friction > 0.f) {
        def.enableMotor = true;
        def.motorSpeed = 0.f;
        def.maxMotorTorque = d.friction;
      }
      joint = b3CreateRevoluteJoint(world_, &def);
    } else if (d.type == ConstraintType::Sliding) {
      b3PrismaticJointDef def = b3DefaultPrismaticJointDef();
      def.base.bodyIdA = bodyA;
      def.base.bodyIdB = bodyB;
      def.base.localFrameA = localA;
      def.base.localFrameB = localB;
      def.base.collideConnected = d.collideConnected;
      def.enableLimit = d.enableLimit;
      def.lowerTranslation = d.lowerLimit;
      def.upperTranslation = d.upperLimit;
      def.enableMotor = d.enableMotor;
      def.motorSpeed = d.motorSpeed;
      def.maxMotorForce = d.maxMotorForce;
      joint = b3CreatePrismaticJoint(world_, &def);
    } else if (d.type == ConstraintType::BallSocket) {
      b3SphericalJointDef def = b3DefaultSphericalJointDef();
      def.base.bodyIdA = bodyA;
      def.base.bodyIdB = bodyB;
      def.base.localFrameA = localA;
      def.base.localFrameB = localB;
      def.base.collideConnected = d.collideConnected;
      def.enableConeLimit = d.enableCone;
      def.coneAngle = std::clamp(d.coneAngle, 0.f, 3.14159265f);
      def.enableTwistLimit = d.enableTwist;
      def.lowerTwistAngle = std::max(d.twistLower, -0.99f * 3.14159265f);
      def.upperTwistAngle = std::min(d.twistUpper, 0.99f * 3.14159265f);
      joint = b3CreateSphericalJoint(world_, &def);
    } else if (d.type == ConstraintType::Length) {
      // vphysics' length constraint: a rope (only the maximum holds) or a rod
      // (minimum = maximum): a distance joint with its limit, not rigid
      b3DistanceJointDef def = b3DefaultDistanceJointDef();
      def.base.bodyIdA = bodyA;
      def.base.bodyIdB = bodyB;
      def.base.localFrameA = localA;
      def.base.localFrameB = localB;
      def.base.collideConnected = d.collideConnected;
      const float now = (d.anchorB - d.anchor).Length();
      const float maxL = d.maxLength > 0.f ? d.maxLength : now;
      def.length = maxL;
      def.enableSpring = true;  // free inside the range
      def.hertz = 0.f;
      def.dampingRatio = 0.f;
      def.enableLimit = true;
      def.minLength = std::min(d.minLength, maxL);
      def.maxLength = maxL;
      joint = b3CreateDistanceJoint(world_, &def);
    } else {
      b3WeldJointDef def = b3DefaultWeldJointDef();
      def.base.bodyIdA = bodyA;
      def.base.bodyIdB = bodyB;
      def.base.localFrameA = localA;
      def.base.localFrameB = localB;
      def.base.collideConnected = d.collideConnected;
      joint = b3CreateWeldJoint(world_, &def);
    }
    if (!b3Joint_IsValid(joint)) {
      if (b3Body_IsValid(anchorBody)) b3DestroyBody(anchorBody);
      return nullptr;
    }
    auto* c = new ShimConstraint(joint, anchorBody, d.type);
    c->forceLimit_ = d.forceLimit;
    c->torqueLimit_ = d.torqueLimit;
    constraints_.push_back(c);
    return c;
  }

  void DestroyConstraint(IPhysicsConstraint* constraint) override {
    auto* c = dynamic_cast<ShimConstraint*>(constraint);
    if (!c) return;
    if (b3Joint_IsValid(c->joint_)) b3DestroyJoint(c->joint_, true);
    if (b3Body_IsValid(c->anchorBody_)) b3DestroyBody(c->anchorBody_);
    auto it = std::find(constraints_.begin(), constraints_.end(), c);
    if (it != constraints_.end()) constraints_.erase(it);
    delete c;
  }

  int GetConstraintCount() const override { return (int)constraints_.size(); }

  IPhysicsCharacterController* CreateCharacter(float radius, float height,
                                               const Vec3& feetPosition,
                                               int surfaceIndex = 0) override;

  // --- XS-Physics ---
  void SetPerformanceSettings(const PerformanceSettings& p) override {
    perf_ = p;
    b3World_SetMaximumLinearSpeed(world_, perf_.maxVelocity);
  }
  PerformanceSettings GetPerformanceSettings() const override { return perf_; }

  IPhysicsShadowController* CreateShadowController(IPhysicsObject* object, bool allowTranslation,
                                                   bool allowRotation) override {
    auto* o = dynamic_cast<PhysicsObject*>(object);
    if (!o) return nullptr;
    auto* sc = new ShadowController(o, allowTranslation, allowRotation);
    shadows_.push_back(sc);
    return sc;
  }
  void DestroyShadowController(IPhysicsShadowController* c) override {
    auto it = std::find(shadows_.begin(), shadows_.end(), c);
    if (it == shadows_.end()) return;
    (*it)->Release();
    delete *it;
    shadows_.erase(it);
  }
  void AddFluid(const FluidDesc& f) override { fluids_.push_back(f); }
  void ClearFluids() override { fluids_.clear(); }
  void TakeBrokenConstraints(std::vector<IPhysicsConstraint*>& out) override {
    out.assign(broken_.begin(), broken_.end());
    broken_.clear();
  }

 private:
  // the vphysics shadow controller: each step the body is steered toward the
  // target with the shadow parameters; the gravity can be held off meanwhile;
  // a body that may not rotate keeps its orientation (its rotation locked)
  class ShadowController : public IPhysicsShadowController {
   public:
    ShadowController(PhysicsObject* o, bool translate, bool rotate) : obj_(o), translate_(translate), rotate_(rotate) {
      params_.maxSpeed = params_.maxDampSpeed = 1e4f * kMetersPerInch;  // the player's SetShadow(1e4, 1e4)
      params_.maxAngular = params_.maxDampAngular = 1e4f * 3.14159265f / 180.f;
      params_.dampFactor = 1.f;
      params_.targetPosition = o->GetPosition();
      params_.targetRotation = o->GetRotation();
      // The new Box3D replaced the old three-axis motion-lock struct with a
      // single fixed-rotation flag (motion locks are joints now).
      if (!rotate_) b3Body_SetFixedRotation(o->BodyId(), true);
    }
    void Release() {
      if (!rotate_ && b3Body_IsValid(obj_->BodyId())) b3Body_SetFixedRotation(obj_->BodyId(), false);
      if (b3Body_IsValid(obj_->BodyId())) obj_->EnableGravity(true);
    }
    void UpdateShadow(const Vec3& position, const PhysQuat& rotation, bool tempDisableGravity,
                      float secondsToArrival) override {
      params_.targetPosition = position;
      params_.targetRotation = rotation;
      secondsToArrival_ = secondsToArrival;
      if (tempDisableGravity != noGravity_) {
        noGravity_ = tempDisableGravity;
        obj_->EnableGravity(!noGravity_);
      }
    }
    void SetTeleportDistance(float m) override { params_.teleportDistance = m; }
    void SetMaxSpeed(float linear, float angular) override {
      params_.maxSpeed = params_.maxDampSpeed = linear;
      params_.maxAngular = params_.maxDampAngular = angular;
    }
    IPhysicsObject* GetObject() const override { return obj_; }
    void Simulate(float dt) {
      if (!translate_) params_.targetPosition = obj_->GetPosition();
      if (!rotate_) params_.targetRotation = obj_->GetRotation();
      secondsToArrival_ = obj_->ComputeShadowControl(params_, secondsToArrival_, dt);
    }

   private:
    PhysicsObject* obj_;
    bool translate_, rotate_;
    bool noGravity_ = false;
    ShadowControlParams params_;
    float secondsToArrival_ = 0.f;
  };

  // buoyancy and water drag of one body this step (vphysics' fluid controller over
  // IVP's buoyancy solver): IVP integrates the submerged volume of the body's own
  // convex pieces, so a hollow hull (a boat: a bottom and thin walls) is measured by
  // its pieces, not by its box. Each piece's box gives its submerged fraction under
  // the highest water surface over it (a map's water is many overlapping brushes:
  // the body is in the water once, not once per brush); the fractions are weighted
  // by the pieces' volumes. The lift is the weight times fluid density / the
  // surface's density (vphysics' buoyancy ratio: a body floats by its material, not
  // by mass / volume) times that fraction, applied once at the submerged pieces'
  // centre (an uneven submersion tilts the body upright); the water drags the body
  // as the air does with its own density, and damps it.
  void SimulateFluids(PhysicsObject& o, const b3Vec3& g, float dt) {
    const int n = b3Body_GetShapeCount(o.BodyId());
    if (n <= 0) return;
    std::vector<b3ShapeId> shapes((size_t)n);
    b3Body_GetShapes(o.BodyId(), shapes.data(), n);
    float total = 0.f, under = 0.f;
    Vec3 centre(0.f, 0.f, 0.f);
    const FluidDesc* medium = nullptr;
    for (const b3ShapeId& sh : shapes) {
      const b3AABB box = b3Shape_GetAABB(sh);
      const float density = std::max(1e-6f, b3Shape_GetDensity(sh));
      const float vol = std::max(1e-9f, b3Shape_ComputeMassData(sh).mass / density);
      total += vol;
      // the highest water surface over this piece
      const FluidDesc* best = nullptr;
      for (const FluidDesc& f : fluids_) {
        if (box.upperBound.x < f.mins.x || box.lowerBound.x > f.maxs.x || box.upperBound.y < f.mins.y ||
            box.lowerBound.y > f.maxs.y || box.lowerBound.z > f.surfaceZ || box.upperBound.z < f.mins.z)
          continue;
        if (!best || f.surfaceZ > best->surfaceZ) best = &f;
      }
      if (!best) continue;
      const float h = std::max(1e-4f, box.upperBound.z - box.lowerBound.z);
      const float frac = std::clamp((best->surfaceZ - box.lowerBound.z) / h, 0.f, 1.f);
      if (frac <= 0.f) continue;
      under += vol * frac;
      centre = centre + Vec3(0.5f * (box.lowerBound.x + box.upperBound.x), 0.5f * (box.lowerBound.y + box.upperBound.y),
                             box.lowerBound.z + 0.5f * frac * h) * (vol * frac);
      if (!medium || best->density > medium->density) medium = best;
    }
    if (!medium || under <= 0.f || total <= 0.f) return;
    const float frac = std::clamp(under / total, 0.f, 1.f);
    o.submerged_ = frac;
    centre = centre * (1.f / under);
    float matDensity = 1000.f;
    if (surfaceProps_) matDensity = std::max(1.f, surfaceProps_->GetSurfaceData(o.GetSurfaceIndex()).density);
    const float lift = o.GetMass() * std::sqrt(g.x * g.x + g.y * g.y + g.z * g.z) * (medium->density / matDensity) * frac;
    b3Body_ApplyForce(o.BodyId(), b3Vec3{0.f, 0.f, lift}, b3Pos{centre.x, centre.y, centre.z}, true);
    // A grab controller disables drag while it steers a held prop. Do not add
    // a second water drag path behind that controller: Source's held body must
    // remain responsive to its shadow target even when submerged.
    if (o.IsDragEnabled()) {
      o.ApplyMediumDrag(medium->density, dt, frac);
      const float keep = std::max(0.f, 1.f - medium->damping * frac * dt);
      b3Body_SetLinearVelocity(o.BodyId(), To3(o.GetLinearVelocity() * keep));
      b3Body_SetAngularVelocity(o.BodyId(), To3(o.GetAngularVelocity() * keep));
    }
  }

  PerformanceSettings perf_;
  std::vector<ShadowController*> shadows_;
  std::vector<FluidDesc> fluids_;
  std::vector<IPhysicsConstraint*> broken_;
  b3WorldId world_ = {};
  std::vector<PhysicsObject*> objects_;
  std::vector<ShimConstraint*> constraints_;
  std::vector<b3MeshData*> meshes_;
  IPhysicsSurfaceProps* surfaceProps_ = nullptr;
  int badStates_ = 0;
  float simTime_ = 0.f;
  std::vector<ImpactEvent> impacts_;  // collected by Step, taken by TakeImpacts
};

}  // namespace

// ---------------- character mover (P3 stage 5) ---------------------------
// Kinematic capsule swept with Box3D's mover queries:
//   b3World_CastMover    - swept translation with sliding
//   b3World_CollideMover - gathers contact planes for depenetration
//   b3SolvePlanes        - resolves plane pushes (sample_character pattern)
//
// Capsule convention: `origin_` is a world point the capsule is relative to;
// the capsule spans center1 (0,0,0) up to center2 (0,height,0) with radius
// `radius_`. Capsule bottom (origin_.y - radius_) is the reported feet
// position. Box3D is Y-up; the Source frontend converts Z-up at its boundary.
class CharacterController : public IPhysicsCharacterController {
 public:
  CharacterController(b3WorldId world, float radius, float height,
                      const Vec3& feetPosition)
      : world_(world), radius_(radius), height_(height) {
    origin_ = {feetPosition.x, feetPosition.y + radius, feetPosition.z};
    capsule_.center1 = b3Vec3_zero;
    capsule_ = b3Capsule{b3Vec3_zero, b3Vec3{0.f, height_, 0.f}, radius_};
  }

  void SetWishVelocity(const Vec3& v) override { wish_ = Vec3(v.x, 0.f, v.z); }

  void Jump(float upSpeed) override { pendingJump_ = upSpeed; }

  void Teleport(const Vec3& feetPosition) override {
    origin_ = {feetPosition.x, feetPosition.y + radius_, feetPosition.z};
    velocity_ = Vec3(0, 0, 0);
    onGround_ = false;
  }

  void Tick(float dt) override {
    if (dt <= 0.f) return;

    // --- 1. depenetration against current overlaps ----------------------
    int planes = CollectPlanes();
    ResolvePlanes();
    bool grounded = AnyGroundPlane(planes);

    // --- 2. jump (consumed on the first grounded tick) -------------------
    if (pendingJump_ > 0.f && grounded) {
      velocity_.y = pendingJump_;
      pendingJump_ = 0.f;
      grounded = false;
    }
    // ungrounded jumps keep queueing (jump-buffer semantics)

    // --- 3. gravity -------------------------------------------------------
    b3Vec3 g = b3World_GetGravity(world_);
    velocity_.y += g.y * gravityScale_ * dt;

    // --- 4. horizontal sweep (slide handled by CastMover) -----------------
    b3Vec3 trans{wish_.x * dt, 0.f, wish_.z * dt};
    if (trans.x != 0.f || trans.z != 0.f) {
      float frac = b3World_CastMover(world_, origin_, &capsule_, trans,
                                     b3DefaultQueryFilter(), nullptr, nullptr);
      bool stepped = false;
      if (frac < 1.f && onGround_ && maxStepHeight_ > 0.f) {
        // step up: rise as far as the ceiling allows, move, then drop back down
        const b3Vec3 upVec{0.f, maxStepHeight_, 0.f};
        float upFrac = b3World_CastMover(world_, origin_, &capsule_, upVec,
                                         b3DefaultQueryFilter(), nullptr, nullptr);
        b3Pos raised = origin_;
        raised.y += upFrac * maxStepHeight_;
        float frac2 = b3World_CastMover(world_, raised, &capsule_, trans,
                                        b3DefaultQueryFilter(), nullptr, nullptr);
        b3Pos top = raised;
        top.x += frac2 * trans.x;
        top.z += frac2 * trans.z;
        const b3Vec3 downVec{0.f, -(upFrac * maxStepHeight_ + maxStepHeight_), 0.f};
        float downFrac = b3World_CastMover(world_, top, &capsule_, downVec,
                                           b3DefaultQueryFilter(), nullptr, nullptr);
        // accept only a real gain over sliding, and only onto a surface underfoot
        if (frac2 > frac + 1e-3f && downFrac < 1.f) {
          top.y += downFrac * downVec.y;
          origin_ = top;
          stepped = true;
        }
      }
      if (!stepped) {
        origin_.x += frac * trans.x;
        origin_.z += frac * trans.z;
      }
    }

    // --- 5. vertical sweep ------------------------------------------------
    b3Vec3 vtrans{0.f, velocity_.y * dt, 0.f};
    if (vtrans.y != 0.f) {
      float frac = b3World_CastMover(world_, origin_, &capsule_, vtrans,
                                     b3DefaultQueryFilter(), nullptr, nullptr);
      origin_.y += frac * vtrans.y;
      if (frac < 1.f) {
        velocity_.y = 0.f;            // land (down) or ceiling bump (up)
        if (vtrans.y < 0.f) grounded = true;
      }
    }

    // --- 6. final depenetration + ground glue -----------------------------
    int finalPlanes = CollectPlanes();
    ResolvePlanes();
    grounded = grounded || AnyGroundPlane(finalPlanes);

    onGround_ = grounded;
  }

  bool IsOnGround() const override { return onGround_; }

  Vec3 GetFeetPosition() const override {
    return Vec3(origin_.x, origin_.y - radius_, origin_.z);
  }

  Vec3 GetVelocity() const override { return velocity_; }

  void SetGravityScale(float s) override { gravityScale_ = s; }
  void SetMaxStepHeight(float h) override { maxStepHeight_ = h; }  // P4: step-up sweep

 private:
  static constexpr int kMaxPlanes = 8;

  int CollectPlanes() {
    planeCount_ = 0;
    b3World_CollideMover(
        world_, origin_, &capsule_, b3DefaultQueryFilter(),
        [](b3ShapeId, const b3PlaneResult* results, int count, void* ctx) {
          auto* self = static_cast<CharacterController*>(ctx);
          for (int i = 0; i < count && self->planeCount_ < kMaxPlanes; ++i)
            self->planes_[self->planeCount_++] = {results[i].plane, FLT_MAX,
                                                  0.f, true};
          return true;
        },
        this);
    return planeCount_;
  }

  void ResolvePlanes() {
    if (planeCount_ == 0) return;
    b3PlaneSolverResult r = b3SolvePlanes(b3Vec3_zero, planes_, planeCount_);
    origin_.x += r.delta.x;
    origin_.y += r.delta.y;
    origin_.z += r.delta.z;
  }

  bool AnyGroundPlane(int planes) const {
    for (int i = 0; i < planes && i < kMaxPlanes; ++i)
      if (planes_[i].plane.normal.y > 0.35f) return true;
    return false;
  }

  b3WorldId world_;
  float radius_, height_;
  b3Capsule capsule_{};
  b3Pos origin_{0.f, 0.f, 0.f};
  b3CollisionPlane planes_[kMaxPlanes]{};
  int planeCount_ = 0;
  Vec3 velocity_{0.f, 0.f, 0.f};
  Vec3 wish_{0.f, 0.f, 0.f};
  float pendingJump_ = 0.f;
  bool onGround_ = false;
  float gravityScale_ = 1.f;
  float maxStepHeight_ = 0.f;  // off until SetMaxStepHeight is called
};

IPhysicsEnvironment* PhysCreateEnvironment() {
  return new PhysicsEnvironment();
}

IPhysicsCharacterController* PhysicsEnvironment::CreateCharacter(
    float radius, float height, const Vec3& feetPosition, int surfaceIndex) {
  (void)surfaceIndex;  // mover queries use geometry only for now
  return new CharacterController(world_, radius, height, feetPosition);
}

IPhysicsSurfaceProps* PhysCreateSurfaceProps() { return new SurfaceProps(); }

}  // namespace
