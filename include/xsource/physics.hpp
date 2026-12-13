// XS-Physics: XSource's physics engine. Box3D (MIT) is the solver underneath;
// on top of it XS-Physics reproduces the behaviour of Source's vphysics (IVP):
//  - the vphysics object model: IPhysicsEnvironment / IPhysicsObject /
//    IPhysicsSurfaceProps / constraints / shadow controllers (our own naming,
//    not byte-identical to the SDK headers);
//  - IVP's material mixing (friction and elasticity are the product of both
//    materials, clamped to 0..1), its speed limits (2000 in/s, 3600 deg/s),
//    its air drag (an OBB drag basis per object, air density 2), its shadow
//    controller (ComputeShadowControl: the player's and the carried object's
//    motion), fluids (buoyancy and water drag), breakable constraints.
// The behaviour was checked against vphysics/IVP sources (read only, facts
// written in comments); the code is our own. SPDX-License-Identifier: MIT OR Apache-2.0.
//
// Units: metres, kilograms, radians inside (Box3D); the game converts inches
// with kMetersPerInch at its boundary (as vphysics converts to IVP units).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xsource/math.hpp"

namespace xs::phys {

// vphysics works in game units (inches) and converts with METERS_PER_INCH at
// its boundary; this shim takes metres, the game converts with these
constexpr float kMetersPerInch = 0.0254f;
inline Vec3 InchesToMeters(const Vec3& v) { return v * kMetersPerInch; }
inline Vec3 MetersToInches(const Vec3& v) { return v * (1.f / kMetersPerInch); }

// one entry of surfaceproperties.txt (surfacedata_t: physics, audio, sounds)
struct SurfaceData {
  float friction = 0.8f;
  float restitution = 0.0f;  // bounce ("elasticity")
  float density = 2000.f;    // kg/m^3 fallback when mass == 0 on creation
  float dampening = 0.f;
  // audio: the soft impact plays when the surface hit is softer than
  // hardThreshold, or slower than hardVelocityThreshold (in/s)
  float hardnessFactor = 1.f;    // "audiohardnessfactor"
  float hardThreshold = 0.5f;    // "impactHardThreshold"
  float hardVelocityThreshold = 0.f;  // "audioHardMinVelocity"
  // soundscript names
  std::string stepLeft, stepRight, impactSoft, impactHard, scrapeSmooth, scrapeRough;
  std::string name;
};

// surface material registry (vphysics IPhysicsSurfaceProps semantics)
class IPhysicsSurfaceProps {
 public:
  virtual ~IPhysicsSurfaceProps() {}
  // register or return existing index for a name; case-insensitive
  virtual int GetSurfaceIndex(const char* name) = 0;
  virtual const SurfaceData& GetSurfaceData(int index) const = 0;
  virtual size_t GetSurfaceCount() const = 0;
  virtual int RegisterSurface(const char* name, const SurfaceData& data) = 0;
  // replaces an entry's values (a loaded surfaceproperties file over a preset)
  virtual void ReplaceSurface(int index, const SurfaceData& data) = 0;
};

// Kinematic: moved by its velocity only, pushes dynamic bodies (the player shadow)
enum class PhysType { Static, Dynamic, Kinematic };
// Convex: the convex pieces of a model's collision (.phy solids), one body
enum class PhysShape { Box, Sphere, Convex };

struct PhysQuat {  // x,y,z vector part, w scalar
  float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};

struct ObjectDesc {
  PhysShape shape = PhysShape::Box;
  PhysType type = PhysType::Dynamic;
  Vec3 position;          // meters
  PhysQuat rotation;      // orientation (identity = axis aligned)
  Vec3 linearVelocity;    // m/s, applied to dynamic bodies at creation
  Vec3 angularVelocity;   // rad/s
  // shape size: box = HALF extents, sphere = radius
  Vec3 boxHalf = Vec3(0.5f, 0.5f, 0.5f);
  float sphereRadius = 0.4f;
  // Convex: the pieces' points in body space (metres); each becomes a hull
  std::vector<std::vector<Vec3>> convexes;
  // the .phy "damping" / "rotdamping" (per second)
  float linearDamping = 0.f;
  float angularDamping = 0.f;
  bool startAsleep = false;  // spawnflag "start asleep" of prop_physics
  bool bullet = false;       // continuous collision against thin walls (fast or carried bodies)
  // mass in kg; 0 -> derive from surface density
  float mass = 0.f;
  // vphysics' objectparams dragCoefficient (1 by default; 0: no air drag); the
  // linear and the angular drag share it as in vphysics' CreatePolyObject
  float dragCoefficient = 1.f;
  int surfaceIndex = 0;   // IPhysicsSurfaceProps index
  void* userData = nullptr;
};

// vphysics hlshadowcontrol_params_t (metres, radians)
struct ShadowControlParams {
  Vec3 targetPosition;
  PhysQuat targetRotation;
  float maxSpeed = 0.f;        // the most speed added toward the target per step (m/s)
  float maxDampSpeed = 0.f;    // the most of the current speed damped per step
  float maxAngular = 0.f;      // rad/s
  float maxDampAngular = 0.f;
  float dampFactor = 1.f;      // 1: the whole current speed is replaced
  float teleportDistance = 0.f;  // > 0: farther than this from where it should be -> moved there
  Vec3 lastPosition;           // the controller's own estimate (teleport test)
  bool haveLast = false;
};

class IPhysicsObject {
 public:
  virtual ~IPhysicsObject() {}
  virtual PhysType GetType() const = 0;

  virtual Vec3 GetPosition() const = 0;
  virtual PhysQuat GetRotation() const = 0;
  virtual Vec3 GetMassCenter() const { return GetPosition(); }  // world centre of mass (m)
  // teleport; Wake()s dynamic bodies (vphysics semantic: contents change)
  virtual void SetPosition(const Vec3& pos) = 0;
  virtual void SetRotation(const PhysQuat& q) = 0;

  virtual Vec3 GetLinearVelocity() const = 0;
  virtual void SetLinearVelocity(const Vec3& v) = 0;
  virtual Vec3 GetAngularVelocity() const = 0;
  virtual void SetAngularVelocity(const Vec3& w) = 0;

  virtual void ApplyForce(const Vec3& force) = 0;             // at center of mass
  virtual void ApplyImpulse(const Vec3& impulse) = 0;         // at center of mass
  virtual void ApplyImpulseAt(const Vec3& impulse, const Vec3& point) = 0;  // at a world point (spins it)

  virtual float GetMass() const = 0;
  virtual void SetMass(float kg) = 0;   // 0 -> recompute from density

  virtual bool IsAsleep() const = 0;
  virtual void Wake() = 0;
  virtual void Sleep() = 0;

  virtual void* GetUserData() const = 0;
  virtual void SetUserData(void* data) = 0;
  virtual int GetSurfaceIndex() const = 0;
  // the collision filter: this body's category, and the categories it collides with
  virtual void SetCollisionBits(uint64_t category, uint64_t mask) = 0;

  // --- XS-Physics: the rest of vphysics' IPhysicsObject ---
  virtual void SetDamping(const float* linear, const float* angular) = 0;  // per second, null = keep
  virtual void GetDamping(float* linear, float* angular) const = 0;
  virtual void EnableDrag(bool enable) = 0;  // the air drag controller
  virtual bool IsDragEnabled() const = 0;
  virtual void EnableGravity(bool enable) = 0;
  virtual bool IsGravityEnabled() const = 0;
  // motion disabled: the body is frozen in place (pinned; vphysics EnableMotion)
  virtual void EnableMotion(bool enable) = 0;
  virtual bool IsMotionEnabled() const = 0;
  virtual float GetInvMass() const = 0;
  virtual float GetVolume() const = 0;  // m^3 of the collision hulls
  // the part of the body under the water of the last step, 0..1
  virtual float GetSubmergedFraction() const = 0;
  // vphysics ComputeShadowControl: steers the body's velocities toward the
  // params' target so it arrives in secondsToArrival (returns the time left)
  virtual float ComputeShadowControl(ShadowControlParams& params, float secondsToArrival, float dt) = 0;
};

// vphysics physics_performanceparams_t in SI units
struct PerformanceSettings {
  float maxVelocity = 2000.f * 0.0254f;                       // k_flMaxVelocity 2000 in/s
  float maxAngularVelocity = 360.f * 10.f * 3.14159265f / 180.f;  // k_flMaxAngularVelocity
  float airDensity = 2.f;                                     // vphysics AIR_DENSITY
};

// a body of water (a CONTENTS_WATER brush's box): the bodies in it float by
// their surface's density against the fluid's (vphysics fluid controller)
struct FluidDesc {
  Vec3 mins, maxs;          // metres
  float surfaceZ = 0.f;     // the water's surface height
  float density = 1000.f;   // kg/m^3
  float damping = 1.f;      // the linear and angular drag of the water, per second
};

// a collision of this step faster than the impact threshold
// (vphysics IPhysicsCollisionEvent::PostCollision data)
struct ImpactEvent {
  IPhysicsObject* a = nullptr;
  IPhysicsObject* b = nullptr;
  Vec3 point;          // metres
  Vec3 normal;         // from a to b
  float speed = 0.f;   // approach speed, m/s
};

// character controller returned by IPhysicsEnvironment::CreateCharacter
class IPhysicsCharacterController;

// constraints between bodies (vphysics IPhysicsConstraint semantics; stage 4)
// XS-Physics: BallSocket (phys_ballsocket, ragdoll joints), Length (phys_lengthconstraint:
// a rope between anchor on A and anchorB on B, minLength..maxLength)
enum class ConstraintType { Hinge, Sliding, Weld, BallSocket, Length };

struct ConstraintDesc {
  ConstraintType type = ConstraintType::Hinge;
  // nullptr = fixed to the world at `anchor`; at least one side must be a body
  IPhysicsObject* objA = nullptr;
  IPhysicsObject* objB = nullptr;
  Vec3 anchor;                       // world-space pivot at creation (meters)
  Vec3 axis = Vec3(0.f, 1.f, 0.f);  // hinge rotation axis / slide direction (world)
  bool enableLimit = false;
  float lowerLimit = 0.f;            // hinge: radians; sliding: meters
  float upperLimit = 0.f;
  bool enableMotor = false;
  float motorSpeed = 0.f;            // hinge: rad/s; sliding: m/s
  float maxMotorForce = 0.f;         // hinge: N*m; sliding: N
  bool collideConnected = false;
  // Length: the second attachment (world, metres) and the allowed range
  Vec3 anchorB;
  float minLength = 0.f, maxLength = 0.f;
  // breakable (vphysics constraint_breakableparams_t): 0 = never
  float forceLimit = 0.f;   // N
  float torqueLimit = 0.f;  // N*m
  float friction = 0.f;     // hinge friction torque (N*m): phys_hinge's hingefriction
  // BallSocket (a ragdoll joint): the joint frame's world rotation (its z axis is the
  // twist axis, the cone is about it), the cone's half angle and the twist range (rad)
  bool useFrame = false;
  PhysQuat frame;
  bool enableCone = false;
  float coneAngle = 0.f;
  bool enableTwist = false;
  float twistLower = 0.f, twistUpper = 0.f;
};

class IPhysicsConstraint {
 public:
  virtual ~IPhysicsConstraint() {}
  virtual ConstraintType GetType() const = 0;
  // false once either body is destroyed (the joint goes with it)
  virtual bool IsValid() const = 0;
  // hinge: current angle (rad); sliding: current translation (m); weld: 0
  virtual float GetCurrentValue() const = 0;
  virtual void SetMotor(float speed, float maxForce) = 0;
  // a breakable constraint broke (the joint is gone)
  virtual bool IsBroken() const = 0;
};

// vphysics IPhysicsShadowController: a body driven to a target each step (the
// player's physics shadow, a carried object); the environment runs it
class IPhysicsShadowController {
 public:
  virtual ~IPhysicsShadowController() {}
  // the new target; secondsToArrival: when it should be there (a frame time)
  virtual void UpdateShadow(const Vec3& position, const PhysQuat& rotation, bool tempDisableGravity,
                            float secondsToArrival) = 0;
  virtual void SetTeleportDistance(float metres) = 0;
  virtual void SetMaxSpeed(float linear, float angular) = 0;
  virtual IPhysicsObject* GetObject() const = 0;
};

// physics world (vphysics IPhysicsEnvironment semantics)
class IPhysicsEnvironment {
 public:
  virtual ~IPhysicsEnvironment() {}

  virtual void SetSurfaceProps(IPhysicsSurfaceProps* props) = 0;
  virtual IPhysicsSurfaceProps* GetSurfaceProps() const = 0;

  virtual void SetGravity(const Vec3& accel) = 0;   // m/s^2
  virtual Vec3 GetGravity() const = 0;

  virtual void SetSleepingEnabled(bool enabled) = 0;

  // creates the body inside this environment; lifetime managed by env
  virtual IPhysicsObject* CreateObject(const ObjectDesc& desc) = 0;
  virtual void DestroyObject(IPhysicsObject* object) = 0;
  virtual int GetObjectCount() const = 0;
  virtual int GetAwakeCount() const = 0;

  // fixed timestep: caller passes a constant dt each tick for determinism
  // default 4 substeps: Box3D clamps joint stiffness to 0.25 * substep rate,
  // so a single substep per 1/60 s makes constraints ~15 Hz soft (sag, overshoot)
  virtual void Step(float dt, int subSteps = 4) = 0;
  virtual float GetSimTime() const = 0;  // seconds accumulated via Step

  // character mover: capsules swept with Box3D mover queries (no rigid body)
  virtual IPhysicsCharacterController* CreateCharacter(float radius, float height,
                                                       const Vec3& feetPosition,
                                                       int surfaceIndex = 0) = 0;

  // static triangle mesh (world geometry for collision). Vertices are copied;
  // indices hold 3 per triangle, counter-clockwise. Owned by the environment.
  virtual IPhysicsObject* CreateStaticMesh(const Vec3* vertices, size_t vertexCount,
                                           const uint32_t* indices, size_t triangleCount,
                                           int surfaceIndex = 0) = 0;

  // constraints: lifetime owned by the environment (destroyed with it)
  virtual IPhysicsConstraint* CreateConstraint(const ConstraintDesc& desc) = 0;
  virtual void DestroyConstraint(IPhysicsConstraint* constraint) = 0;
  virtual int GetConstraintCount() const = 0;

  // the impacts of the steps since the last call (cleared by it)
  virtual void TakeImpacts(std::vector<ImpactEvent>& out) = 0;

  // --- XS-Physics ---
  virtual void SetPerformanceSettings(const PerformanceSettings& s) = 0;
  virtual PerformanceSettings GetPerformanceSettings() const = 0;
  // shadow controllers: the environment steers their bodies before each step
  virtual IPhysicsShadowController* CreateShadowController(IPhysicsObject* object, bool allowTranslation,
                                                           bool allowRotation) = 0;
  virtual void DestroyShadowController(IPhysicsShadowController* controller) = 0;
  // water volumes (cleared with ClearFluids)
  virtual void AddFluid(const FluidDesc& fluid) = 0;
  virtual void ClearFluids() = 0;
  // the constraints that broke in the steps since the last call
  virtual void TakeBrokenConstraints(std::vector<IPhysicsConstraint*>& out) = 0;
};

// character controller (vphysics IPhysicsShadowController semantics for
// player-like movers): kinematic capsule swept through the world with slide
// and step handling; gravity and ground state are ours.
class IPhysicsCharacterController {
 public:
  virtual ~IPhysicsCharacterController() {}

  // desired horizontal speed (m/s) for the next Tick (re-set each tick)
  virtual void SetWishVelocity(const Vec3& v) = 0;
  // request a jump for the next Tick (consumed after use)
  virtual void Jump(float upSpeed) = 0;
  // teleport (feet position); clears vertical velocity
  virtual void Teleport(const Vec3& feetPosition) = 0;

  // advances one tick: depenetration, wish move (slide), gravity, ground snap
  virtual void Tick(float dt) = 0;

  virtual bool IsOnGround() const = 0;
  // bottom of the capsule (feet)
  virtual Vec3 GetFeetPosition() const = 0;
  virtual Vec3 GetVelocity() const = 0;  // current (may include vertical)
  virtual void SetGravityScale(float s) = 0;
  virtual void SetMaxStepHeight(float h) = 0;  // auto-step over ledges up to h (m)
};

IPhysicsEnvironment* PhysCreateEnvironment();
IPhysicsSurfaceProps* PhysCreateSurfaceProps();

}  // namespace xs::phys
