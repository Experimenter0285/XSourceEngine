// xs_demo: the map's physics props on the vphysics shim (Box3D), as Source sets
// them up (behaviour from the SDK, written anew):
//  - the world collision is the map's solid brushes (contents solid, window,
//    grate) as static convex hulls, the static props' .phy pieces included (they
//    are brushes by then), and the displacements as a triangle mesh;
//  - prop_physics / _override / _multiplayer / _respawnable: one body of the
//    model's .phy convex pieces, the text section's mass ("massScale" scales it),
//    damping, rotdamping and surfaceprop; spawnflag 1 starts asleep, 8 freezes;
//  - vphysics units: inches outside, metres inside (METERS_PER_INCH 0.0254); the
//    gravity follows sv_gravity; the simulation steps at the 66.67 Hz tick;
//  - impact sounds (PhysCollisionSound): faster than 70 in/s and 0.05 s after
//    the body's previous impact, volume speed^2 / 320^2; the soft sound when
//    the surface hit is softer than impactHardThreshold or slower than
//    audioHardMinVelocity (vphysics_sound.h PlayImpactSounds);
//  - the player's hull is a kinematic box that pushes the props.
// The props draw through dynamic meshes: world-space vertices each frame (so
// the flashlight and its shadow see them where they are), lit by the ambient
// cube at the model's illumination point.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include "xsource/build_config.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "xsource/collision.hpp"
#include "xsource/prop_collision.hpp"
#include "xsource/entities.hpp"
#include "xsource/rhi.hpp"
#include "xsource/source_fs.hpp"
#include "xsource/static_props.hpp"
#include "xsource/studio_model.hpp"
#include "xsource/threads.hpp"
#include "xsource/world_vis.hpp"
#include "xsource/xworld.hpp"
#ifdef XS_HAVE_PHYSICS
#include "xsource/phys_surfaces.hpp"
#include "xsource/physics.hpp"
#include "rtt_shadows.hpp"
#endif

namespace xs::demo {

#ifdef XS_HAVE_PHYSICS

class PhysProps {
 public:
  using TextureFn = std::function<uint32_t(const std::string&)>;
  using NoCullFn = std::function<bool(const std::string&)>;
  // a soundscript to play at a point (inches) with a volume
  using SoundFn = std::function<void(const std::string&, const Vec3&, float)>;

  ~PhysProps() { Clear(nullptr); }

  void Clear(rhi::IRenderer* rend) {
    rtt_.Clear(rend);
    for (Prop& p : props_)
      for (Part& part : p.parts)
        if (rend && part.mesh) rend->DestroyMesh(part.mesh);
    props_.clear();
    for (Doll& d : dolls_)
      for (Part& part : d.parts)
        if (rend && part.mesh) rend->DestroyMesh(part.mesh);
    dolls_.clear();
    constraintStates_.clear();
    delete env_;
    env_ = nullptr;
    player_ = nullptr;
    playerShadow_ = nullptr;
    if (rend && blobOwnedTex_) rend->DestroyTexture(blobTex_);
    blobTex_ = 0;
    blobOwnedTex_ = false;
    blobLoaded_ = false;
    if (rend && blobMesh_) rend->DestroyMesh(blobMesh_);
    blobMesh_ = 0;
    blobCap_ = 0;
    accum_ = 0.f;
    held_ = -1;
    dyn_.brushes.clear();
    dyn_.brushSides.clear();
    dyn_.planes.clear();
  }

  bool Build(rhi::IRenderer* rend, const source::GameFileSystem& fs, const XWorld& world,
             const std::vector<Entity>& ents, const TextureFn& texture, const NoCullFn& noCull) {
    Clear(rend);
    shadowDist_ = 50.f;
    shadowStrength_ = 1.f;
    shadowDir_ = Vec3(0.1f, 0.1f, -1.f);
    shadowColour_ = Vec3(64.f, 64.f, 64.f);
    rtt_.SetWorld(&world);
    env_ = phys::PhysCreateEnvironment();
    if (!env_) {
      std::fprintf(stderr, "[phys] cannot create physics environment\n");
      return false;
    }
    if (!surfaces_) {
      surfaces_ = phys::PhysCreateSurfaceProps();
      if (!surfaces_) {
        std::fprintf(stderr, "[phys] cannot create surface properties\n");
        delete env_;
        env_ = nullptr;
        return false;
      }
      const int n = phys::LoadSurfaceProperties(fs, *surfaces_);
      std::printf("[phys] %d surface properties\n", n);
    }
    env_->SetSurfaceProps(surfaces_);
    const int defaultSurf = std::max(0, surfaces_->GetSurfaceIndex("default"));
    // --- the world: the solid brushes as static hulls, the terrain as a mesh
    {
      phys::ObjectDesc w;
      w.type = phys::PhysType::Static;
      w.shape = phys::PhysShape::Convex;
      w.surfaceIndex = defaultSurf;
      // the solid brush entities too (func_brush, func_detail-like walls, doors,
      // breakables: VPhysicsInitStatic), at their origin, as the player's trace has them
      for (const Brush& b : world.brushes) {
        if (b.model < 0 || !(b.contents & (1 | 2 | 8))) continue;  // CONTENTS_SOLID, WINDOW, GRATE
        const size_t mi = (size_t)b.model;
        if (mi > 0 && (mi >= world.modelSolid.size() || !world.modelSolid[mi])) continue;
        const Vec3 off = mi > 0 && mi < world.modelOffset.size() ? world.modelOffset[mi] : Vec3(0.f, 0.f, 0.f);
        std::vector<Vec3> pts = collision::BrushPoints(world, b);
        if (pts.size() < 4) continue;
        for (Vec3& p : pts) p = phys::InchesToMeters(p + off);
        w.convexes.push_back(std::move(pts));
      }
      const size_t hulls = w.convexes.size();
      if (hulls) env_->CreateObject(w);
      std::vector<Vec3> v;
      std::vector<uint32_t> idx;
      for (const DispTri& t : world.dispTris) {
        const Vec3 a = t.v[0], b = t.v[1], c = t.v[2];
        const bool ccw = (b - a).Cross(c - a).Dot(t.out) >= 0.f;  // wound around the air side
        const uint32_t base = (uint32_t)v.size();
        v.push_back(phys::InchesToMeters(a));
        v.push_back(phys::InchesToMeters(ccw ? b : c));
        v.push_back(phys::InchesToMeters(ccw ? c : b));
        idx.insert(idx.end(), {base, base + 1, base + 2});
      }
      if (!idx.empty()) env_->CreateStaticMesh(v.data(), v.size(), idx.data(), idx.size() / 3, defaultSurf);
      std::printf("[phys] world: %zu brush hulls, %zu terrain triangles\n", hulls, idx.size() / 3);
    }
    // --- the props
    texture_ = texture;
    noCull_ = noCull;
    defaultSurf_ = defaultSurf;
    int made = 0, failed = 0;
    for (const Entity& e : ents) {
      const std::string* cls = e.Get("classname");
      if (!cls || (cls->rfind("prop_physics", 0) != 0)) continue;
      const std::string* mdl = e.Get("model");
      if (!mdl || mdl->empty()) continue;
      Vec3 org, ang;
      if (const std::string* o = e.Get("origin")) std::sscanf(o->c_str(), "%f %f %f", &org.x, &org.y, &org.z);
      if (const std::string* a = e.Get("angles")) std::sscanf(a->c_str(), "%f %f %f", &ang.x, &ang.y, &ang.z);
      const int flags = e.Get("spawnflags") ? std::atoi(e.Get("spawnflags")->c_str()) : 0;
      const int skin = e.Get("skin") ? std::atoi(e.Get("skin")->c_str()) : 0;
      const float massScale = e.Get("massScale") ? (float)std::atof(e.Get("massScale")->c_str()) : 0.f;
      if (AddProp(rend, fs, *mdl, org, ang, flags, skin, massScale)) {
        made++;
        if (const std::string* tn = e.Get("targetname")) props_.back().name = *tn;
      } else {
        failed++;
      }
    }
    if (!std::getenv("XS_NOFLUIDS")) BuildFluids(world);  // XS_NOFLUIDS: a test without the water
    // shadow_control: the map's cast distance and shadow colour (the reference
    // C_ShadowControl::OnDataChanged pipes it into the shadow mgr); the blob
    // path keeps the last entity's values. The angles field (the direction)
    // is RTT-path only: blobby shadows always project straight down
    // (CClientShadowMgr::GetShadowDirection).
    for (const Entity& e : ents) {
      const std::string* cls = e.Get("classname");
      if (!cls || *cls != "shadow_control") continue;
      if (const std::string* d = e.Get("distance"))
        if (float v; std::sscanf(d->c_str(), "%f", &v) == 1 && v > 0.f) shadowDist_ = v;
      if (const std::string* c = e.Get("color")) {
        Vec3 col(255.f, 255.f, 255.f);
        if (std::sscanf(c->c_str(), "%f %f %f", &col.x, &col.y, &col.z) == 3) {
          shadowStrength_ = std::clamp(std::max(std::max(col.x, col.y), col.z) / 255.f, 0.f, 1.f);
          shadowColour_ = col;
        }
      }
      // CShadowControl::KeyValue: "angles" (0 0 0 means 80 30 0) -> the
      // forward vector; the old "direction" only when no angles were given
      if (const std::string* a = e.Get("angles")) {
        float pch = 0.f, yw = 0.f, rl = 0.f;
        if (std::sscanf(a->c_str(), "%f %f %f", &pch, &yw, &rl) >= 2) {
          if (pch == 0.f && yw == 0.f && rl == 0.f) { pch = 80.f; yw = 30.f; }
          const float p = pch * 3.14159265f / 180.f, y = yw * 3.14159265f / 180.f;
          shadowDir_ = Vec3(std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), -std::sin(p));
        }
      } else if (const std::string* d = e.Get("direction")) {
        Vec3 v;
        if (std::sscanf(d->c_str(), "%f %f %f", &v.x, &v.y, &v.z) == 3 && v.Length() > 1e-4f) shadowDir_ = v;
      }
    }
    SettlePlaced();
    BuildConstraints(ents);
    // prop_ragdoll: the model's ragdoll at its place
    int dolls = 0;
    for (const Entity& e : ents) {
      const std::string* cls = e.Get("classname");
      const std::string* mdl = e.Get("model");
      if (!cls || *cls != "prop_ragdoll" || !mdl) continue;
      Vec3 org, ang;
      if (const std::string* o = e.Get("origin")) std::sscanf(o->c_str(), "%f %f %f", &org.x, &org.y, &org.z);
      if (const std::string* a = e.Get("angles")) std::sscanf(a->c_str(), "%f %f %f", &ang.x, &ang.y, &ang.z);
      const int skin = e.Get("skin") ? std::atoi(e.Get("skin")->c_str()) : 0;
      const int sflags = e.Get("spawnflags") ? std::atoi(e.Get("spawnflags")->c_str()) : 0;
      if (AddRagdoll(rend, fs, *mdl, org, ang, skin, (sflags & 0x10000) != 0)) dolls++;  // SF_RAGDOLLPROP_STARTASLEEP
    }
    if (dolls) std::printf("[phys] %d ragdolls\n", dolls);
    // the player's shadow: a kinematic box of the standing hull
    phys::ObjectDesc pl;
    // a heavy dynamic box driven by its velocity: unlike a kinematic body it
    // cannot squeeze a prop through a wall (the player is 85 kg)
    pl.type = phys::PhysType::Dynamic;
    pl.mass = 85.f;
    pl.bullet = true;
    pl.shape = phys::PhysShape::Box;
    pl.boxHalf = phys::InchesToMeters(Vec3(16.f, 16.f, 36.f));
    pl.position = Vec3(0.f, 0.f, -1000.f);
    pl.surfaceIndex = defaultSurf;
    player_ = env_->CreateObject(pl);
    if (player_) {
      player_->SetCollisionBits(kCatPlayer, kMaskAll);
      player_->EnableDrag(false);
      // the player's physics shadow (CBasePlayer::VPhysicsInitShadow): a shadow
      // controller moves it to the walking player each tick, no rotation; its
      // speed stays a walking player's (~12 m/s) so it pushes props, never
      // squeezes them through a wall; farther than 2 m it is put there (teleports)
      playerShadow_ = env_->CreateShadowController(player_, true, false);
      playerShadow_->SetMaxSpeed(12.f, 0.f);
      playerShadow_->SetTeleportDistance(2.f);
    }
    std::printf("[phys] %d physics props (%d failed), %zu models\n", made, failed, models_.size());
    return true;
  }

  // one physics prop: the model's .phy body and its drawn pieces (prop_physics keys)
  bool AddProp(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& mdl, const Vec3& org,
               const Vec3& ang, int flags = 0, int skin = 0, float massScale = 0.f) {
    if (!env_) return false;
    auto mit = models_.find(mdl);
    if (mit == models_.end()) mit = models_.emplace(mdl, LoadModel(fs, mdl)).first;
    const std::shared_ptr<Model>& model = mit->second;
    if (!model) return false;
    float r[3][3];
    AngleMatrix(ang, r);
    phys::ObjectDesc d;
    d.type = (flags & 8) ? phys::PhysType::Static : phys::PhysType::Dynamic;  // motion disabled
    d.shape = phys::PhysShape::Convex;
    d.position = phys::InchesToMeters(org);
    d.rotation = QuatFromMatrix(r);
    for (const StudioHull& h : model->hulls) {
      std::vector<Vec3> pts;
      for (const Vec3& p : h.points) pts.push_back(phys::InchesToMeters(p));
      d.convexes.push_back(std::move(pts));
    }
    d.mass = model->info.mass * (massScale > 0.f ? massScale : 1.f);
    d.linearDamping = model->info.damping;
    d.angularDamping = model->info.rotdamping;
    d.startAsleep = (flags & 1) != 0;
    d.bullet = d.type == phys::PhysType::Dynamic;  // thrown or carried props must not tunnel
    const int si = model->info.surfaceprop.empty() ? -1 : surfaces_->GetSurfaceIndex(model->info.surfaceprop.c_str());
    d.surfaceIndex = si >= 0 ? si : defaultSurf_;
    Prop p;
    p.body = env_->CreateObject(d);
    if (!p.body) return false;
    p.body->SetUserData(reinterpret_cast<void*>(props_.size() + 1));  // 1-based prop index
    p.model = model;
    p.surface = d.surfaceIndex;
    p.spawn = org;
    for (const Model::Piece& piece : model->pieces) {
      Part part;
      std::string chosen;
      for (const std::string& c : StudioMaterialCandidates(model->studio, piece.material, skin))
        if (texture_ && texture_(c)) { chosen = c; break; }
      part.tex = chosen.empty() || !texture_ ? 0 : texture_(chosen);
      part.cull = !(noCull_ && noCull_(chosen));
      part.mat = MaterialFor(chosen, part.tex, org);
      part.mesh = rend->CreateDynamicMesh(piece.verts.size() / 8 * 21 * sizeof(float), piece.idx.size());
      if (!part.mesh) continue;
      p.parts.push_back(part);
    }
    props_.push_back(std::move(p));
    return true;
  }

  size_t Count() const { return props_.size(); }

  // A source-level snapshot of the dynamic physics state. Positions are in
  // metres (the physics API), velocities in m/s and rad/s.
  struct PropSnapshot {
    Vec3 position, linear, angular;
    phys::PhysQuat rotation;
    Vec3 spawn;
    std::string name;
    bool valid = false;
  };
  struct RagdollBodySnapshot {
    Vec3 position, linear, angular;
    phys::PhysQuat rotation;
    bool valid = false;
  };
  struct ConstraintSnapshot {
    std::string classname, attach1, attach2;
    phys::ConstraintType type = phys::ConstraintType::Hinge;
    Vec3 anchor, anchorB, axis;
    phys::PhysQuat frame;
    bool enableLimit = false, enableMotor = false, collideConnected = false;
    bool enableCone = false, enableTwist = false;
    float lowerLimit = 0.f, upperLimit = 0.f, motorSpeed = 0.f, maxMotorForce = 0.f;
    float minLength = 0.f, maxLength = 0.f;
    float forceLimit = 0.f, torqueLimit = 0.f, friction = 0.f;
    float coneAngle = 0.f, twistLower = 0.f, twistUpper = 0.f;
    float current = 0.f;
    bool broken = false, valid = false;
  };
  struct PhysicsSnapshot {
    std::vector<PropSnapshot> props;
    std::vector<std::vector<RagdollBodySnapshot>> ragdolls;
    std::vector<ConstraintSnapshot> constraints;
  };
  PhysicsSnapshot SnapshotPhysics() const {
    PhysicsSnapshot s;
    s.props.reserve(props_.size());
    for (const Prop& p : props_) {
      PropSnapshot ps;
      if (p.body) {
        ps.position = p.body->GetPosition();
        ps.rotation = p.body->GetRotation();
        ps.linear = p.body->GetLinearVelocity();
        ps.angular = p.body->GetAngularVelocity();
        ps.valid = true;
      }
      ps.spawn = p.spawn;
      ps.name = p.name;
      s.props.push_back(std::move(ps));
    }
    s.ragdolls.reserve(dolls_.size());
    for (const Doll& d : dolls_) {
      std::vector<RagdollBodySnapshot> bodies;
      bodies.reserve(d.bodies.size());
      for (phys::IPhysicsObject* b : d.bodies) {
        RagdollBodySnapshot bs;
        if (b) {
          bs.position = b->GetPosition();
          bs.rotation = b->GetRotation();
          bs.linear = b->GetLinearVelocity();
          bs.angular = b->GetAngularVelocity();
          bs.valid = true;
        }
        bodies.push_back(std::move(bs));
      }
      s.ragdolls.push_back(std::move(bodies));
    }
    s.constraints.reserve(constraintStates_.size());
    for (const ConstraintRecord& r : constraintStates_) {
      ConstraintSnapshot c = r.data;
      if (r.ptr) {
        c.current = r.ptr->GetCurrentValue();
        c.broken = r.ptr->IsBroken();
        c.valid = r.ptr->IsValid();
      }
      s.constraints.push_back(std::move(c));
    }
    return s;
  }
  bool RestorePhysics(const PhysicsSnapshot& s) {
    if (s.props.size() != props_.size()) return false;
    for (size_t i = 0; i < props_.size(); i++) {
      const PropSnapshot& ps = s.props[i];
      if (!ps.valid || !props_[i].body) continue;
      props_[i].body->SetPosition(ps.position);
      props_[i].body->SetRotation(ps.rotation);
      props_[i].body->SetLinearVelocity(ps.linear);
      props_[i].body->SetAngularVelocity(ps.angular);
      props_[i].body->Wake();
    }
    if (s.ragdolls.size() != dolls_.size()) return false;
    for (size_t di = 0; di < dolls_.size(); di++) {
      const auto& bodies = s.ragdolls[di];
      if (bodies.size() != dolls_[di].bodies.size()) return false;
      for (size_t bi = 0; bi < bodies.size(); bi++) {
        phys::IPhysicsObject* b = dolls_[di].bodies[bi];
        const RagdollBodySnapshot& bs = bodies[bi];
        if (!b || !bs.valid) continue;
        b->SetPosition(bs.position);
        b->SetRotation(bs.rotation);
        b->SetLinearVelocity(bs.linear);
        b->SetAngularVelocity(bs.angular);
        b->Wake();
      }
    }
    if (s.constraints.size() != constraintStates_.size()) return false;
    for (size_t i = 0; i < constraintStates_.size(); i++) {
      const ConstraintSnapshot& c = s.constraints[i];
      if (c.type != constraintStates_[i].data.type || c.attach1 != constraintStates_[i].data.attach1 ||
          c.attach2 != constraintStates_[i].data.attach2)
        return false;
    }
    return true;
  }

  // a prop spawned at run time by a template: its body under the entity's name
  // (the mass filter, the constraint binds). -1 when the model failed.
  int AddNamedProp(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& mdl, const Vec3& org,
                   const Vec3& ang, const std::string& name, int flags = 0, int skin = 0, float massScale = 0.f) {
    if (!AddProp(rend, fs, mdl, org, ang, flags, skin, massScale)) return -1;
    if (!name.empty()) props_.back().name = name;
    return (int)props_.size() - 1;
  }
  // a weapon pickup on the floor: the gravity gun ignores it
  void SetPropNoGrab(int i) {
    if (i >= 0 && (size_t)i < props_.size()) props_[(size_t)i].noGrab = true;
  }
  // PostSpawnSpeed of env_entity_maker: an impulse-like velocity (inches/s)
  void SetPropVelocity(int i, const void* id, const Vec3& v) {
    if (i < 0 || (size_t)i >= props_.size() || static_cast<const void*>(props_[(size_t)i].body) != id) return;
    props_[(size_t)i].body->SetLinearVelocity(v * phys::kMetersPerInch);
    props_[(size_t)i].body->Wake();
  }
  // a scripted movement (the NPC schedule layer): teleport the body to a point
  void SetPropPosition(int i, const void* id, const Vec3& inches) {
    if (i < 0 || (size_t)i >= props_.size() || static_cast<const void*>(props_[(size_t)i].body) != id) return;
    props_[(size_t)i].body->SetPosition(phys::InchesToMeters(inches));
    props_[(size_t)i].body->SetLinearVelocity(Vec3(0, 0, 0));
    props_[(size_t)i].body->Wake();
  }

  // one frame: the fixed ticks of vphysics; the player's hull pushes the props
  // the world's trace (a point from a to b, inches): the fraction that is free and,
  // when it hits, the plane's normal (normal may be null)
  using TraceFn = std::function<float(const Vec3& a, const Vec3& b, Vec3* normal)>;
  void SetTrace(TraceFn f) { trace_ = std::move(f); }

  // the world material of a model's texture at a position (the envmap is the
  // nearest env_cubemap to it): set by the host before Build (the demo's
  // material system). Props take no normal maps (their vertices have no tangents).
  using WorldMatFn = std::function<xs::rhi::WorldMaterial(const std::string& name, const Vec3& at)>;
  void SetWorldMaterial(WorldMatFn f) { worldMat_ = std::move(f); }
  xs::rhi::WorldMaterial MaterialFor(const std::string& name, uint32_t tex, const Vec3& at) {
    xs::rhi::WorldMaterial m;
    if (worldMat_ && !name.empty()) m = worldMat_(name, at);
    m.base = tex;
    m.hasBump = false;  // no tangents on a model: the normal map is not sampled
    m.bump = 0;
    m.bumpLightmaps = false;
    m.lightmap = 0;
    return m;
  }
  WorldMatFn worldMat_;

  // the nearest prop the ray from eye along dir meets within maxDist (inches): its
  // index, or -1; *t gets the distance. dynamicOnly skips the frozen ones.
  int RayHit(const Vec3& eye, const Vec3& dir, float maxDist, float* t = nullptr, bool dynamicOnly = true) const {
    int best = -1;
    float bestT = maxDist;
    for (size_t i = 0; i < props_.size(); i++) {
      const Prop& p = props_[i];
      if (!p.body || p.noGrab || (dynamicOnly && p.body->GetType() != phys::PhysType::Dynamic)) continue;
      float r[3][3];
      Rows(p.body->GetRotation(), r);
      const Vec3 o = eye - phys::MetersToInches(p.body->GetPosition());
      auto local = [&](const Vec3& v) {
        return Vec3(r[0][0] * v.x + r[1][0] * v.y + r[2][0] * v.z, r[0][1] * v.x + r[1][1] * v.y + r[2][1] * v.z,
                    r[0][2] * v.x + r[1][2] * v.y + r[2][2] * v.z);
      };
      const Vec3 lo = local(o), ld = local(dir);
      const Vec3& mn = p.model->studio.mins;
      const Vec3& mx = p.model->studio.maxs;
      float t0 = 0.f, t1 = bestT;
      const float lov[3] = {lo.x, lo.y, lo.z}, ldv[3] = {ld.x, ld.y, ld.z};
      const float mnv[3] = {mn.x, mn.y, mn.z}, mxv[3] = {mx.x, mx.y, mx.z};
      bool hit = true;
      for (int a = 0; a < 3 && hit; a++) {
        if (std::fabs(ldv[a]) < 1e-6f) {
          if (lov[a] < mnv[a] || lov[a] > mxv[a]) hit = false;
        } else {
          float ta = (mnv[a] - lov[a]) / ldv[a], tb = (mxv[a] - lov[a]) / ldv[a];
          if (ta > tb) std::swap(ta, tb);
          t0 = std::max(t0, ta);
          t1 = std::min(t1, tb);
          if (t0 > t1) hit = false;
        }
      }
      if (hit && t0 < bestT) { bestT = t0; best = (int)i; }
    }
    if (t) *t = bestT;
    return best;
  }

  // CWeaponPhysCannon::FindObjectInCone: the nearest dynamic prop whose centre
  // is within maxDist and inside the cone (dot > minDot; 0.97 is the SDK's
  // physcannon_cone, about 14 degrees). Used when the straight trace misses.
  int RayHitCone(const Vec3& eye, const Vec3& fwd, float maxDist, float minDot,
                 float* outT = nullptr) const {
    int best = -1;
    float bestDist = maxDist;
    for (size_t i = 0; i < props_.size(); i++) {
      const Prop& p = props_[i];
      if (!p.body || p.noGrab || p.body->GetType() != phys::PhysType::Dynamic) continue;
      Vec3 los = phys::MetersToInches(p.body->GetMassCenter()) - eye;
      const float dist = los.Length();
      if (dist < 1e-3f || dist >= bestDist) continue;
      los = los * (1.f / dist);
      if (los.Dot(fwd) <= minDot) continue;
      // the straight view must not be blocked by the world before the object
      if (trace_ && trace_(eye, eye + los * dist, nullptr) < 0.99f) continue;
      best = (int)i;
      bestDist = dist;
    }
    if (outT) *outT = bestDist;
    return best;
  }

  // +use (CBasePlayer::PickupObject): the nearest dynamic prop on the view within
  // PLAYER_USE_RADIUS (80), of at most 35 kg and 128 in on each side (CanPickupObject);
  // the gravity gun calls it with its own reach (250) and mass (250 kg)
  bool Pickup(const Vec3& eye, const Vec3& fwd, float yawDeg, float maxMass = 35.f, float reach = 80.f,
              float sizeLimit = 128.f, float holdSpeed = 1000.f, float slowMass = 250.f) {
    if (!env_ || held_ >= 0) return false;
    const int best = RayHit(eye, fwd, reach);
    if (best >= 0) {
      const Prop& c = props_[(size_t)best];
      if (c.noGrab) return false;
      const Vec3 size = c.model->studio.maxs - c.model->studio.mins;
      // a model authored at exactly the 128-unit limit must stay grabbable:
      // the compiler's float bounds can come back as 128.00002
      const float kLimitEps = 2.f;
      if (c.body->GetMass() > maxMass || size.x > sizeLimit + kLimitEps ||
          size.y > sizeLimit + kLimitEps || size.z > sizeLimit + kLimitEps) {
        if (std::getenv("XS_PHYSDIAG"))
          std::printf("[phys] pickup rejected: mass %.1f (max %.1f), size %.2f %.2f %.2f (max %.0f)\n",
                      c.body->GetMass(), maxMass, size.x, size.y, size.z, sizeLimit);
        return false;
      }
    }
    if (best < 0) {
      if (std::getenv("XS_PHYSDIAG"))
        std::printf("[phys] pickup: no prop in %.0f units\n", reach);
      return false;
    }
    Prop& p = props_[(size_t)best];
    p.body->EnableMotion(true);
    p.frozen = false;
    held_ = best;
    holdDistanceBias_ = 0.f;
    p.error = 0.f;
    p.holdTime = 0.f;
    // CGrabController::AttachEntity: the held body weighs REDUCED_CARRY_MASS (1 kg)
    // and turns against a rotation damping of 10 so the player cannot pour energy
    // into the world through it, no air drag; the error starts counting after 1 s;
    // the shadow: 1000 in/s, 3600 deg/s, damped by twice that, fully (dampFactor 1)
    p.body->GetDamping(nullptr, &savedRotDamping_);
    savedMass_ = p.body->GetMass();
    p.body->SetMass(1.f);
    const float rotDamp = 10.f;
    p.body->SetDamping(nullptr, &rotDamp);
    p.body->EnableDrag(false);
    grabErrorTime_ = -1.f;
    grabError_ = 0.f;
    contactAmount_ = 0.f;
    timeToArrive_ = 0.f;
    shadow_ = phys::ShadowControlParams{};
    shadow_.maxSpeed = holdSpeed * phys::kMetersPerInch;
    shadow_.maxDampSpeed = shadow_.maxSpeed * 2.f;
    shadow_.maxAngular = shadow_.maxDampAngular = 3600.f * 3.14159265f / 180.f;  // DEFAULT_MAX_ANGULAR
    shadow_.dampFactor = 1.f;
    // CGrabController::ComputeMaxSpeed: a prop above the grab mass limit is
    // steered progressively slower, down to one fifth of the hold speed at
    // twice the limit. The physcannon limit is physcannon_maxmass (250 kg); the
    // GMod physgun passes a much higher one.
    if (slowMass > 1.f && savedMass_ > slowMass) {
      float t = std::clamp(savedMass_, slowMass, slowMass * 2.f);
      t = (t - slowMass) / slowMass;
      t = t * t * (3.f - 2.f * t);  // SimpleSplineRemapVal
      const float slow = holdSpeed * 0.2f * phys::kMetersPerInch;
      shadow_.maxSpeed = slow + (shadow_.maxSpeed - slow) * (1.f - t);
      shadow_.maxDampSpeed = shadow_.maxSpeed * 2.f;
    }
    p.body->SetCollisionBits(kCatProp, kMaskAll & ~kCatPlayer);  // the hand does not bump into the body
    // the object keeps its angles relative to the player's yaw (Source's player-space angles)
    const float ry = yawDeg * 3.14159265f / 360.f;
    const phys::PhysQuat yq{0.f, 0.f, std::sin(ry), std::cos(ry)};
    relRot_ = QMul(QConj(yq), p.body->GetRotation());
    p.body->Wake();
    if (std::getenv("XS_PHYSDIAG"))
      std::printf("[phys] physcannon grab: prop %d mass %.0f kg, shadow max speed %.0f in/s\n", best,
                  savedMass_, shadow_.maxSpeed / phys::kMetersPerInch);
    return true;
  }
  // the held prop is let go: it collides with the player again
  void Release() {
    if (held_ >= 0 && held_ < (int)props_.size() && props_[(size_t)held_].body) {
      phys::IPhysicsObject* b = props_[(size_t)held_].body;
      b->SetCollisionBits(kCatProp, kMaskAll);
      // CGrabController::DetachEntity: the mass and the rotation damping come back
      if (savedMass_ > 0.f) b->SetMass(savedMass_);
      b->SetDamping(nullptr, &savedRotDamping_);
      b->EnableDrag(true);
      b->Wake();
    }
    held_ = -1;
    holdDistanceBias_ = 0.f;
  }
  void Drop() { Release(); }

  // the GMod physgun's secondary fire: freeze the object under the crosshair
  // (motion disabled, it stays in place) or unfreeze it; a held object frozen
  // this way is let go first, as the beam can no longer steer it.
  bool FreezeToggle(const Vec3& eye, const Vec3& fwd, float reach) {
    int target = held_;
    if (target < 0) target = RayHit(eye, fwd, reach);
    if (target < 0 || target >= (int)props_.size()) return false;
    Prop& p = props_[(size_t)target];
    if (!p.body || p.noGrab) return false;
    if (held_ == target) Release();
    p.frozen = !p.frozen;
    p.body->EnableMotion(!p.frozen);
    p.body->Wake();
    if (std::getenv("XS_PHYSDIAG"))
      std::printf("[phys] physgun %s prop %d\n", p.frozen ? "froze" : "unfroze", target);
    return true;
  }

  bool HeldFrozen() const {
    return held_ >= 0 && (size_t)held_ < props_.size() && props_[(size_t)held_].frozen;
  }

  bool Frozen(int index) const {
    return index >= 0 && index < (int)props_.size() && props_[(size_t)index].frozen;
  }

  // the physgun's mouse wheel: move the hold point along the view (inches)
  void AdjustHoldDistance(float inches) {
    holdDistanceBias_ = std::clamp(holdDistanceBias_ + inches, -48.f, 144.f);
    if (std::getenv("XS_PHYSDIAG"))
      std::printf("[phys] physgun hold distance %.0f in\n", holdDistanceBias_);
  }

  // the physgun's +reload: turn the held object by `degrees` around its own
  // vertical in 45-degree steps (the GMod reload turns the carried object)
  bool RotateHeld(float degrees) {
    if (held_ < 0 || (size_t)held_ >= props_.size()) return false;
    const float rad = degrees * 3.14159265f / 360.f;
    const phys::PhysQuat q{0.f, 0.f, std::sin(rad), std::cos(rad)};
    relRot_ = QMul(relRot_, q);
    props_[(size_t)held_].body->Wake();
    if (std::getenv("XS_PHYSDIAG"))
      std::printf("[phys] physgun rotated prop %d by %.0f degrees\n", held_, degrees);
    return true;
  }

  void DebugNear(const Vec3& eye, float r) const {
    for (const Prop& p : props_) {
      if (!p.body) continue;
      const Vec3 at = phys::MetersToInches(p.body->GetPosition());
      if ((at - eye).Length() < r)
        std::printf("[phys]   near prop at %.0f %.0f %.0f mass %.1f box (%.0f %.0f %.0f)-(%.0f %.0f %.0f)\n", at.x, at.y, at.z,
                    p.body->GetMass(), p.model->studio.mins.x, p.model->studio.mins.y, p.model->studio.mins.z,
                    p.model->studio.maxs.x, p.model->studio.maxs.y, p.model->studio.maxs.z);
    }
  }
  // the gravity gun's throw of the held object (Pickup_DefaultPhysGunLaunchVelocity):
  // 1500 in/s up to 100 kg, down to 700 at 600 kg
  void Launch(const Vec3& fwd) {
    if (held_ < 0) return;
    Prop& p = props_[(size_t)held_];
    Release();
    const float m = std::min(p.body->GetMass(), 1000.f);
    float speed = 1500.f;
    if (m > 100.f) {
      const float t = std::clamp((m - 100.f) / 500.f, 0.f, 1.f);
      const float sp = t * t * (3.f - 2.f * t);  // SimpleSpline
      speed = 1500.f + (700.f - 1500.f) * sp;
    }
    if (std::getenv("XS_PHYSDIAG"))
      std::printf("[phys] physcannon launch: mass %.0f kg, speed %.0f in/s\n", m, speed);
    p.body->SetLinearVelocity(fwd * (speed * phys::kMetersPerInch));
    // Pickup_PhysGunLaunchAngularImpulse: RandomAngularImpulse(-600, 600),
    // added to the body's current spin (degrees in the SDK -> radians here)
    static std::mt19937 arng(0x5eed);
    std::uniform_real_distribution<float> ar(-600.f, 600.f);
    const float d2r = 3.14159265f / 180.f;
    const Vec3 spin = p.body->GetAngularVelocity();
    p.body->SetAngularVelocity(spin + Vec3(ar(arng), ar(arng), ar(arng)) * d2r);
    p.body->Wake();
  }
  // the gravity gun's punt (PuntVPhysics): 15000 at the centre and mass * 600 at
  // the point hit (vphysics impulses in kg in/s), the mass counted up to 250 kg
  bool Punt(const Vec3& eye, const Vec3& fwd, float reach) {
    float t = 0.f;
    const int i = RayHit(eye, fwd, reach, &t);
    float td = 0.f;
    int doll = -1;
    if (RayHitRagdoll(eye, fwd, i >= 0 ? t : reach, &td, &doll, nullptr)) {
      PuntRagdoll(doll, fwd);
      return true;
    }
    if (i < 0) return false;
    Prop& p = props_[(size_t)i];
    if (p.noGrab) return false;
    const float m = std::min(p.body->GetMass(), 250.f);
    p.body->ApplyImpulse(fwd * (15000.f * phys::kMetersPerInch));
    p.body->ApplyImpulseAt(fwd * (m * 600.f * phys::kMetersPerInch), phys::InchesToMeters(eye + fwd * t));
    return true;
  }
  // the gravity gun's secondary "pull" (CWeaponPhysCannon::FindObject: a target
  // too far/heavy to grab is nudged towards the player with physcannon_pullforce
  // 4000; light props below 50 kg scale the force by (mass+0.5)/50)
  bool Pull(const Vec3& eye, const Vec3& fwd, float reach) {
    float t = 0.f;
    int i = RayHit(eye, fwd, reach, &t);
    if (i < 0) i = RayHitCone(eye, fwd, reach, 0.97f, &t);  // physcannon_cone
    if (i < 0) return false;
    Prop& p = props_[(size_t)i];
    if (p.noGrab) return false;
    Vec3 dir = eye - phys::MetersToInches(p.body->GetMassCenter());
    const float len = dir.Length();
    if (len < 1.f) return false;
    dir = dir * (1.f / len);
    float force = 4000.f;
    const float mass = p.body->GetMass();
    if (mass < 50.f) force *= (mass + 0.5f) / 50.f;
    p.body->ApplyForce(dir * (force * phys::kMetersPerInch));
    p.body->Wake();
    if (std::getenv("XS_PHYSDIAG"))
      std::printf("[phys] physcannon pull: prop %d mass %.0f kg, force %.0f N towards eye\n", i, mass, force);
    return true;
  }
  // a bullet or a blow on a prop: an impulse at the point hit (inches, kg in/s)
  void Push(int i, const Vec3& dir, float impulse, const Vec3& pointInches) {
    if (i < 0 || i >= (int)props_.size() || !props_[(size_t)i].body) return;
    props_[(size_t)i].body->ApplyImpulseAt(dir * (impulse * phys::kMetersPerInch), phys::InchesToMeters(pointInches));
  }
  // a blast: every prop within radius is thrown away from the centre, less with the distance
  void Explode(const Vec3& centreInches, float radius, float impulse) {
    for (Prop& p : props_) {
      if (!p.body || p.body->GetType() != phys::PhysType::Dynamic) continue;
      const Vec3 at = phys::MetersToInches(p.body->GetPosition());
      Vec3 d = at - centreInches;
      const float len = d.Length();
      if (len > radius) continue;
      d = len > 1e-3f ? d * (1.f / len) : Vec3(0, 0, 1);
      d = (d + Vec3(0, 0, 0.3f)) * (1.f / (d + Vec3(0, 0, 0.3f)).Length());
      const float k = 1.f - len / radius;
      p.body->ApplyImpulse(d * (impulse * k * phys::kMetersPerInch));
    }
  }
  // the surfaceprop of a prop (its impact decal and sound)
  std::string SurfaceName(int i) const {
    if (i < 0 || i >= (int)props_.size() || !surfaces_) return "default";
    return surfaces_->GetSurfaceData(props_[(size_t)i].surface).name;
  }
  bool Holding() const { return held_ >= 0; }
  bool HeldPosition(Vec3& out) const {
    if (held_ < 0 || (size_t)held_ >= props_.size() || !props_[(size_t)held_].body) return false;
    out = phys::MetersToInches(props_[(size_t)held_].body->GetPosition());
    return true;
  }

  // collision categories: the map and the props, the player's body (it does not
  // collide with the prop it holds)
  static constexpr uint64_t kCatProp = 1, kCatPlayer = 2, kMaskAll = ~0ull;

  // the dynamic props as brushes for the player's own traces, rebuilt each frame
  // around the player (the held prop is left out: the hand has it)
  const xs::XWorld& DynamicWorld() const { return dyn_; }
  void BuildDynamic(const Vec3& centreInches, float radiusInches) {
    dyn_.brushes.clear();
    dyn_.brushSides.clear();
    dyn_.planes.clear();
    for (size_t i = 0; i < props_.size(); i++) {
      Prop& p = props_[i];
      if (!p.body || p.body->GetType() != phys::PhysType::Dynamic || (int)i == held_ || p.noGrab) continue;
      const Vec3 o = phys::MetersToInches(p.body->GetPosition());
      if ((o - centreInches).Length() > radiusInches) continue;
      float r[3][3];
      Rows(p.body->GetRotation(), r);
      for (const StudioHull& h : p.model->hulls) {
        std::vector<Vec3> pts;
        pts.reserve(h.points.size());
        for (const Vec3& q : h.points)
          pts.push_back(Vec3(r[0][0] * q.x + r[0][1] * q.y + r[0][2] * q.z + o.x,
                             r[1][0] * q.x + r[1][1] * q.y + r[1][2] * q.z + o.y,
                             r[2][0] * q.x + r[2][1] * q.y + r[2][2] * q.z + o.z));
        AddConvexBrush(dyn_, pts, h.tris);
      }
    }
  }

  // Source's player shadow pushes bodies out of the player's hull: the shadow
  // is a heavy kinematic box, so the push is limited by the prop's mass (and
  // the ground friction the solver applies). XSource's Box3D solver does the
  // push during Step, but the player's own trace used to drop the overlap and
  // walk through. This runs BEFORE the player's move: an overlapping body is
  // steered out of the hull by at most its allowed push speed, never through
  // a wall (the map trace gates the correction); a body wedged there stays
  // and now blocks the trace. Called only for a walking player.
  void PlayerPush(const Vec3& feet, float hullHeight, const Vec3& playerVel, float dt) {
    if (!env_ || dt <= 0.f) return;
    const Vec3 pmin = feet - Vec3(16.f, 16.f, 0.f);
    const Vec3 pmax = feet + Vec3(16.f, 16.f, hullHeight);
    for (size_t i = 0; i < props_.size(); i++) {
      Prop& p = props_[i];
      if (!p.body || p.body->GetType() != phys::PhysType::Dynamic || !p.body->IsMotionEnabled() ||
          (int)i == held_)
        continue;
      const Vec3 o = phys::MetersToInches(p.body->GetPosition());
      if ((o - feet).Length() > 260.f) continue;
      float r[3][3];
      Rows(p.body->GetRotation(), r);
      Vec3 mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
      for (const StudioHull& h : p.model->hulls)
        for (const Vec3& q : h.points) {
          const Vec3 w(r[0][0] * q.x + r[0][1] * q.y + r[0][2] * q.z + o.x,
                       r[1][0] * q.x + r[1][1] * q.y + r[1][2] * q.z + o.y,
                       r[2][0] * q.x + r[2][1] * q.y + r[2][2] * q.z + o.z);
          mn = xs::Vec3(std::min(mn.x, w.x), std::min(mn.y, w.y), std::min(mn.z, w.z));
          mx = xs::Vec3(std::max(mx.x, w.x), std::max(mx.y, w.y), std::max(mx.z, w.z));
        }
      const Vec3 ovMin(xs::Vec3(std::max(mn.x, pmin.x), std::max(mn.y, pmin.y), std::max(mn.z, pmin.z)));
      const Vec3 ovMax(xs::Vec3(std::min(mx.x, pmax.x), std::min(mx.y, pmax.y), std::min(mx.z, pmax.z)));
      const Vec3 ov = ovMax - ovMin;
      if (ov.x <= 0.f || ov.y <= 0.f || ov.z <= 0.f) continue;
      // Only a horizontal contact is a push: when the smallest overlap is
      // vertical the player is landing on (or head-butting) the prop, and the
      // movement trace must stop him — pushing the body down into the floor
      // would let him fall through it.
      if (ov.z < ov.x && ov.z < ov.y) continue;
      int axis = ov.y < ov.x ? 1 : 0;
      Vec3 dir(0.f, 0.f, 0.f);
      const Vec3 centre = (mn + mx) * 0.5f;
      const Vec3 pc = (pmin + pmax) * 0.5f;
      const Vec3 flat = Vec3(centre.x - pc.x, centre.y - pc.y, 0.f);
      dir = flat.Length() > 0.01f ? Vec3(flat.x, flat.y, 0.f) * (1.f / flat.Length())
                                  : Vec3(axis == 0 ? 1.f : 0.f, axis == 1 ? 1.f : 0.f, 0.f);
      const float mass = std::max(1.f, p.body->GetMass());
      // the player's 85 kg shadow against a 30 kg crate moves it freely; a
      // 250 kg prop only inches along (Source's mass-limited solver response)
      const float massFactor = std::clamp(85.f / mass, 0.05f, 1.f);
      const float maxSpeed = 200.f * massFactor;  // in/s, a walking push
      // the shadow controller steers only the horizontal velocity; keep the
      // body's vertical (gravity) component instead of zeroing it, or a held
      // overlap would make a crate hover
      // The player's movement trace stops at the prop, so his actual velocity
      // can already be zero on the first contact. Keep a small shadow push so
      // a barrel still slides out of the hull (Source's kinematic shadow).
      float approach = std::clamp(playerVel.Dot(dir), 0.f, maxSpeed);
      if (approach <= 0.01f) approach = maxSpeed * 0.2f;
      if (approach > 0.f) {
        const Vec3 cur = phys::MetersToInches(p.body->GetLinearVelocity());
        Vec3 v = cur + dir * (approach * 0.5f);
        const float h = std::sqrt(v.x * v.x + v.y * v.y);
        if (h > maxSpeed) {
          v.x *= maxSpeed / h;
          v.y *= maxSpeed / h;
        }
        p.body->SetLinearVelocity(phys::InchesToMeters(v));
        p.body->Wake();
      }
      // positional correction only for a real overlap, bounded by this tick's
      // allowed speed (so a body cannot be teleported through geometry)
      float depth = ov.x;
      if (axis == 1) depth = ov.y;
      if (axis == 2) depth = ov.z;
      float push = std::min(depth, maxSpeed * dt);
      if (push <= 0.001f) continue;
      const Vec3 delta = dir * push;
      if (trace_) {
        Vec3 n;
        const float f = trace_(phys::MetersToInches(p.body->GetPosition()),
                               phys::MetersToInches(p.body->GetPosition()) + delta, &n);
        if (f < 1.f) continue;  // a wall: the prop is wedged, it must block
      }
      p.body->SetPosition(p.body->GetPosition() + phys::InchesToMeters(delta));
      p.body->Wake();
    }
  }

  static phys::PhysQuat QMul(const phys::PhysQuat& a, const phys::PhysQuat& b) {
    return phys::PhysQuat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
  }
  static phys::PhysQuat QConj(const phys::PhysQuat& q) { return phys::PhysQuat{-q.x, -q.y, -q.z, q.w}; }

  // the hold, once a tick (Source's CGrabController::UpdateObject): the target is
  // in front of the view at 24 + the object's reach (or half of it against a wall),
  // kept out of the player's own cylinder, the object's angles follow the yaw;
  // the body is steered to it with bounded speeds, and it is let go when it lags
  // more than 12 in behind (its smoothed error, as the physcannon's)
  void HoldTick(const Vec3& feet, float hullHeight, const Vec3& eye, const Vec3& fwd, float yawDeg, float dt) {
    Prop& p = props_[(size_t)held_];
    float r[3][3];
    Rows(p.body->GetRotation(), r);
    // the object's extent towards the player (CollideGetExtent along -forward)
    Vec3 radial(0.f, 0.f, 0.f);
    float bestDot = -1e30f;
    for (const StudioHull& h : p.model->hulls)
      for (const Vec3& pt : h.points) {
        const Vec3 w(r[0][0] * pt.x + r[0][1] * pt.y + r[0][2] * pt.z, r[1][0] * pt.x + r[1][1] * pt.y + r[1][2] * pt.z,
                     r[2][0] * pt.x + r[2][1] * pt.y + r[2][2] * pt.z);
        const float d = w.Dot(fwd) * -1.f;
        if (d > bestDot) { bestDot = d; radial = w; }
      }
    const float playerRadius = 22.6f;  // the player's OBB radius (16 x 16)
    const float radius = playerRadius + std::fabs(fwd.Dot(radial));
    // the physgun's mouse wheel moves the held object nearer or farther; the
    // gravity gun keeps the SDK's fixed 24 + 2 * radius distance
    const float distance = std::max(8.f, 24.f + radius * 2.f + holdDistanceBias_);
    float reach = distance - radius;
    if (trace_) {
      const float frac = trace_(eye, eye + fwd * distance, nullptr);
      if (frac < 0.5f) reach = radius * 0.5f;
      // never past the wall or the floor the view meets: the object stays this side of it
      else if (frac < 1.f) reach = std::min(reach, std::max(radius * 0.5f, frac * distance - radius));
    }
    Vec3 end = eye + fwd * reach;
    // out of the player's cylinder (its feet to its head)
    const Vec3 nearest(feet.x, feet.y, std::clamp(end.z, feet.z, feet.z + hullHeight));
    Vec3 delta = end - nearest;
    const float len = delta.Length();
    if (len < radius && len > 1e-4f) end = nearest + delta * (radius / len);
    // the target angles: the player's yaw times the object's relative angles
    const float ry = yawDeg * 3.14159265f / 360.f;
    const phys::PhysQuat yq{0.f, 0.f, std::sin(ry), std::cos(ry)};
    const phys::PhysQuat targetRot = QMul(yq, relRot_);
    // CGrabController::ComputeError (before the update): once the first second has
    // passed, the distance from the target is smoothed in over the time since the
    // last check (halved when it would need more than the shadow's speed); more
    // than 12 inches and the object is let go (UpdateObject's flError)
    if (grabErrorTime_ > 0.f) {
      const float et = std::min(grabErrorTime_, 1.f);
      float err = (shadowTargetInches_ - phys::MetersToInches(p.body->GetPosition())).Length();
      if (err / et > shadow_.maxSpeed / phys::kMetersPerInch) err *= 0.5f;
      grabError_ = (1.f - et) * grabError_ + err * et;
    }
    grabErrorTime_ = grabErrorTime_ > 0.f ? 0.f : grabErrorTime_;
    if (grabError_ > 12.f) {
      if (std::getenv("XS_PHYSDIAG"))
        std::printf("[phys] the held prop lags %.0f in: let go (reach %.0f, radius %.0f)\n", grabError_, reach, radius);
      Release();
      return;
    }
    // SetTargetPosition: the target, to be reached within this tick
    shadowTargetInches_ = end;
    shadow_.targetPosition = phys::InchesToMeters(end);
    shadow_.targetRotation = targetRot;
    timeToArrive_ = dt;
    // CGrabController::Simulate: the angular speed grows in as the object settles
    // (m_contactAmount -> 1 at 2/s; no heavy contact is tracked yet), the shadow
    // control steers the body, the error clock runs
    contactAmount_ = std::min(1.f, contactAmount_ + dt * 2.f);
    phys::ShadowControlParams sp = shadow_;
    sp.maxAngular = shadow_.maxAngular * contactAmount_ * contactAmount_ * contactAmount_;
    timeToArrive_ = p.body->ComputeShadowControl(sp, timeToArrive_, dt);
    grabErrorTime_ += dt;
    p.holdTime += dt;
  }

  void Step(float dt, float gravity, bool havePlayer, const Vec3& feet, float hullHeight, const Vec3& eye = Vec3(),
            const Vec3& fwd = Vec3(1, 0, 0), float yawDeg = 0.f) {
    if (!env_) return;
    env_->SetGravity(Vec3(0.f, 0.f, -gravity * phys::kMetersPerInch));
    const float tick = 1.f / 66.666f;
    accum_ = std::min(accum_ + dt, tick * 5.f);
    while (accum_ >= tick) {
      accum_ -= tick;
      if (held_ >= 0 && havePlayer) HoldTick(feet, hullHeight, eye, fwd, yawDeg, tick);
      else if (held_ >= 0) Release();
      if (player_ && playerShadow_) {
        const Vec3 target = havePlayer ? phys::InchesToMeters(feet + Vec3(0.f, 0.f, hullHeight * 0.5f))
                                       : Vec3(0.f, 0.f, -1000.f);
        playerShadow_->UpdateShadow(target, phys::PhysQuat{}, true, tick);
      }
      // A settled map has every dynamic body asleep: there is nothing for
      // Box3D to integrate, only the player's shadow has to follow. Skip the
      // solver in that common case (it was the largest CPU phase on town maps).
      if (Awake() == 0) {
        if (player_ && playerShadow_) {
          const Vec3 target = havePlayer ? phys::InchesToMeters(feet + Vec3(0.f, 0.f, hullHeight * 0.5f))
                                         : Vec3(0.f, 0.f, -1000.f);
          playerShadow_->UpdateShadow(target, phys::PhysQuat{}, true, tick);
        }
        time_ += tick;
        continue;
      }
      // Adaptive substeps: a prop punted at 2000 in/s would move ~0.76 m in one
      // 1/66 s tick, i.e. across several thin walls. Keep the largest per-substep
      // motion near 2 cm; a slow awake prop needs only one substep.
      int subSteps = 1;
      float maxSpeed = 0.f;
      if (!xs::build::kLegacy) {
        for (const Prop& p : props_)
          if (p.body && !p.body->IsAsleep()) maxSpeed = std::max(maxSpeed, p.body->GetLinearVelocity().Length());
        const float motion = maxSpeed * tick;
        if (motion > 0.02f) subSteps = std::max(subSteps, (int)std::ceil(motion / 0.02f));
        subSteps = std::min(subSteps, 16);
      } else {
        subSteps = 2;
      }
      if (std::getenv("XS_PHYSDIAG") && std::fmod(time_, 1.f) < tick)
        std::printf("[phys] awake %d maxSpeed %.2f m/s substeps %d\n", Awake(), maxSpeed, subSteps);
      env_->Step(tick, subSteps);
      // A settled ragdoll's ball-socket chain can keep Box3D integrating tiny
      // constraint corrections forever. Sleep the whole chain after 1.5 s under
      // the noise threshold; the next impact wakes its bodies again.
      for (Doll& d : dolls_) {
        float maxV = 0.f, maxW = 0.f;
        bool awakeBody = false;
        for (phys::IPhysicsObject* b : d.bodies) {
          if (!b || b->IsAsleep()) continue;
          awakeBody = true;
          maxV = std::max(maxV, b->GetLinearVelocity().Length());
          maxW = std::max(maxW, b->GetAngularVelocity().Length());
        }
        if (!awakeBody) { d.idle = 0.f; continue; }
        if (maxV < 0.05f && maxW < 0.15f) d.idle += tick; else d.idle = 0.f;
        if (d.idle > 1.5f) {
          for (phys::IPhysicsObject* b : d.bodies)
            if (b) b->Sleep();
          d.idle = 0.f;
          if (std::getenv("XS_PHYSDIAG"))
            std::printf("[phys] ragdoll settled: bodies put to sleep\n");
        }
      }
      time_ += tick;
      GuardTunnels();
      // XS_PHYSTRACK="x y z": the prop spawned nearest that point, twice a second
      if (const char* tr = std::getenv("XS_PHYSTRACK")) {
        Vec3 want;
        if (std::sscanf(tr, "%f %f %f", &want.x, &want.y, &want.z) == 3 &&
            std::fmod(time_, 0.5f) < tick && !props_.empty()) {
          size_t best = 0;
          for (size_t i = 1; i < props_.size(); i++)
            if ((props_[i].spawn - want).Length() < (props_[best].spawn - want).Length()) best = i;
          const Prop& p = props_[best];
          const Vec3 at = phys::MetersToInches(p.body->GetPosition());
          const Vec3 v = phys::MetersToInches(p.body->GetLinearVelocity());
          std::printf("[phys] track %.1f s: %s at %.0f %.0f %.1f, v %.0f %.0f %.0f, mass %.0f, submerged %.2f, %s\n",
                      time_, p.model->path.c_str(), at.x, at.y, at.z, v.x, v.y, v.z, p.body->GetMass(),
                      p.body->GetSubmergedFraction(), p.body->IsAsleep() ? "asleep" : "awake");
        }
      }
      // XS_PHYSDIAG: how far the props went from their spawn after 3 s
      if (std::getenv("XS_PHYSDIAG") && time_ >= 3.f && time_ - tick < 3.f) {
        int moved = 0, fell = 0;
        float most = 0.f;
        for (const Prop& p : props_) {
          const Vec3 at = phys::MetersToInches(p.body->GetPosition());
          const float dd = (at - p.spawn).Length();
          most = std::max(most, dd);
          if (dd > 100.f)
            std::printf("[phys]   far: %s spawn %.0f %.0f %.0f -> %.0f %.0f %.0f mass %.1f\n", p.model->path.c_str(),
                        p.spawn.x, p.spawn.y, p.spawn.z, at.x, at.y, at.z, p.body->GetMass());
          if (dd > 8.f) moved++;
          if (at.z < p.spawn.z - 200.f) fell++;
        }
        std::printf("[phys] after 3 s: %d awake, %d moved > 8 units, %d fell > 200, farthest %.0f\n", Awake(), moved,
                    fell, most);
        for (const Doll& d : dolls_) {  // a ragdoll: its root and how far its bodies spread
          Vec3 root;
          float spread = 0.f;
          bool first = true;
          for (phys::IPhysicsObject* b : d.bodies) {
            if (!b) continue;
            const Vec3 at = phys::MetersToInches(b->GetPosition());
            if (first) { root = at; first = false; }
            spread = std::max(spread, (at - root).Length());
          }
          std::printf("[phys]   ragdoll root %.0f %.0f %.0f, bodies within %.0f\n", root.x, root.y, root.z, spread);
        }
      }
    }
  }

  // the last guard against tunnelling (vphysics never lets a body's centre cross the
  // world): a dynamic body whose origin went through a wall or the terrain within one
  // tick is put back where it was and bounces off the plane it crossed. Box3D's
  // continuous collision catches nearly all of it; this catches what is left
  // (a body that started the tick touching the wall, a prop squeezed by the hand).
  void GuardTunnels() {
    if (!trace_) return;
    for (size_t i = 0; i < props_.size(); i++) {
      Prop& p = props_[i];
      if (!p.body || p.body->GetType() != phys::PhysType::Dynamic) continue;
      // the centre of mass: a model's origin is often on its base, on the floor
      const Vec3 cur = phys::MetersToInches(p.body->GetMassCenter());
      const Vec3 org = p.body->GetPosition();
      if (!p.haveLast || p.body->IsAsleep()) { p.last = cur; p.lastOrigin = org; p.haveLast = true; continue; }
      const Vec3 move = cur - p.last;
      if (move.Dot(move) > 0.25f) {  // more than half an inch this tick
        Vec3 n(0.f, 0.f, 0.f);
        const float f = trace_(p.last, cur, &n);
        if (f < 1.f && f > 0.f) {  // f 0: it starts on the plane (placed into it), no crossing
          tunnels_++;
          const Vec3 v = p.body->GetLinearVelocity();
          if (std::getenv("XS_PHYSDIAG"))
            std::printf("[phys] prop %zu (%s) crossed the world (%.1f %.1f %.1f -> %.1f %.1f %.1f, %.0f in/s, plane %.2f %.2f %.2f at %.2f)\n",
                        i, p.model->path.c_str(), p.last.x, p.last.y, p.last.z, cur.x, cur.y, cur.z,
                        v.Length() / phys::kMetersPerInch, n.x, n.y, n.z, f);
          static const bool off = std::getenv("XS_NOTUNNELGUARD") != nullptr;  // count only (tests)
          if (off) { p.last = cur; p.lastOrigin = org; continue; }
          const float into = v.Dot(n);
          const Vec3 nv = into < 0.f ? v - n * (into * 1.3f) : v;  // the speed into the plane bounced away, damped
          p.body->SetPosition(p.lastOrigin);
          p.body->SetLinearVelocity(nv);
          p.body->SetAngularVelocity(p.body->GetAngularVelocity() * 0.5f);
          continue;  // last stays: the place it was put back to
        }
      }
      p.last = cur;
      p.lastOrigin = org;
    }
  }
  int Tunnels() const { return tunnels_; }

  // a prop the mapper sank into the ground (a boat on a beach: its hull 8 inches
  // into the sand) stays where it was placed until something touches it, as under
  // IVP, whose penetration recovery is gentle; Box3D pushes such a body out at up
  // to 3 m/s, so it would visibly jump up at the start. Each hull point is traced
  // down from 40 units above: deeper than 2 units under the first surface, and the
  // body starts asleep (it wakes on a touch, a shot, the gravity gun)
  void SettlePlaced() {
    if (!trace_) return;
    int settled = 0;
    for (Prop& p : props_) {
      if (!p.body || p.body->GetType() != phys::PhysType::Dynamic || p.body->IsAsleep()) continue;
      float r[3][3];
      Rows(p.body->GetRotation(), r);
      const Vec3 o = phys::MetersToInches(p.body->GetPosition());
      float deepest = 0.f;
      for (const StudioHull& h : p.model->hulls)
        for (const Vec3& q : h.points) {
          const Vec3 w(r[0][0] * q.x + r[0][1] * q.y + r[0][2] * q.z + o.x, r[1][0] * q.x + r[1][1] * q.y + r[1][2] * q.z + o.y,
                       r[2][0] * q.x + r[2][1] * q.y + r[2][2] * q.z + o.z);
          const float f = trace_(w + Vec3(0.f, 0.f, 40.f), w, nullptr);
          if (f < 1.f) deepest = std::max(deepest, 40.f * (1.f - f));
        }
      if (deepest > 2.f) {
        p.body->Sleep();
        settled++;
        if (std::getenv("XS_PHYSDIAG"))
          std::printf("[phys]   %s placed %.1f into the world: starts asleep\n", p.model->path.c_str(), deepest);
      }
    }
    if (settled) std::printf("[phys] %d props placed into the world start asleep\n", settled);
  }

  // ---- ragdolls (vphysics' RagdollCreate, written anew) ----
  // Each .phy solid is a body placed at its bone's transform in the model's
  // ragdoll pose (the "ragdoll" sequence, else the first one), its convex pieces
  // in that bone's space; each ragdollconstraint is a ball socket at the child
  // bone's origin whose frame turns the bone's x axis into the twist axis: the
  // twist range is the x limits, the cone the largest of the y and z limits.
  // Drawing: the bones with a body take its transform, the others follow their
  // parent with the pose's local offset; the model is skinned to them.
  bool AddRagdoll(rhi::IRenderer* rend, const source::GameFileSystem& fs, std::string mdl, const Vec3& org,
                  const Vec3& ang, int skin = 0, bool asleep = false) {
    if (!env_) return false;
    std::replace(mdl.begin(), mdl.end(), '\\', '/');
    auto mit = dollModels_.find(mdl);
    if (mit == dollModels_.end()) mit = dollModels_.emplace(mdl, LoadDollModel(fs, mdl)).first;
    const std::shared_ptr<DollModel> m = mit->second;
    if (!m) return false;
    Doll d;
    d.model = m;
    float er[3][3];
    AngleMatrix(ang, er);
    const size_t nb = m->sk.bones.size();
    // the bones' world transforms at spawn (entity * pose)
    std::vector<Affine3> world(nb);
    for (size_t b = 0; b < nb; b++) {
      Affine3 pose = Affine3::From(&m->pose[b * 12]);
      Affine3 ent;
      for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) ent.m[r][c] = er[r][c];
      }
      ent.m[0][3] = org.x; ent.m[1][3] = org.y; ent.m[2][3] = org.z;
      world[b] = Affine3::Mul(ent, pose);
    }
    d.bodies.assign(m->rag.parts.size(), nullptr);
    for (size_t i = 0; i < m->rag.parts.size(); i++) {
      const StudioRagdoll::Part& part = m->rag.parts[i];
      const int bone = m->partBone[i];
      if (bone < 0 || part.hulls.empty()) continue;
      phys::ObjectDesc od;
      od.type = phys::PhysType::Dynamic;
      od.shape = phys::PhysShape::Convex;
      float r[3][3];
      for (int a = 0; a < 3; a++)
        for (int c = 0; c < 3; c++) r[a][c] = world[(size_t)bone].m[a][c];
      od.position = phys::InchesToMeters(Vec3(world[(size_t)bone].m[0][3], world[(size_t)bone].m[1][3], world[(size_t)bone].m[2][3]));
      od.rotation = QuatFromMatrix(r);
      for (const StudioHull& h : part.hulls) {
        std::vector<Vec3> pts;
        for (const Vec3& p : h.points) pts.push_back(phys::InchesToMeters(p));
        od.convexes.push_back(std::move(pts));
      }
      od.mass = part.mass > 0.f ? part.mass : 5.f;
      od.linearDamping = part.damping;
      od.angularDamping = part.rotdamping;
      od.startAsleep = asleep;
      od.bullet = true;
      const int si = part.surfaceprop.empty() ? -1 : surfaces_->GetSurfaceIndex(part.surfaceprop.c_str());
      od.surfaceIndex = si >= 0 ? si : defaultSurf_;
      d.bodies[i] = env_->CreateObject(od);
      if (d.bodies[i]) d.bodies[i]->SetCollisionBits(kCatProp, kMaskAll);
    }
    for (const StudioRagdoll::Joint& j : m->rag.joints) {
      if (j.parent < 0 || j.child < 0 || !d.bodies[(size_t)j.parent] || !d.bodies[(size_t)j.child]) continue;
      const int cb = m->partBone[(size_t)j.child];
      const Affine3& cw = world[(size_t)cb];
      phys::ConstraintDesc c;
      c.type = phys::ConstraintType::BallSocket;
      c.objA = d.bodies[(size_t)j.parent];
      c.objB = d.bodies[(size_t)j.child];
      c.anchor = phys::InchesToMeters(Vec3(cw.m[0][3], cw.m[1][3], cw.m[2][3]));
      float r[3][3];
      for (int a = 0; a < 3; a++)
        for (int k = 0; k < 3; k++) r[a][k] = cw.m[a][k];
      // the child bone's frame turned so its z axis is the bone's x (the twist axis):
      // a quarter turn about the bone's y
      const phys::PhysQuat bq = QuatFromMatrix(r);
      const float h = 0.70710678f;
      c.frame = QMul(bq, phys::PhysQuat{0.f, h, 0.f, h});
      c.useFrame = true;
      const float d2r = 3.14159265f / 180.f;
      const float cone = std::max(std::max(std::fabs(j.min[1]), std::fabs(j.max[1])),
                                  std::max(std::fabs(j.min[2]), std::fabs(j.max[2])));
      c.enableCone = true;
      c.coneAngle = std::clamp(cone, 2.f, 178.f) * d2r;
      c.enableTwist = true;
      c.twistLower = std::min(j.min[0], -1.f) * d2r;
      c.twistUpper = std::max(j.max[0], 1.f) * d2r;
      if (phys::IPhysicsConstraint* jc = env_->CreateConstraint(c)) d.joints.push_back(jc);
    }
    // the drawn pieces
    for (const DollModel::Piece& piece : m->pieces) {
      Part part;
      std::string chosen;
      for (const std::string& cand : StudioMaterialCandidates(m->studio, piece.material, skin))
        if (texture_ && texture_(cand)) { chosen = cand; break; }
      part.tex = chosen.empty() || !texture_ ? 0 : texture_(chosen);
      part.cull = !(noCull_ && noCull_(chosen));
      part.mat = MaterialFor(chosen, part.tex, org);
      part.mesh = rend->CreateDynamicMesh(piece.src.size() * 21 * sizeof(float), piece.idx.size());
      if (part.mesh) d.parts.push_back(part);
    }
    d.entity = world;  // the spawn transforms (bones without a body and no parent body stay here)
    dolls_.push_back(std::move(d));
    return true;
  }
  size_t RagdollCount() const { return dolls_.size(); }
  // every ragdoll removed (the bodies of an earlier scene are cleared)
  void RemoveRagdolls(rhi::IRenderer* rend) {
    if (!env_) return;
    for (Doll& d : dolls_) {
      for (phys::IPhysicsConstraint* j : d.joints) env_->DestroyConstraint(j);
      for (phys::IPhysicsObject* b : d.bodies)
        if (b) env_->DestroyObject(b);
      for (Part& part : d.parts)
        if (rend && part.mesh) rend->DestroyMesh(part.mesh);
    }
    dolls_.clear();
  }

  // one ragdoll by index (an NPC's corpse); later ragdoll indices shift down
  void RemoveRagdoll(rhi::IRenderer* rend, int index) {
    if (!env_ || index < 0 || (size_t)index >= dolls_.size()) return;
    Doll& d = dolls_[(size_t)index];
    for (phys::IPhysicsConstraint* j : d.joints) env_->DestroyConstraint(j);
    for (phys::IPhysicsObject* b : d.bodies)
      if (b) env_->DestroyObject(b);
    for (Part& part : d.parts)
      if (rend && part.mesh) rend->DestroyMesh(part.mesh);
    dolls_.erase(dolls_.begin() + index);
  }

  // the nearest ragdoll body on the ray (its part's box in body space): true with
  // the doll, the part and the distance (inches)
  bool RayHitRagdoll(const Vec3& eye, const Vec3& dir, float maxDist, float* t, int* doll, int* part) const {
    float best = maxDist;
    bool hit = false;
    for (size_t di = 0; di < dolls_.size(); di++) {
      const Doll& d = dolls_[di];
      for (size_t pi = 0; pi < d.bodies.size(); pi++) {
        const phys::IPhysicsObject* b = d.bodies[pi];
        if (!b) continue;
        float tt = 0.f;
        if (RayBox(b, d.model->partMins[pi], d.model->partMaxs[pi], eye, dir, best, &tt) && tt < best) {
          best = tt;
          hit = true;
          if (doll) *doll = (int)di;
          if (part) *part = (int)pi;
        }
      }
    }
    if (t) *t = best;
    return hit;
  }
  // a bullet or a blow on a ragdoll body (the impulse at the point, kg in/s)
  void PushRagdoll(int doll, int part, const Vec3& dir, float impulse, const Vec3& pointInches) {
    if (doll < 0 || doll >= (int)dolls_.size()) return;
    Doll& d = dolls_[(size_t)doll];
    if (part < 0 || part >= (int)d.bodies.size() || !d.bodies[(size_t)part]) return;
    d.bodies[(size_t)part]->ApplyImpulseAt(dir * (impulse * phys::kMetersPerInch), phys::InchesToMeters(pointInches));
  }
  // CWeaponPhysCannon::PuntRagdoll: every body of the ragdoll gets forward * 1500
  // in/s, a punt aimed down bounces off the ground (z * -0.65)
  void PuntRagdoll(int doll, Vec3 fwd) {
    if (doll < 0 || doll >= (int)dolls_.size()) return;
    if (fwd.z < 0.f) fwd.z *= -0.65f;
    const Vec3 v = fwd * (1500.f * phys::kMetersPerInch);
    for (phys::IPhysicsObject* b : dolls_[(size_t)doll].bodies)
      if (b) b->SetLinearVelocity(b->GetLinearVelocity() + v);
  }

  // the map's water: every solid-world brush of CONTENTS_WATER is a fluid volume
  // (its box, its top the surface) of the "water" surface's density
  void BuildFluids(const XWorld& world) {
    float density = 1000.f;
    const int wi = surfaces_->GetSurfaceIndex("water");
    if (wi >= 0) density = std::max(100.f, surfaces_->GetSurfaceData(wi).density);
    int n = 0;
    for (const Brush& b : world.brushes) {
      if (b.model != 0 || !(b.contents & 0x20)) continue;  // CONTENTS_WATER
      const std::vector<Vec3> pts = collision::BrushPoints(world, b);
      if (pts.size() < 4) continue;
      Vec3 lo = pts[0], hi = pts[0];
      for (const Vec3& p : pts) {
        lo = Vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
        hi = Vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
      }
      phys::FluidDesc f;
      f.mins = phys::InchesToMeters(lo);
      f.maxs = phys::InchesToMeters(hi);
      f.surfaceZ = f.maxs.z;
      f.density = density;
      env_->AddFluid(f);
      n++;
    }
    if (n) std::printf("[phys] %d water volumes\n", n);
  }

  // the map's constraint entities (CPhysConstraint and its kinds, checked against
  // the SDK's physconstraint.cpp, code our own): attach1/attach2 name physics props
  // (an info_constraint_anchor stands for its parent prop); a name that is no
  // physics object (a rope, a brush, nothing) is the world. phys_ballsocket pivots
  // at its origin, phys_hinge turns about origin -> hingeaxis with hingefriction,
  // phys_constraint welds, phys_slideconstraint slides along origin -> slideaxis
  // within that span, phys_lengthconstraint ties origin (on attach1) and
  // attachpoint (on attach2) by their distance + addlength, at least minlength.
  // forcelimit / torquelimit are pounds (lbs2kg, against the gravity); the
  // spawnflag 1 (start inactive) waits for an input that is not wired yet.
  void BuildConstraints(const std::vector<Entity>& ents) {
    auto vec = [](const Entity& e, const char* k, Vec3& out) {
      const std::string* v = e.Get(k);
      return v && std::sscanf(v->c_str(), "%f %f %f", &out.x, &out.y, &out.z) == 3;
    };
    auto num = [](const Entity& e, const char* k, float def) {
      const std::string* v = e.Get(k);
      return v ? (float)std::atof(v->c_str()) : def;
    };
    std::map<std::string, const Entity*> byName;
    for (const Entity& e : ents)
      if (const std::string* tn = e.Get("targetname")) byName.emplace(*tn, &e);
    auto propNamed = [&](const std::string& name) -> phys::IPhysicsObject* {
      if (name.empty()) return nullptr;
      std::string want = name;
      if (auto it = byName.find(name); it != byName.end()) {
        const std::string* cls = it->second->GetClassname();
        if (cls && *cls == "info_constraint_anchor")
          if (const std::string* parent = it->second->Get("parentname")) want = *parent;
      }
      for (Prop& p : props_)
        if (p.body && !p.name.empty() && p.name == want && p.body->GetType() == phys::PhysType::Dynamic) return p.body;
      return nullptr;
    };
    const float g = 600.f * phys::kMetersPerInch;  // sv_gravity in m/s^2
    int made = 0, skipped = 0;
    constraintStates_.clear();
    for (const Entity& e : ents) {
      const std::string* cls = e.GetClassname();
      if (!cls || cls->rfind("phys_", 0) != 0) continue;
      const std::string& c = *cls;
      const bool ball = c == "phys_ballsocket", hinge = c == "phys_hinge", weld = c == "phys_constraint",
                 slide = c == "phys_slideconstraint", length = c == "phys_lengthconstraint";
      if (!ball && !hinge && !weld && !slide && !length) continue;
      if (((int)num(e, "spawnflags", 0.f) & 1) != 0) { skipped++; continue; }  // SF_CONSTRAINT_START_INACTIVE
      const std::string* a1 = e.Get("attach1");
      const std::string* a2 = e.Get("attach2");
      phys::IPhysicsObject* A = propNamed(a1 ? *a1 : std::string());
      phys::IPhysicsObject* B = propNamed(a2 ? *a2 : std::string());
      if (!A && !B) { skipped++; continue; }
      Vec3 org;
      vec(e, "origin", org);
      phys::ConstraintDesc d;
      d.objA = A;
      d.objB = B;
      d.anchor = phys::InchesToMeters(org);
      d.forceLimit = num(e, "forcelimit", 0.f) * 0.45359237f * g;
      d.torqueLimit = num(e, "torquelimit", 0.f) * 0.45359237f * g;
      if (ball) {
        d.type = phys::ConstraintType::BallSocket;
      } else if (weld) {
        d.type = phys::ConstraintType::Weld;
      } else if (hinge) {
        Vec3 axisEnd;
        if (!vec(e, "hingeaxis", axisEnd)) axisEnd = org + Vec3(0, 0, 1);
        d.type = phys::ConstraintType::Hinge;
        d.axis = axisEnd - org;
        // SetAxisFriction(friction * 1000), IVP torque units (kg in^2/s^2) to N m
        d.friction = num(e, "hingefriction", 0.f) * 1000.f * phys::kMetersPerInch * phys::kMetersPerInch;
      } else if (slide) {
        Vec3 axisEnd;
        if (!vec(e, "slideaxis", axisEnd)) { skipped++; continue; }
        Vec3 axis = axisEnd - org;
        const float len = axis.Length();
        if (len < 1e-3f) { skipped++; continue; }
        axis = axis * (1.f / len);
        d.type = phys::ConstraintType::Sliding;
        d.axis = axis;
        // the span origin..axis end, measured from the attached body where it is now
        phys::IPhysicsObject* moving = B ? B : A;
        const float at = axis.Dot(phys::MetersToInches(moving->GetPosition()));
        float lo = axis.Dot(org), hi = axis.Dot(axisEnd);
        if (hi < lo) std::swap(lo, hi);
        lo = std::min(lo, at);
        hi = std::max(hi, at);
        d.enableLimit = true;
        d.lowerLimit = (lo - at) * phys::kMetersPerInch;
        d.upperLimit = (hi - at) * phys::kMetersPerInch;
        d.anchor = moving->GetPosition();
      } else {
        Vec3 attach;
        if (!vec(e, "attachpoint", attach)) attach = org;
        d.type = phys::ConstraintType::Length;
        d.anchorB = phys::InchesToMeters(attach);
        const float dist = (attach - org).Length() + num(e, "addlength", 0.f);
        d.maxLength = std::max(1.f, dist) * phys::kMetersPerInch;
        d.minLength = std::max(0.f, num(e, "minlength", 0.f)) * phys::kMetersPerInch;
      }
      if (phys::IPhysicsConstraint* ptr = env_->CreateConstraint(d)) {
        made++;
        ConstraintRecord r;
        r.ptr = ptr;
        r.data.classname = c;
        r.data.attach1 = a1 ? *a1 : std::string();
        r.data.attach2 = a2 ? *a2 : std::string();
        r.data.type = d.type;
        r.data.anchor = d.anchor;
        r.data.anchorB = d.anchorB;
        r.data.axis = d.axis;
        r.data.frame = d.frame;
        r.data.enableLimit = d.enableLimit;
        r.data.enableMotor = d.enableMotor;
        r.data.collideConnected = d.collideConnected;
        r.data.enableCone = d.enableCone;
        r.data.enableTwist = d.enableTwist;
        r.data.lowerLimit = d.lowerLimit;
        r.data.upperLimit = d.upperLimit;
        r.data.motorSpeed = d.motorSpeed;
        r.data.maxMotorForce = d.maxMotorForce;
        r.data.minLength = d.minLength;
        r.data.maxLength = d.maxLength;
        r.data.forceLimit = d.forceLimit;
        r.data.torqueLimit = d.torqueLimit;
        r.data.friction = d.friction;
        r.data.coneAngle = d.coneAngle;
        r.data.twistLower = d.twistLower;
        r.data.twistUpper = d.twistUpper;
        r.data.current = ptr->GetCurrentValue();
        r.data.broken = ptr->IsBroken();
        r.data.valid = ptr->IsValid();
        constraintStates_.push_back(std::move(r));
      } else {
        skipped++;
      }
    }
    if (made || skipped) std::printf("[phys] %d constraints (%d skipped)\n", made, skipped);
  }
  // a test of the above: the given model thrown from the eye in n directions around
  // (slightly down) at the given speed (inches/s); the console's phys_shootring
  // a thrown entity on vphysics (npc_grenade_frag: Fraggrenade_Create with its
  // velocity and AngularImpulse in degrees/s): the prop's index, -1 failed
  int Throw(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& mdl, const Vec3& at,
            const Vec3& ang, const Vec3& velInches, const Vec3& angImpulseDeg) {
    if (!AddProp(rend, fs, mdl, at, ang)) return -1;
    Prop& p = props_.back();
    p.body->SetLinearVelocity(velInches * phys::kMetersPerInch);
    p.body->SetAngularVelocity(angImpulseDeg * (3.14159265f / 180.f));
    p.body->Wake();
    return (int)props_.size() - 1;
  }
  // the body behind a prop index (a stored index checks it is still the same prop)
  const void* PropId(int i) const {
    return i >= 0 && (size_t)i < props_.size() ? static_cast<const void*>(props_[(size_t)i].body) : nullptr;
  }
  // the mass of the prop with this targetname in kg (filter_activator_mass_greater);
  // 0 when no prop has the name
  float MassByName(const std::string& name) const {
    if (name.empty()) return 0.f;
    for (const Prop& p : props_)
      if (p.body && p.name == name) return p.body->GetMass();
    return 0.f;
  }
  bool PropPosition(int i, Vec3& out) const {
    if (i < 0 || (size_t)i >= props_.size()) return false;
    out = phys::MetersToInches(props_[(size_t)i].body->GetPosition());
    return true;
  }
  // UTIL_Remove of a prop: the body leaves the simulation, the later props'
  // indexes (their bodies' user data) shift down by one; returns how the
  // caller's stored indexes must move (the removed index)
  void RemoveProp(rhi::IRenderer* rend, int i) {
    if (i < 0 || (size_t)i >= props_.size() || !env_) return;
    if (held_ == i) Release();
    Prop& p = props_[(size_t)i];
    for (Part& part : p.parts)
      if (rend && part.mesh) rend->DestroyMesh(part.mesh);
    env_->DestroyObject(p.body);
    props_.erase(props_.begin() + i);
    for (size_t j = (size_t)i; j < props_.size(); j++) props_[j].body->SetUserData(reinterpret_cast<void*>(j + 1));
    if (held_ > i) held_--;
  }

  int ShootRing(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& mdl, const Vec3& eye,
                int n, float speed, float pitchDeg) {
    int made = 0;
    const float pr = pitchDeg * 3.14159265f / 180.f;
    for (int k = 0; k < n; k++) {
      const float a = 6.2831853f * (float)k / (float)n;
      const Vec3 dir(std::cos(a) * std::cos(pr), std::sin(a) * std::cos(pr), -std::sin(pr));
      if (!AddProp(rend, fs, mdl, eye + dir * 48.f, Vec3(0.f, a * 57.29578f, 0.f))) continue;
      Prop& p = props_.back();
      p.body->SetLinearVelocity(dir * (speed * phys::kMetersPerInch));
      p.body->Wake();
      made++;
    }
    return made;
  }

  // the impact sounds of the steps taken (PhysCollisionSound + PlayImpactSounds)
  void PlayImpacts(const SoundFn& play) {
    if (!env_) return;
    std::vector<phys::ImpactEvent> ev;
    env_->TakeImpacts(ev);
    for (const phys::ImpactEvent& e : ev) {
      if (e.a == player_ || e.b == player_) continue;  // the player walking into a prop is no clank
      const float speed = e.speed / phys::kMetersPerInch;  // in/s
      if (speed < 70.f) continue;
      for (int side = 0; side < 2; side++) {
        phys::IPhysicsObject* self = side == 0 ? e.a : e.b;
        phys::IPhysicsObject* other = side == 0 ? e.b : e.a;
        Prop* p = PropOf(self);
        if (!p) continue;
        if (held_ >= 0 && p == &props_[(size_t)held_]) continue;  // a carried prop is silent
        if (time_ - p->lastImpact < 0.05f) continue;
        p->lastImpact = time_;
        const float volume = std::min(1.f, speed * speed / (320.f * 320.f));
        const phys::SurfaceData& s = surfaces_->GetSurfaceData(p->surface);
        const phys::SurfaceData& hit = surfaces_->GetSurfaceData(other ? other->GetSurfaceIndex() : 0);
        std::string name = s.impactHard;
        if (!s.impactSoft.empty() &&
            (hit.hardnessFactor < s.hardThreshold ||
             (s.hardVelocityThreshold > 0.f && s.hardVelocityThreshold > speed)))
          name = s.impactSoft;
        if (!name.empty()) play(name, phys::MetersToInches(e.point), volume);
      }
    }
  }

  // the props' world-space vertices for this frame (after BeginFrame: the
  // Vulkan dynamic geometry lives in the frame's arena)
  void Upload(rhi::IRenderer* rend, const XWorld& world) {
    UploadRagdolls(rend, world);
    // Build 0023: the CPU transform and relight of the moved props run on the
    // pool (each prop writes only its own part buffers, and Box3D reads are
    // shared); the renderer's dynamic updates stay on this thread, in order.
    const size_t n = props_.size();
    std::vector<uint8_t> move(n, 0);  // 1: relight + transform, 2: transform only
    for (size_t i = 0; i < n; i++) {
      Prop& p = props_[i];
      if (!p.body) continue;
      if (!p.body->IsAsleep() || !p.lit) {
        move[i] = 1;
      } else {
        for (const Part& part : p.parts)
          if (part.world.empty()) {
            move[i] = 2;  // its first upload: the vertices do not exist yet
            break;
          }
      }
    }
    xs::threads::ParallelFor(n, [&](size_t i) {
      if (!move[i]) return;
      Prop& p = props_[i];
      if (move[i] == 1) Relight(p, world);
      for (size_t k = 0; k < p.parts.size() && k < p.model->pieces.size(); k++)
        Transform(p, p.model->pieces[k], p.parts[k]);
    });
    for (size_t i = 0; i < n; i++) {
      if (!move[i]) continue;
      Prop& p = props_[i];
      for (size_t k = 0; k < p.parts.size() && k < p.model->pieces.size(); k++) {
        const Model::Piece& piece = p.model->pieces[k];
        Part& part = p.parts[k];
        rend->UpdateDynamicMesh(part.mesh, part.world.data(), part.world.size() * sizeof(float), piece.idx.data(),
                                piece.idx.size());
      }
    }
  }

  // r_shadowrendertotexture 1: the render-to-texture shadows of the props
  // and ragdolls (rtt_shadows.hpp), r_shadowmaxrendered of them
  void DrawRttShadows(rhi::IRenderer* rend, const Mat4& vp, const Vec3& eye, int maxRendered) {
    rtt_.SetControl(shadowDir_, shadowDist_, shadowColour_);
    std::vector<RttShadows::Caster> casters;
    for (const Prop& p : props_) {
      if (!p.body) continue;
      RttShadows::Caster c;
      c.id = p.body;
      for (size_t i = 0; i < p.parts.size() && i < p.model->pieces.size(); i++) {
        const Part& part = p.parts[i];
        const Model::Piece& pc = p.model->pieces[i];
        if (part.world.empty()) continue;
        c.parts.push_back({part.world.data(), part.world.size() / 21, 21, pc.idx.data(), pc.idx.size()});
      }
      if (!c.parts.empty()) casters.push_back(std::move(c));
    }
    for (const Doll& d : dolls_) {
      RttShadows::Caster c;
      c.id = &d;
      for (size_t i = 0; i < d.parts.size() && i < d.model->pieces.size(); i++) {
        const Part& part = d.parts[i];
        const DollModel::Piece& pc = d.model->pieces[i];
        if (part.world.empty()) continue;
        c.parts.push_back({part.world.data(), part.world.size() / 21, 21, pc.idx.data(), pc.idx.size()});
      }
      if (!c.parts.empty()) casters.push_back(std::move(c));
    }
    rtt_.Draw(rend, vp, eye, casters, maxRendered);
  }

  void Draw(rhi::IRenderer* rend, const Mat4& vp, bool blobShadows = false) {
    if (blobShadows) DrawBlobShadows(rend, vp);
    // the parts are world-space meshes: a part whose AABB is outside the view
    // need not reach the renderer at all (the old path submitted every prop
    // part every frame). The bounds are updated in Transform with the same
    // vertices the draw uses, so the culling is exact for that frame.
    const xs::vis::Frustum fr = xs::vis::FrustumFromViewProj(vp);
    for (const Prop& p : props_)
      for (const Part& part : p.parts) {
        if (!part.world.empty() && fr.BoxOutside(part.bbMin, part.bbMax)) continue;
        rend->SetCullBackFaces(part.cull);
        rend->DrawWorldMesh(part.mesh, part.mat, vp);
      }
    for (const Doll& d : dolls_)
      for (const Part& part : d.parts) {
        if (!part.world.empty() && fr.BoxOutside(part.bbMin, part.bbMax)) continue;
        rend->SetCullBackFaces(part.cull);
        rend->DrawWorldMesh(part.mesh, part.mat, vp);
      }
  }

  int Awake() const {
    int n = 0;
    for (const Prop& p : props_)
      if (p.body && !p.body->IsAsleep()) n++;
    for (const Doll& d : dolls_)
      for (const phys::IPhysicsObject* b : d.bodies)
        if (b && !b->IsAsleep()) n++;
    return n;
  }

  // ---- blob shadows: the Source r_shadowrendertotexture 0 path ----
  // The reference (game/client/clientshadowmgr.cpp) keeps, while render-to-
  // texture shadows are off, every client renderable's blobby shadow: the
  // object's basis vectors are projected onto the plane perpendicular to the
  // shadow direction (BuildOrthoShadow), the projected box is bloated 10
  // inches with a 10x10-inch minimum, the cast depth is m_flShadowCastDist
  // (default 50, r_shadowdist; shadow_control's m_flShadowMaxDist overrides)
  // and the plane falls off along the projection. While the reference
  // darkens world polygons through the shadow manager's decals/simpleshadow
  // material (CClientShadowMgr::Init), this approximation draws one dark
  // alpha quad per dynamic prop and ragdoll on the surface the down trace
  // hits first, sized from the model's bounds and faded by how far its foot
  // hovers above that surface.
  void DrawBlobShadows(rhi::IRenderer* rend, const Mat4& vp) {
    if (!trace_) return;
    if (!blobLoaded_) {
      blobLoaded_ = true;
      if (texture_) blobTex_ = texture_("decals/simpleshadow");
      if (!blobTex_) {  // no such texture in the game: the same soft falloff, made
        xs::ImageRgba img;
        constexpr int kSize = 64;
        img.w = img.h = kSize;
        img.pixels.resize((size_t)kSize * kSize * 4);
        for (int y = 0; y < kSize; y++)
          for (int x = 0; x < kSize; x++) {
            const float dx = (x + 0.5f - kSize / 2) / (float)(kSize / 2),
                        dy = (y + 0.5f - kSize / 2) / (float)(kSize / 2);
            const float d = std::sqrt(dx * dx + dy * dy);
            // a disc smoothed into a gaussian-like puddle, zero at the rim
            const float a = std::clamp(1.f - d, 0.f, 1.f);
            uint8_t* p = &img.pixels[((size_t)y * kSize + x) * 4];
            p[0] = p[1] = p[2] = 0;  // black: the quad only darkens
            p[3] = (uint8_t)(a * a * (3.f - 2.f * a) * 255.f);
          }
        img.hasTransparency = true;
        blobTex_ = rend->CreateTexture(img);
        blobOwnedTex_ = true;
      }
    }
    if (!blobTex_) return;
    // the reference constants: the default cast distance (overridden by the
    // map's shadow_control, C_ShadowControl::OnDataChanged -> SetShadowDistance)
    // and the bloat plus the size minimum of BuildOrthoShadow
    const float kCastDist = shadowDist_, kBloat = 10.f, kMinSize = 10.f;
    // decals/simpleshadow's own alpha is the shape; the quad's vertex alpha is
    // the falloff scaled by the shadow_control's colour (this map's is 128,128,128)
    const float kStrength = 0.6f * shadowStrength_;
    std::vector<float> v;
    std::vector<uint32_t> idx;
    auto AddShadow = [&](const Vec3& footTop, float zFoot, const Vec3& xs, const Vec3& ys, float hx, float hy) {
      const Vec3 end = footTop - Vec3(0, 0, kCastDist + (footTop.z - zFoot));
      Vec3 n;
      const float f = trace_(footTop, end, &n);
      if (f >= 1.f) return;  // nothing under the object (a gap or the ground too far): none
      const float groundZ = footTop.z + (end.z - footTop.z) * f;
      const float fade = std::clamp(1.f - (zFoot - groundZ) / kCastDist, 0.f, 1.f);
      if (fade <= 0.f) return;
      const float nl = n.Length();
      if (nl < 1e-6f) return;
      n = n * (1.f / nl);
      // hold the quad a hair off the surface (the decal epsilon)
      const Vec3 at = Vec3(footTop.x, footTop.y, groundZ) + n * 0.6f;
      const Vec3 axis = n;  // the foot's plane bases: the object's axes, projected
      Vec3 u = xs, w = ys;
      for (Vec3* p : {&u, &w}) {
        *p = *p - axis * (*p).Dot(axis);
        const float l = (*p).Length();
        if (l < 1e-5f) return;
        *p = *p * (1.f / l);
      }
      hx = std::max(hx * 0.5f + kBloat * 0.5f, kMinSize * 0.5f);  // the bloat, the min
      hy = std::max(hy * 0.5f + kBloat * 0.5f, kMinSize * 0.5f);
      const Vec3 q[4] = {at - u * hx - w * hy, at + u * hx - w * hy, at + u * hx + w * hy, at - u * hx + w * hy};
      const float uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
      Quad(v, idx, q, uv, Vec3(0.f, 0.f, 0.f), kStrength * fade);
    };
    for (const Prop& p : props_) {
      if (!p.body) continue;
      const Vec3 pos = phys::MetersToInches(p.body->GetPosition());
      const Vec3 mn = p.model->studio.mins, mx = p.model->studio.maxs;
      float rot[3][3];
      Rows(p.body->GetRotation(), rot);
      // the trace starts above the rotated bbox' highest corner; the fade is
      // measured from the lowest one (the foot)
      const Vec3 xs(rot[0][0], rot[1][0], rot[2][0]), ys(rot[0][1], rot[1][1], rot[2][1]);
      float zUp = 0.f, zDown = 0.f;
      for (const Vec3& cnr : {mn, mx, Vec3(mn.x, mn.y, mx.z), Vec3(mn.x, mx.y, mn.z), Vec3(mx.x, mn.y, mn.z),
                              Vec3(mx.x, mx.y, mn.z), Vec3(mx.x, mn.y, mx.z), Vec3(mn.x, mx.y, mx.z)}) {
        const float z = cnr.x * xs.z + cnr.y * ys.z + cnr.z * rot[2][2];
        zUp = std::max(zUp, z);
        zDown = std::min(zDown, z);
      }
      const Vec3 top = pos + Vec3(0, 0, zUp + 2.f);
      AddShadow(top, pos.z + zDown, xs, ys, mx.x - mn.x, mx.y - mn.y);
    }
    for (const Doll& d : dolls_) {
      // one shadow under the ragdoll, at its bodies' centroid, the model's size
      Vec3 pos(0.f, 0.f, 0.f);
      int nb = 0;
      for (phys::IPhysicsObject* b : d.bodies)
        if (b) {
          pos = pos + phys::MetersToInches(b->GetPosition());
          nb++;
        }
      if (!nb) continue;
      pos = pos * (1.f / nb);
      const StudioModel& st = d.model->studio;
      const Vec3 top = pos + Vec3(0, 0, (st.maxs.z - st.mins.z) * 0.5f + 2.f);
      Vec3 xs, ys;
      BasisFromNormal(Vec3(0, 0, 1), &xs, &ys);
      AddShadow(top, pos.z - (st.maxs.z - st.mins.z) * 0.5f, xs, ys, st.maxs.x - st.mins.x,
                st.maxs.y - st.mins.y);
    }
    if (idx.empty()) return;
    Mesh(rend, blobMesh_, blobCap_, v, idx);
    rend->DrawMesh(blobMesh_, blobTex_, vp, 1.f, 1.f, 1.f, true);
  }

  // two axes lying in the plane with the given normal (a ragdoll's flat shadow
  // needs no object axes: it always projects straight down)
  static void BasisFromNormal(const Vec3& n0, Vec3* xs, Vec3* ys) {
    const float l = n0.Length();
    const Vec3 n = l < 1e-6f ? Vec3(0, 0, 1) : n0 * (1.f / l);
    // a helper not parallel to n, projected into the plane
    Vec3 t(1.f, 0, 0);
    if (std::fabs(n.x) > 0.9f) t = Vec3(0, 1, 0);
    t = t - n * t.Dot(n);
    const float tl = t.Length();
    if (tl < 1e-6f) {
      *xs = Vec3(1, 0, 0);
      *ys = Vec3(0, 1, 0);
      return;
    }
    t = t * (1.f / tl);
    *xs = t;
    *ys = n.Cross(t);
  }

 private:
  // a model's drawable pieces (per material) and its collision
  struct Model {
    std::string path;
    StudioModel studio;
    std::vector<StudioHull> hulls;
    StudioPhysInfo info;
    struct Piece {
      int material = 0;
      std::vector<float> verts;  // model space: pos 3, uv 2, normal 3
      std::vector<uint32_t> idx;
    };
    std::vector<Piece> pieces;
  };
  struct Part {
    uint32_t mesh = 0, tex = 0;
    bool cull = true;
    xs::rhi::WorldMaterial mat;  // the material's textures (envmap, detail, selfillum): the world shader
    std::vector<float> world;  // the world-layout vertices of this frame (21 floats each)
    Vec3 bbMin, bbMax;         // world AABB of this frame's vertices (frustum culling)
  };
  struct ConstraintRecord {
    ConstraintSnapshot data;
    phys::IPhysicsConstraint* ptr = nullptr;
  };
  struct Prop {
    phys::IPhysicsObject* body = nullptr;
    std::shared_ptr<Model> model;
    std::vector<Part> parts;
    int surface = 0;
    float lastImpact = -1.f;
    float error = 0.f;     // the smoothed lag of the held body, inches
    float holdTime = 0.f;  // seconds since it was taken (it is pulled in first)
    std::string name;  // the entity's targetname (the constraints' attach1/attach2)
    Vec3 spawn;  // inches
    Vec3 last;        // the centre of mass after the previous tick (inches), for GuardTunnels
    Vec3 lastOrigin;  // the body's origin then (metres)
    bool haveLast = false;
    bool lit = false;
    bool noGrab = false;  // a weapon pickup: not a physcannon object
    bool frozen = false;  // the GMod physgun's secondary fire: motion disabled
    Vec3 cube[6];
    bool haveCube = false;
  };

  // a ray against a body's box (body space mins/maxs, inches): the entry distance
  static bool RayBox(const phys::IPhysicsObject* b, const Vec3& mn, const Vec3& mx, const Vec3& eye, const Vec3& dir,
                     float maxDist, float* t) {
    float r[3][3];
    Rows(b->GetRotation(), r);
    const Vec3 o = eye - phys::MetersToInches(b->GetPosition());
    const float lo[3] = {r[0][0] * o.x + r[1][0] * o.y + r[2][0] * o.z, r[0][1] * o.x + r[1][1] * o.y + r[2][1] * o.z,
                         r[0][2] * o.x + r[1][2] * o.y + r[2][2] * o.z};
    const float ld[3] = {r[0][0] * dir.x + r[1][0] * dir.y + r[2][0] * dir.z,
                         r[0][1] * dir.x + r[1][1] * dir.y + r[2][1] * dir.z,
                         r[0][2] * dir.x + r[1][2] * dir.y + r[2][2] * dir.z};
    const float mnv[3] = {mn.x, mn.y, mn.z}, mxv[3] = {mx.x, mx.y, mx.z};
    float t0 = 0.f, t1 = maxDist;
    for (int a = 0; a < 3; a++) {
      if (std::fabs(ld[a]) < 1e-6f) {
        if (lo[a] < mnv[a] || lo[a] > mxv[a]) return false;
      } else {
        float ta = (mnv[a] - lo[a]) / ld[a], tb = (mxv[a] - lo[a]) / ld[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return false;
      }
    }
    *t = t0;
    return true;
  }

  // a 3x4 affine transform (rows: rotation | translation)
  struct Affine3 {
    float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    static Affine3 From(const float* p) {
      Affine3 a;
      for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) a.m[r][c] = p[r * 4 + c];
      return a;
    }
    static Affine3 Mul(const Affine3& a, const Affine3& b) {
      Affine3 o;
      for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 4; c++) {
          o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
        }
        o.m[r][3] += a.m[r][3];
      }
      return o;
    }
    Affine3 Inverse() const {  // rigid: transpose the rotation
      Affine3 o;
      for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) o.m[r][c] = m[c][r];
      for (int r = 0; r < 3; r++) o.m[r][3] = -(o.m[r][0] * m[0][3] + o.m[r][1] * m[1][3] + o.m[r][2] * m[2][3]);
      return o;
    }
  };
  struct DollModel {
    StudioModel studio;
    StudioSkeleton sk;
    StudioRagdoll rag;
    std::vector<int> partBone;   // part -> bone
    std::vector<float> pose;     // the ragdoll pose's bone transforms (model space, 12 per bone)
    std::vector<int> bodyOfBone; // bone -> part with a body (-1)
    std::vector<Vec3> partMins, partMaxs;  // each part's box in its body's space (inches)
    struct Piece {
      int material = 0;
      std::vector<uint32_t> src;  // the model vertex of each piece vertex
      std::vector<float> uv;
      std::vector<uint32_t> idx;
    };
    std::vector<Piece> pieces;
  };
  struct Doll {
    std::shared_ptr<DollModel> model;
    std::vector<phys::IPhysicsObject*> bodies;  // per part
    std::vector<phys::IPhysicsConstraint*> joints;
    std::vector<Part> parts;
    std::vector<Affine3> entity;  // bone transforms at spawn
    Vec3 cube[6];
    bool haveCube = false;
    bool moving = false;  // this frame's skinning is pending
    float idle = 0.f;     // seconds under the sleep threshold (ragdoll settling)
    // per-doll scratch for the parallel skinning (the upload itself stays serial)
    std::vector<float> skin;
    std::vector<Vec3> pos, nrm;
    std::vector<Affine3> bonesScratch;
  };

  static std::shared_ptr<DollModel> LoadDollModel(const source::GameFileSystem& fs, const std::string& path) {
    auto m = std::make_shared<DollModel>();
    std::string err;
    if (!LoadStudioModel(fs, path, m->studio, &err, false, &m->sk) || m->sk.bones.empty()) {
      std::printf("[phys] ragdoll %s: %s\n", path.c_str(), err.c_str());
      return nullptr;
    }
    if (!LoadStudioRagdoll(fs, path, m->rag, &err)) {
      std::printf("[phys] ragdoll %s: %s\n", path.c_str(), err.c_str());
      return nullptr;
    }
    auto lower = [](std::string x) {
      for (char& c : x) c = (char)std::tolower((unsigned char)c);
      return x;
    };
    m->bodyOfBone.assign(m->sk.bones.size(), -1);
    for (size_t i = 0; i < m->rag.parts.size(); i++) {
      int bone = -1;
      for (size_t b = 0; b < m->sk.bones.size() && bone < 0; b++)
        if (lower(m->sk.bones[b].name) == lower(m->rag.parts[i].bone)) bone = (int)b;
      m->partBone.push_back(bone);
      if (bone >= 0) m->bodyOfBone[(size_t)bone] = (int)i;
    }
    for (const StudioRagdoll::Part& part : m->rag.parts) {
      Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
      for (const StudioHull& h : part.hulls)
        for (const Vec3& p : h.points) {
          lo = Vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
          hi = Vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
        }
      if (lo.x > hi.x) lo = hi = Vec3(0.f, 0.f, 0.f);
      m->partMins.push_back(lo);
      m->partMaxs.push_back(hi);
    }
    int seq = m->sk.FindSequence("ragdoll");
    if (seq < 0) seq = 0;
    std::vector<float> skin;
    StudioPose(m->sk, seq, 0.f, skin, &m->pose);
    const StudioModel& s = m->studio;
    for (const StudioMesh& mesh : s.meshes) {
      DollModel::Piece piece;
      piece.material = mesh.material;
      std::vector<int64_t> remap(s.positions.size(), -1);
      for (uint32_t vi : mesh.indices) {
        if (vi >= s.positions.size()) continue;
        if (remap[vi] < 0) {
          remap[vi] = (int64_t)piece.src.size();
          piece.src.push_back(vi);
          piece.uv.push_back(s.uvs[vi * 2]);
          piece.uv.push_back(s.uvs[vi * 2 + 1]);
        }
        piece.idx.push_back((uint32_t)remap[vi]);
      }
      // wound like the BSP faces (as the props: from the bind pose's normals)
      for (size_t t = 0; t + 2 < piece.idx.size(); t += 3) {
        const Vec3 a = s.positions[piece.src[piece.idx[t]]], b = s.positions[piece.src[piece.idx[t + 1]]],
                   c = s.positions[piece.src[piece.idx[t + 2]]];
        const Vec3 n = s.normals[piece.src[piece.idx[t]]] + s.normals[piece.src[piece.idx[t + 1]]] +
                       s.normals[piece.src[piece.idx[t + 2]]];
        if ((b - a).Cross(c - a).Dot(n) > 0.f) std::swap(piece.idx[t + 1], piece.idx[t + 2]);
      }
      if (!piece.idx.empty()) m->pieces.push_back(std::move(piece));
    }
    std::printf("[phys] ragdoll %s: %zu bodies, %zu joints\n", path.c_str(), m->rag.parts.size(), m->rag.joints.size());
    return m;
  }

  // this frame's skinned vertices of every ragdoll (world space, lit by the
  // ambient cube at the root body)
  void UploadRagdolls(rhi::IRenderer* rend, const XWorld& world) {
    // The skinning/lighting of every moved doll is independent and writes only
    // that doll's parts, so it runs on the worker pool; the renderer updates
    // stay on this thread, in order, exactly like PhysProps::Upload.
    for (Doll& d : dolls_) {
      d.moving = !d.haveCube;
      for (phys::IPhysicsObject* b : d.bodies)
        if (b && !b->IsAsleep()) { d.moving = true; break; }
    }
    xs::threads::ParallelFor(dolls_.size(), [&](size_t di) {
      Doll& d = dolls_[di];
      if (!d.moving) return;
      const DollModel& m = *d.model;
      const size_t nb = m.sk.bones.size();
      std::vector<Affine3>& w = d.bonesScratch;
      w.resize(nb);
      for (size_t b = 0; b < nb; b++) {
        const int part = m.bodyOfBone[b];
        phys::IPhysicsObject* body = part >= 0 ? d.bodies[(size_t)part] : nullptr;
        if (body) {
          float r[3][3];
          Rows(body->GetRotation(), r);
          const Vec3 o = phys::MetersToInches(body->GetPosition());
          for (int a = 0; a < 3; a++)
            for (int c = 0; c < 3; c++) w[b].m[a][c] = r[a][c];
          w[b].m[0][3] = o.x; w[b].m[1][3] = o.y; w[b].m[2][3] = o.z;
          continue;
        }
        const int parent = m.sk.bones[b].parent;
        if (parent >= 0 && (size_t)parent < b) {
          // the pose's offset from the parent, carried by the parent's transform now
          const Affine3 local = Affine3::Mul(Affine3::From(&m.pose[(size_t)parent * 12]).Inverse(), Affine3::From(&m.pose[b * 12]));
          w[b] = Affine3::Mul(w[(size_t)parent], local);
        } else {
          w[b] = d.entity[b];
        }
      }
      d.skin.assign(nb * 12, 0.f);
      for (size_t b = 0; b < nb; b++) {
        Affine3 toBone;
        for (int r = 0; r < 3; r++)
          for (int c = 0; c < 4; c++) toBone.m[r][c] = m.sk.bones[b].poseToBone[r][c];
        const Affine3 sm = Affine3::Mul(w[b], toBone);
        for (int r = 0; r < 3; r++)
          for (int c = 0; c < 4; c++) d.skin[b * 12 + (size_t)r * 4 + (size_t)c] = sm.m[r][c];
      }
      StudioSkin(m.sk, d.skin, d.pos, d.nrm);
      // the light at the root body
      phys::IPhysicsObject* root = nullptr;
      for (phys::IPhysicsObject* b : d.bodies) if (b) { root = b; break; }
      if (root && (!root->IsAsleep() || !d.haveCube))
        d.haveCube = AmbientCubeAt(world, phys::MetersToInches(root->GetPosition()) + Vec3(0, 0, 8.f), d.cube);
      auto toColour = [](float v) { return std::min(std::pow(std::max(v, 0.f), 1.f / 2.2f), 2.f); };
      for (size_t i = 0; i < d.parts.size() && i < m.pieces.size(); i++) {
        const DollModel::Piece& piece = m.pieces[i];
        Part& part = d.parts[i];
        part.world.resize(piece.src.size() * 21);
        part.bbMin = Vec3(1e30f, 1e30f, 1e30f);
        part.bbMax = Vec3(-1e30f, -1e30f, -1e30f);
        for (size_t k = 0; k < piece.src.size(); k++) {
          const uint32_t vi = piece.src[k];
          const Vec3 p = vi < d.pos.size() ? d.pos[vi] : Vec3();
          const Vec3 n = vi < d.nrm.size() ? d.nrm[vi] : Vec3(0, 0, 1);
          Vec3 col(0.6f, 0.6f, 0.6f);
          if (d.haveCube) {
            const Vec3 L = AmbientLight(d.cube, n);
            col = Vec3(toColour(L.x), toColour(L.y), toColour(L.z));
          }
          part.bbMin.x = std::min(part.bbMin.x, p.x);
          part.bbMin.y = std::min(part.bbMin.y, p.y);
          part.bbMin.z = std::min(part.bbMin.z, p.z);
          part.bbMax.x = std::max(part.bbMax.x, p.x);
          part.bbMax.y = std::max(part.bbMax.y, p.y);
          part.bbMax.z = std::max(part.bbMax.z, p.z);
          float* v = &part.world[k * 21];
          v[0] = p.x; v[1] = p.y; v[2] = p.z;
          v[3] = piece.uv[k * 2]; v[4] = piece.uv[k * 2 + 1];
          v[5] = col.x; v[6] = col.y; v[7] = col.z;
          v[8] = 0.f; v[9] = 0.f;
          v[10] = n.x; v[11] = n.y; v[12] = n.z;
          for (int q = 13; q < 21; q++) v[q] = 0.f;
        }
      }
    });
    for (Doll& d : dolls_) {
      if (!d.moving) continue;
      const DollModel& m = *d.model;
      for (size_t i = 0; i < d.parts.size() && i < m.pieces.size(); i++) {
        Part& part = d.parts[i];
        if (part.world.empty()) continue;
        rend->UpdateDynamicMesh(part.mesh, part.world.data(), part.world.size() * sizeof(float),
                                m.pieces[i].idx.data(), m.pieces[i].idx.size());
      }
    }
  }

  static std::shared_ptr<Model> LoadModel(const source::GameFileSystem& fs, const std::string& path) {
    auto m = std::make_shared<Model>();
    m->path = path;
    std::string err;
    if (!LoadStudioModel(fs, path, m->studio, &err)) {
      std::printf("[phys] %s: %s\n", path.c_str(), err.c_str());
      return nullptr;
    }
    if (!LoadStudioPhysics(fs, path, m->hulls, m->info, &err) || m->hulls.empty()) {
      std::printf("[phys] %s: %s\n", path.c_str(), err.c_str());
      return nullptr;
    }
    const StudioModel& s = m->studio;
    for (const StudioMesh& mesh : s.meshes) {
      Model::Piece piece;
      piece.material = mesh.material;
      std::vector<int64_t> remap(s.positions.size(), -1);
      for (uint32_t vi : mesh.indices) {
        if (vi >= s.positions.size()) continue;
        if (remap[vi] < 0) {
          remap[vi] = (int64_t)(piece.verts.size() / 8);
          const Vec3& p = s.positions[vi];
          const Vec3& n = s.normals[vi];
          const float v[8] = {p.x, p.y, p.z, s.uvs[vi * 2], s.uvs[vi * 2 + 1], n.x, n.y, n.z};
          piece.verts.insert(piece.verts.end(), v, v + 8);
        }
        piece.idx.push_back((uint32_t)remap[vi]);
      }
      // wound like the BSP faces (clockwise from the front), as the static props
      for (size_t t = 0; t + 2 < piece.idx.size(); t += 3) {
        auto P = [&](uint32_t i) { return Vec3(piece.verts[i * 8], piece.verts[i * 8 + 1], piece.verts[i * 8 + 2]); };
        auto N = [&](uint32_t i) { return Vec3(piece.verts[i * 8 + 5], piece.verts[i * 8 + 6], piece.verts[i * 8 + 7]); };
        const Vec3 a = P(piece.idx[t]), b = P(piece.idx[t + 1]), c = P(piece.idx[t + 2]);
        const Vec3 n = N(piece.idx[t]) + N(piece.idx[t + 1]) + N(piece.idx[t + 2]);
        if ((b - a).Cross(c - a).Dot(n) > 0.f) std::swap(piece.idx[t + 1], piece.idx[t + 2]);
      }
      if (!piece.idx.empty()) m->pieces.push_back(std::move(piece));
    }
    return m->pieces.empty() ? nullptr : m;
  }

  Prop* PropOf(phys::IPhysicsObject* o) {
    if (!o) return nullptr;
    const size_t i = reinterpret_cast<size_t>(o->GetUserData());
    return i >= 1 && i <= props_.size() ? &props_[i - 1] : nullptr;
  }

  // the plain-layout quads (the blob shadows): pos3 uv2 rgba, one per vertex
  static void Quad(std::vector<float>& v, std::vector<uint32_t>& idx, const Vec3 c[4], const float uv[4][2],
                   const Vec3& col, float alpha) {
    const uint32_t base = (uint32_t)(v.size() / 9);
    for (int i = 0; i < 4; i++) {
      const float vert[9] = {c[i].x, c[i].y, c[i].z, uv[i][0], uv[i][1], col.x, col.y, col.z, alpha};
      v.insert(v.end(), vert, vert + 9);
    }
    const uint32_t q[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    idx.insert(idx.end(), q, q + 6);
  }

  // a dynamic mesh big enough for the frame's geometry (the data is re-sent each frame)
  static void Mesh(rhi::IRenderer* rend, uint32_t& mesh, size_t& cap, const std::vector<float>& v,
                   const std::vector<uint32_t>& idx) {
    if (!mesh || idx.size() > cap) {
      if (mesh) rend->DestroyMesh(mesh);
      cap = std::max<size_t>(idx.size() * 2, 600);
      mesh = rend->CreateDynamicMesh(cap / 6 * 4 * 9 * sizeof(float), cap);
    }
    rend->UpdateDynamicMesh(mesh, v.data(), v.size() * sizeof(float), idx.data(), idx.size());
  }

  // the body's rotation as rows of a 3x3 matrix
  static void Rows(const phys::PhysQuat& q, float r[3][3]) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    r[0][0] = 1 - 2 * (y * y + z * z); r[0][1] = 2 * (x * y - z * w);     r[0][2] = 2 * (x * z + y * w);
    r[1][0] = 2 * (x * y + z * w);     r[1][1] = 1 - 2 * (x * x + z * z); r[1][2] = 2 * (y * z - x * w);
    r[2][0] = 2 * (x * z - y * w);     r[2][1] = 2 * (y * z + x * w);     r[2][2] = 1 - 2 * (x * x + y * y);
  }

  static phys::PhysQuat QuatFromMatrix(const float m[3][3]) {
    phys::PhysQuat q;
    const float tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.f) {
      const float s = std::sqrt(tr + 1.f) * 2.f;
      q.w = 0.25f * s;
      q.x = (m[2][1] - m[1][2]) / s;
      q.y = (m[0][2] - m[2][0]) / s;
      q.z = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
      const float s = std::sqrt(1.f + m[0][0] - m[1][1] - m[2][2]) * 2.f;
      q.w = (m[2][1] - m[1][2]) / s;
      q.x = 0.25f * s;
      q.y = (m[0][1] + m[1][0]) / s;
      q.z = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
      const float s = std::sqrt(1.f + m[1][1] - m[0][0] - m[2][2]) * 2.f;
      q.w = (m[0][2] - m[2][0]) / s;
      q.x = (m[0][1] + m[1][0]) / s;
      q.y = 0.25f * s;
      q.z = (m[1][2] + m[2][1]) / s;
    } else {
      const float s = std::sqrt(1.f + m[2][2] - m[0][0] - m[1][1]) * 2.f;
      q.w = (m[1][0] - m[0][1]) / s;
      q.x = (m[0][2] + m[2][0]) / s;
      q.y = (m[1][2] + m[2][1]) / s;
      q.z = 0.25f * s;
    }
    return q;
  }

  void Relight(Prop& p, const XWorld& world) {
    float r[3][3];
    Rows(p.body->GetRotation(), r);
    const Vec3 o = phys::MetersToInches(p.body->GetPosition());
    const Vec3& ip = p.model->studio.illumPosition;
    const Vec3 at(r[0][0] * ip.x + r[0][1] * ip.y + r[0][2] * ip.z + o.x,
                  r[1][0] * ip.x + r[1][1] * ip.y + r[1][2] * ip.z + o.y,
                  r[2][0] * ip.x + r[2][1] * ip.y + r[2][2] * ip.z + o.z);
    p.haveCube = AmbientCubeAt(world, at, p.cube);
    p.lit = true;
  }

  void Transform(const Prop& p, const Model::Piece& piece, Part& part) const {
    float r[3][3];
    Rows(p.body->GetRotation(), r);
    const Vec3 o = phys::MetersToInches(p.body->GetPosition());
    // linear light to the shown colour: gamma 2.2, up to twice full (as the static props)
    auto toColour = [](float v) { return std::min(std::pow(std::max(v, 0.f), 1.f / 2.2f), 2.f); };
    const size_t n = piece.verts.size() / 8;
    part.world.resize(n * 21);
    part.bbMin = Vec3(1e30f, 1e30f, 1e30f);
    part.bbMax = Vec3(-1e30f, -1e30f, -1e30f);
    for (size_t i = 0; i < n; i++) {
      const float* v = &piece.verts[i * 8];
      const Vec3 wp(r[0][0] * v[0] + r[0][1] * v[1] + r[0][2] * v[2] + o.x,
                    r[1][0] * v[0] + r[1][1] * v[1] + r[1][2] * v[2] + o.y,
                    r[2][0] * v[0] + r[2][1] * v[1] + r[2][2] * v[2] + o.z);
      const Vec3 wn(r[0][0] * v[5] + r[0][1] * v[6] + r[0][2] * v[7], r[1][0] * v[5] + r[1][1] * v[6] + r[1][2] * v[7],
                    r[2][0] * v[5] + r[2][1] * v[6] + r[2][2] * v[7]);
      Vec3 col(0.6f, 0.6f, 0.6f);
      if (p.haveCube) {
        const Vec3 L = AmbientLight(p.cube, wn);
        col = Vec3(toColour(L.x), toColour(L.y), toColour(L.z));
      }
      part.bbMin.x = std::min(part.bbMin.x, wp.x);
      part.bbMin.y = std::min(part.bbMin.y, wp.y);
      part.bbMin.z = std::min(part.bbMin.z, wp.z);
      part.bbMax.x = std::max(part.bbMax.x, wp.x);
      part.bbMax.y = std::max(part.bbMax.y, wp.y);
      part.bbMax.z = std::max(part.bbMax.z, wp.z);
      float* w = &part.world[i * 21];
      w[0] = wp.x; w[1] = wp.y; w[2] = wp.z;
      w[3] = v[3]; w[4] = v[4];
      w[5] = col.x; w[6] = col.y; w[7] = col.z;
      w[8] = 0.f; w[9] = 0.f;
      // the normal (the tangent basis stays zero: props take no normal maps)
      w[10] = wn.x; w[11] = wn.y; w[12] = wn.z;
      for (int k = 13; k < 21; k++) w[k] = 0.f;
    }
  }

  phys::IPhysicsEnvironment* env_ = nullptr;
  phys::IPhysicsSurfaceProps* surfaces_ = nullptr;
  phys::IPhysicsObject* player_ = nullptr;
  phys::IPhysicsShadowController* playerShadow_ = nullptr;
  std::map<std::string, std::shared_ptr<Model>> models_;  // loaded models by path (kept across maps)
  TextureFn texture_;
  NoCullFn noCull_;
  // the blob shadows (the r_shadowrendertotexture 0 path): one mesh for the
  // frame, the texture decals/simpleshadow or a made-up radial falloff
  bool blobLoaded_ = false;
  uint32_t blobTex_ = 0;
  bool blobOwnedTex_ = false;
  uint32_t blobMesh_ = 0;
  size_t blobCap_ = 0;
  // shadow_control of the map (C_ShadowControl -> SetShadowColor/Distance):
  // the cast distance and the shadow's colour as an overall strength
  float shadowDist_ = 50.f;
  float shadowStrength_ = 1.f;
  // the RTT path's shadow_control: CClientShadowMgr::Init's direction
  // (0.1, 0.1, -1) and C_ShadowControl's colour 64 64 64 until the map says
  Vec3 shadowDir_ = Vec3(0.1f, 0.1f, -1.f);
  Vec3 shadowColour_ = Vec3(64.f, 64.f, 64.f);
  RttShadows rtt_;
  int defaultSurf_ = 0;
  xs::XWorld dyn_;  // the dynamic props as brushes (see BuildDynamic)
  std::vector<Prop> props_;
  std::vector<Doll> dolls_;
  std::vector<ConstraintRecord> constraintStates_;
  std::map<std::string, std::shared_ptr<DollModel>> dollModels_;
  float accum_ = 0.f, time_ = 0.f;
  int held_ = -1;
  float holdDistanceBias_ = 0.f;  // physgun mouse wheel: inches along the view
  int tunnels_ = 0;  // bodies GuardTunnels put back
  phys::PhysQuat relRot_;   // the held object's rotation in the player's yaw frame
  // CGrabController's state: its shadow, the error clock, the saved mass and damping
  phys::ShadowControlParams shadow_;
  Vec3 shadowTargetInches_;
  float timeToArrive_ = 0.f, grabErrorTime_ = 0.f, grabError_ = 0.f, contactAmount_ = 0.f;
  float savedMass_ = 0.f, savedRotDamping_ = 0.f;
  TraceFn trace_;
};

#else  // no Box3D in this build: no physics props

class PhysProps {
 public:
  using TextureFn = std::function<uint32_t(const std::string&)>;
  using NoCullFn = std::function<bool(const std::string&)>;
  using SoundFn = std::function<void(const std::string&, const Vec3&, float)>;
  void Clear(rhi::IRenderer*) {}
  bool AddProp(rhi::IRenderer*, const source::GameFileSystem&, const std::string&, const Vec3&, const Vec3&, int = 0,
               int = 0, float = 0.f) { return false; }
  const xs::XWorld& DynamicWorld() const { static const xs::XWorld empty; return empty; }
  void BuildDynamic(const Vec3&, float) {}
  void Release() {}
  void DrawRttShadows(rhi::IRenderer*, const Mat4&, const Vec3&, int) {}
  bool Build(rhi::IRenderer*, const source::GameFileSystem&, const XWorld&, const std::vector<Entity>&, const TextureFn&,
             const NoCullFn&) { return false; }
  size_t Count() const { return 0; }
  int AddNamedProp(rhi::IRenderer*, const source::GameFileSystem&, const std::string&, const Vec3&, const Vec3&,
                   const std::string&, int = 0, int = 0, float = 0.f) {
    return -1;
  }
  void SetPropVelocity(int, const void*, const Vec3&) {}
  void SetPropPosition(int, const void*, const Vec3&) {}
  void Step(float, float, bool, const Vec3&, float, const Vec3& = Vec3(), const Vec3& = Vec3(), float = 0.f) {}
  void PlayerPush(const Vec3&, float, const Vec3&, float) {}
  bool Pull(const Vec3&, const Vec3&, float) { return false; }
  using TraceFn = std::function<float(const Vec3&, const Vec3&, Vec3*)>;
  void SetTrace(TraceFn) {}
  int Tunnels() const { return 0; }
  void SetWorldMaterial(std::function<xs::rhi::WorldMaterial(const std::string&, const Vec3&)>) {}
  bool AddRagdoll(rhi::IRenderer*, const source::GameFileSystem&, std::string, const Vec3&, const Vec3&, int = 0,
                  bool = false) { return false; }
  bool RayHitRagdoll(const Vec3&, const Vec3&, float, float*, int*, int*) const { return false; }
  void PushRagdoll(int, int, const Vec3&, float, const Vec3&) {}
  int Throw(rhi::IRenderer*, const source::GameFileSystem&, const std::string&, const Vec3&, const Vec3&, const Vec3&,
            const Vec3&) { return -1; }
  bool PropPosition(int, Vec3&) const { return false; }
  const void* PropId(int) const { return nullptr; }
  void RemoveProp(rhi::IRenderer*, int) {}
  void RemoveRagdolls(rhi::IRenderer*) {}
  void RemoveRagdoll(rhi::IRenderer*, int) {}
  int ShootRing(rhi::IRenderer*, const source::GameFileSystem&, const std::string&, const Vec3&, int, float, float) {
    return 0;
  }
  bool Pickup(const Vec3&, const Vec3&, float, float = 35.f, float = 80.f, float = 128.f) { return false; }
  int RayHit(const Vec3&, const Vec3&, float, float* = nullptr, bool = true) const { return -1; }
  void Launch(const Vec3&) {}
  bool Punt(const Vec3&, const Vec3&, float) { return false; }
  void Push(int, const Vec3&, float, const Vec3&) {}
  void Explode(const Vec3&, float, float) {}
  std::string SurfaceName(int) const { return "default"; }
  void Drop() {}
  bool Holding() const { return false; }
  void Throw(const Vec3&) {}
  void PlayImpacts(const SoundFn&) {}
  void Upload(rhi::IRenderer*, const XWorld&) {}
  void Draw(rhi::IRenderer*, const Mat4&, bool = false) {}
  int Awake() const { return 0; }
};

#endif

}  // namespace xs::demo
