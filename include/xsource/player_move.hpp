// xsource: walking player movement, the model of the Source engine's game
// movement. Verified against the public Source SDK's game/shared/
// gamemovement.cpp for constants and the order of computations; the code is
// written from scratch (the SDK's license does not allow copying it).
//
// The model: jmp/duck buttons are outside; friction with a stop speed;
// ground and air acceleration (air control is capped); jump velocity
// sqrt(2 * gravity * height); a move either slides along up to four planes or
// climbs over a small step; after a ground move the player is swept back down
// to the surfaces (StayOnGround), so stair cases are walkable.
// The trace function owns the world: any engine that traces a box can drive
// it. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

#include "xsource/collision.hpp"
#include "xsource/math.hpp"

namespace xs::movement {

struct Params {
  float gravity = 600.f;          // sv_gravity (Half-Life 2: 600)
  float friction = 4.f;           // sv_friction * surfaceFriction
  float stopSpeed = 100.f;        // sv_stopspeed
  float maxSpeed = 320.f;         // sv_maxspeed
  float accelerate = 10.f;        // sv_accelerate (Half-Life 2 branch)
  float airAccelerate = 10.f;     // sv_airaccelerate
  float airWishCap = 30.f;        // the air control cap
  float stepHeight = 18.f;
  // the jump's upward speed; 0: sqrt(2 * gravity * GAMEMOVEMENT_JUMP_HEIGHT 21),
  // 160 at the HL2 gravity of 600 (CGameMovement::CheckJumpButton)
  float jumpSpeed = 0.f;
  float groundNormalMin = 0.7f;   // steepest walkable slope (normal.z)
  float surfaceFriction = 1.f;    // the surface the player stands on
  float jumpFactor = 1.f;         // the surface's surfaceprop "jumpfactor"
};

struct State {
  Vec3 origin;
  Vec3 velocity;
  bool onGround = false;
  bool jumped = false;     // the last Step started a jump
  float landSpeed = 0.f;   // the fall speed of the last landing (m_flFallVelocity), 0 none
};

// traces the player's point (origin) from a to b
using TraceFn = std::function<collision::TraceResult(const Vec3& a, const Vec3& b)>;

inline void ClipVelocity(Vec3& v, const Vec3& n, float overbounce = 1.f) {
  const float backoff = v.Dot(n) * overbounce;
  v = v - n * backoff;
}

// TryPlayerMove (CGameMovement::TryPlayerMove, сверено, код свой): up to
// four bumps; each hit adds its plane. One plane on the ground: the velocity
// is clipped by it. Otherwise the original velocity is clipped by each plane
// in turn until one result does not run back into any other plane; with none,
// two planes give the crease (their cross product), more stop the move. A
// result against the velocity the move started with stops dead (no jitter in
// corners). The end of a partial move is checked with a point trace: a swept
// box can slip into a seam its end cannot leave, so such a move is refused
// (the SDK's "Player will become stuck" case) instead of trapping the player.
// Returns true when a plane stopped the move.
inline bool TryPlayerMove(State& s, float dt, const TraceFn& trace) {
  bool blocked = false;
  float timeLeft = dt;
  Vec3 planes[5];
  int numPlanes = 0;
  const Vec3 primal = s.velocity;
  Vec3 original = s.velocity;
  for (int bump = 0; bump < 4; bump++) {
    if (s.velocity.Length() < 1e-4f) break;
    const Vec3 end = s.origin + s.velocity * timeLeft;
    const collision::TraceResult t = trace(s.origin, end);
    if (t.startSolid) {
      // the sweep starts "inside" while the point is free: touching a plane
      // exactly; step off along the move's reverse a hair and try again once
      if (bump == 0 && !trace(s.origin, s.origin).startSolid) {
        const Vec3 back = s.origin - s.velocity * (0.03125f / std::max(1e-3f, s.velocity.Length()));
        if (!trace(back, back).startSolid) {
          s.origin = back;
          continue;
        }
      }
      // trapped in a solid: the velocity goes, Unstick works on it next tick
      s.velocity = Vec3(0.f, 0.f, 0.f);
      return true;
    }
    if (!t.hit || t.fraction >= 1.f) {
      s.origin = end;
      break;
    }
    if (t.fraction > 0.f) {
      // the SDK's trace stops DIST_EPSILON short of the plane; ours stops on
      // it, so the end is backed off the plane (a box resting exactly on a
      // wall reads as "starting inside" on the next sweep and could never
      // move again). An end that is inside anyway is refused.
      Vec3 end2 = t.endPos + t.planeNormal * 0.03125f;
      if (trace(end2, end2).startSolid) end2 = t.endPos;
      if (trace(end2, end2).startSolid) {
        s.velocity = Vec3(0.f, 0.f, 0.f);
        return true;
      }
      s.origin = end2;
      original = s.velocity;
      numPlanes = 0;
    }
    blocked = true;
    timeLeft -= timeLeft * t.fraction;
    if (numPlanes >= 5) {
      s.velocity = Vec3(0.f, 0.f, 0.f);
      break;
    }
    planes[numPlanes++] = t.planeNormal;
    if (numPlanes == 1 && s.onGround && t.planeNormal.z > 0.7f) {
      Vec3 v = original;
      ClipVelocity(v, planes[0]);
      s.velocity = original = v;
    } else {
      int i = 0;
      for (; i < numPlanes; i++) {
        Vec3 v = original;
        ClipVelocity(v, planes[i]);
        int j = 0;
        for (; j < numPlanes; j++)
          if (j != i && v.Dot(planes[j]) < 0.f) break;
        if (j == numPlanes) {
          s.velocity = v;
          break;
        }
      }
      if (i == numPlanes) {
        if (numPlanes != 2) {
          s.velocity = Vec3(0.f, 0.f, 0.f);
          break;
        }
        Vec3 dir = planes[0].Cross(planes[1]);
        const float l = dir.Length();
        if (l < 1e-6f) { s.velocity = Vec3(0.f, 0.f, 0.f); break; }
        dir = dir * (1.f / l);
        s.velocity = dir * dir.Dot(s.velocity);
      }
      if (s.velocity.Dot(primal) <= 0.f) {
        s.velocity = Vec3(0.f, 0.f, 0.f);
        break;
      }
    }
  }
  return blocked;
}

// CheckStuck without the upward climbing of the SDK: the player stuck inside
// geometry is nudged up first, then sideways, until a free point is found.
inline bool Unstick(State& s, const TraceFn& trace) {
  if (!trace(s.origin, s.origin).startSolid) return false;
  // never downwards: under a floor lies the void, and a displacement's
  // underside does not report a start inside, so a nudge down could drop the
  // player out of the map
  static const Vec3 kDirs[] = {
      {0, 0, 1},  {1, 0, 0},  {-1, 0, 0}, {0, 1, 0},  {0, -1, 0},
      {1, 1, 0},  {1, -1, 0}, {-1, 1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1},
      {0, 1, 1},  {0, -1, 1}};
  for (float r = 2.f; r <= 96.f; r *= 1.5f) {
    for (const Vec3& d : kDirs) {
      const Vec3 n = d * (1.f / std::sqrt(d.Dot(d)));
      const Vec3 candidate = s.origin + n * r;
      if (!trace(candidate, candidate).startSolid) {
        s.origin = candidate;
        return true;
      }
    }
  }
  return false;
}

// Friction(): bleeds speed off on the ground. Below the stop speed the
// threshold is not scaled down, so the player comes to a full stop.
inline void Friction(State& s, float dt, const Params& p) {
  const float speed = s.velocity.Length();
  if (speed < 0.1f) return;
  const float control = speed < p.stopSpeed ? p.stopSpeed : speed;
  const float drop = control * p.friction * p.surfaceFriction * dt;
  const float newspeed = std::max(speed - drop, 0.f) / speed;
  s.velocity = s.velocity * newspeed;
}

// Accelerate(): velocity is driven towards the wish direction by the part of
// the wish speed it does not have yet.
inline void Accelerate(State& s, const Vec3& wishDir, float wishSpeed, float accel,
                       float dt, const Params& p) {
  if (wishSpeed <= 0.f) return;
  const float current = s.velocity.Dot(wishDir);
  const float add = wishSpeed - current;
  if (add <= 0.f) return;
  float accelspeed = accel * dt * wishSpeed * p.surfaceFriction;
  if (accelspeed > add) accelspeed = add;
  s.velocity = s.velocity + wishDir * accelspeed;
}

// AirAccelerate(): air control; the speed of the wish direction is capped,
// so the player circling in the air gathers speed gradually.
inline void AirAccelerate(State& s, const Vec3& wishDir, float wishSpeed, float dt,
                          const Params& p) {
  float wishspd = wishSpeed;
  if (wishspd > p.airWishCap) wishspd = p.airWishCap;
  const float current = s.velocity.Dot(wishDir);
  const float add = wishspd - current;
  if (add <= 0.f) return;
  float accelspeed = p.airAccelerate * dt * wishSpeed * p.surfaceFriction;
  if (accelspeed > add) accelspeed = add;
  s.velocity = s.velocity + wishDir * accelspeed;
}

// CategorizePosition(): a short trace down; only walkable slopes are ground.
inline bool IsOnGround(const State& s, const TraceFn& trace, const Params& p) {
  // Source: a player moving up faster than NON_JUMP_VELOCITY (140) is in the air,
  // whatever lies under the feet (otherwise a jump over uneven ground is eaten
  // by the next ground check and the walk move zeroes the vertical speed)
  if (s.velocity.z > 140.f) return false;
  collision::TraceResult t = trace(s.origin, s.origin + Vec3(0.f, 0.f, -2.f));
  return t.hit && t.planeNormal.z >= p.groundNormalMin;
}

// StayOnGround(): after a ground move the player is swept back down to the
// surface under it (so the staircase can be walked down without hopping).
inline void StayOnGround(State& s, const TraceFn& trace, const Params& p) {
  collision::TraceResult down =
      trace(s.origin, s.origin - Vec3(0.f, 0.f, p.stepHeight));
  if (!down.hit || down.startSolid) return;
  if (down.planeNormal.z < p.groundNormalMin) return;
  s.origin = down.endPos + Vec3(0.f, 0.f, 0.03125f);
}

// one movement step of `dt` seconds. wish: horizontal unit direction (zero =
// none) and the wanted speed; jump: a pressed jump button this frame;
// duck: ducked (the play mode handles the hull switch and asks for this).
// The order matches the SDK: jump, friction on ground, WalkMove or AirMove,
// categorize the position, then gravity, and zero the vertical velocity on
// ground again.
inline void Step(State& s, const Vec3& wishDir, float wishSpeed, bool jump, float dt,
                 const Params& p, const TraceFn& trace, bool duck = false) {
  s.jumped = false;
  s.landSpeed = 0.f;
  if (dt <= 0.f) return;
  Unstick(s, trace);

  s.onGround = IsOnGround(s, trace, p);
  if (s.onGround && s.velocity.z < 0.f) s.velocity.z = 0.f;
  // m_flFallVelocity: the downward speed while airborne, taken before the move
  // (the move's clip against the floor zeroes the velocity itself)
  const float preMoveFall = s.onGround ? 0.f : -s.velocity.z;

  // the wish direction and speed, capped to the max speed
  Vec3 dir = wishDir;
  float wishLen = dir.Length();
  float wishspeed = std::min(wishSpeed, p.maxSpeed);
  if (wishLen > 1e-4f) dir = dir * (1.f / wishLen);

  // StartGravity: half the tick's gravity before the move, half after it
  // (FinishGravity), so a jump's arc does not depend on where in the tick it
  // starts
  if (!s.onGround) s.velocity.z -= p.gravity * 0.5f * dt;

  // CheckJumpButton: from the ground only; the jump speed is added to the
  // vertical speed (set while ducking), times the surface's jumpfactor, and
  // the jump finishes its own half of gravity at once
  if (jump && s.onGround && !duck) {
    const float mul = (p.jumpSpeed > 0.f ? p.jumpSpeed : std::sqrt(2.f * p.gravity * 21.f)) * p.jumpFactor;
    s.velocity.z = std::max(s.velocity.z, 0.f) + mul;
    s.velocity.z -= p.gravity * 0.5f * dt;
    s.onGround = false;
    s.jumped = true;
  }

  if (s.onGround) {
    // walk: friction, then accelerate towards the wish, then the move
    s.velocity.z = 0.f;
    Friction(s, dt, p);
    Accelerate(s, dir, wishspeed, p.accelerate, dt, p);

    const Vec3 startOrigin = s.origin;
    const Vec3 startVel = s.velocity;
    const bool wasFullyMoved = !TryPlayerMove(s, dt, trace);
    const float walked = std::hypot(s.origin.x - startOrigin.x, s.origin.y - startOrigin.y);
    // when a wall stopped the move, try it again jumped by the step height
    if (!wasFullyMoved) {
      State up;
      up.origin = startOrigin;
      up.velocity = startVel;
      up.velocity.z = 0.f;
      const collision::TraceResult raise =
          trace(startOrigin, startOrigin + Vec3(0.f, 0.f, p.stepHeight));
      if (!raise.startSolid && raise.fraction > 0.01f) {
        up.origin = startOrigin + Vec3(0.f, 0.f, p.stepHeight * raise.fraction);
        TryPlayerMove(up, dt, trace);
        // how far the raised move got, compared with the flat one
        const float raisedWalked =
            std::hypot(up.origin.x - startOrigin.x, up.origin.y - startOrigin.y);
        if (raisedWalked > walked + 0.03125f) {
          s.origin = up.origin;
          s.velocity = up.velocity;
        }
      }
    }
    // sweep back down to the surface (stairs going down stay walkable)
    StayOnGround(s, trace, p);
  } else {
    // air: accelerate with the cap, then the sliding move
    AirAccelerate(s, dir, wishspeed, dt, p);
    TryPlayerMove(s, dt, trace);
  }

  // categorize again; then the remaining gravity of the tick. A landing keeps
  // the speed it hit the ground with (CheckFalling's fall velocity)
  const bool wasInAir = !s.onGround;
  s.onGround = IsOnGround(s, trace, p);
  if (wasInAir && s.onGround && preMoveFall > 0.f) s.landSpeed = preMoveFall;
  if (!s.onGround) s.velocity.z -= p.gravity * 0.5f * dt;  // FinishGravity
  if (s.onGround && s.velocity.z < 0.f) s.velocity.z = 0.f;
}

}  // namespace xs::movement
