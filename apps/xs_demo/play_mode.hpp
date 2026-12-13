// xs_demo play mode: a walking first-person player with the Source engine's
// hulls and speeds (origin at the feet, hull 32 x 32, eye 64 standing,
// 28 ducked): walking model from player_move.hpp (gamemovement semantics).
// The sizes verified on the SDK: stand hull 72 tall, duck hull 36, the eye is
// lerped between 64 and 28 in TIME_TO_DUCK 0.2 s, ducked ground speed 1/3.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "xsource/collision.hpp"
#include "xsource/player_move.hpp"
#include "xsource/xworld.hpp"

namespace xs::play {

struct SourceUnits {
  static constexpr float kRadius = 16.f;
  static constexpr float kCentreSpan = 40.f;   // 72 - 2 * 16
  static constexpr float kStandHeight = 72.f;
  static constexpr float kDuckHeight = 36.f;
  static constexpr float kEyeHeight = 64.f;
  static constexpr float kEyeDuck = 28.f;
  static constexpr float kTimeToDuck = 0.4f;   // TIME_TO_DUCK (HL2; TF2 uses 0.2)
  static constexpr float kTimeToUnduck = 0.2f; // TIME_TO_UNDUCK
  static constexpr float kGravity = 600.f;     // sv_gravity of Half-Life 2
  static constexpr float kWalk = 190.f;        // hl2_normspeed
  static constexpr float kRun = 320.f;         // hl2_sprintspeed
  static constexpr float kWalkSlow = 150.f;    // hl2_walkspeed (the IN_WALK toggle)
  // HL2 with g_bMovementOptimizations (the default): a fixed 160, about 21 units
  // at the gravity of 600; another sv_gravity changes the height, not the speed
  static constexpr float kJump = 160.f;
  static constexpr float kStep = 18.f;
  // suit power (hl2_player.cpp): SUITPOWER_CHARGE_RATE 12.5 = 100 units in
  // 8 s, the sprint device drains the same, a press needs >= 10 units, the
  // recharge starts after SUITPOWER_BEGIN_RECHARGE_DELAY (0.5 s all-off)
  static constexpr float kSuitRate = 12.5f;
  static constexpr float kSprintGate = 10.f;
  static constexpr float kRechargeDelay = 0.5f;
};

// Puts a spawn or arrival point on the floor. A point inside geometry is lifted out
// of it; then the point drops to the first surface below (so a stored height from
// another map cannot leave the player under the floor or hovering far above it).
// The trace function is the same one the movement uses.
template <class TraceFn>
void SettleOnFloor(xs::Vec3& origin, TraceFn trace) {
  // a start inside geometry goes to the nearest free point first (straight up
  // could climb through a ceiling onto the roof), only then up as a last resort
  if (trace(origin, origin).startSolid) {
    xs::movement::State st;
    st.origin = origin;
    if (xs::movement::Unstick(st, trace)) origin = st.origin;
  }
  for (int i = 0; i < 256 && trace(origin, origin).startSolid; i++) origin.z += 1.f;
  const auto down = trace(origin, origin - xs::Vec3(0.f, 0.f, 512.f));
  if (down.hit && !down.startSolid) origin = down.endPos + xs::Vec3(0.f, 0.f, 0.03125f);
}

// Source walking player: the movement model of player_move.hpp with the box
// traced against the world brushes. Ducking switches the hull with a headroom
// check (no unducking under a low ceiling), lerp the eye height and crop the
// wish speed to a third while ducked on the ground (HandleDuckingSpeedCrop).
class SourcePlayer {
 public:
  // the dynamic props' brushes for this frame's traces (nullptr: none)
  void SetDynamicWorld(const xs::XWorld* dyn) { dynamicWorld_ = dyn; }
  // Source's player shadow keeps dynamic props solid to the movement hull;
  // r_proppush 0 restores the old startSolid-ignoring behaviour for A/B.
  void SetPropSolid(bool v) { propSolid_ = v; }

  bool Init(const xs::XWorld& w, const float feet[3], std::string* err = nullptr) {
    if (w.brushes.empty()) {
      if (err) *err = "map has no brushes to walk on";
      return false;
    }
    world_ = &w;
    state_.origin = Vec3(feet[0], feet[1], feet[2]);
    SettleOnFloor(state_.origin, [this](const Vec3& a, const Vec3& b) { return Trace(a, b); });
    UpdateWaterLevel();
    return true;
  }

  enum class WaterLevel { Dry, Feet, Waist, Eyes };

  WaterLevel GetWaterLevel() const { return waterLevel_; }
  bool InWater() const { return waterLevel_ != WaterLevel::Dry; }

  // wish velocity in map units/s and the IN_SPEED key state; the speed
  // itself (walk / normal / sprint) is decided per tick (HandleSpeedChanges)
  void SetWish(float mapX, float mapY, bool run) {
    const float len = std::sqrt(mapX * mapX + mapY * mapY);
    wish_ = len > 1e-4f ? Vec3(mapX / len, mapY / len, 0.f) : Vec3(0.f, 0.f, 0.f);
    hasWish_ = len > 1e-4f;
    speedHeld_ = run;
  }
  // IN_WALK (+walk), the suit (item_suit), the other devices' drain on the
  // suit power per second (the flashlight), sv_stickysprint
  void SetWalkHeld(bool held) { walkHeld_ = held; }
  void SetSuit(bool on) { suit_ = on; }
  bool HasSuit() const { return suit_; }
  void SetOtherDrain(float perSecond) { otherDrain_ = perSecond; }
  void SetAuxPower(float v) { auxPower_ = std::clamp(v, 0.f, 100.f); }
  // the sound of the last sprint change, read once: 1 HL2Player.SprintStart,
  // 2 HL2Player.SprintNoPower, 0 none
  int TakeSprintSound() {
    const int v = sprintSound_;
    sprintSound_ = 0;
    return v;
  }

  // the view's horizontal forward, the pitch's forward z (sin(pitch), the
  // swim's upward assist) and the forward move of this tick (+forward minus
  // +back, times cl_forwardspeed): the HL2 jump boost reads them
  void SetForwardMove(float viewX, float viewY, float viewZ, float forwardMove) {
    const float l = std::hypot(viewX, viewY);
    viewForward_ = l > 1e-5f ? Vec3(viewX / l, viewY / l, 0.f) : Vec3(0.f, 0.f, 0.f);
    swimForwardZ_ = std::clamp(viewZ, -1.f, 1.f);
    forwardMove_ = forwardMove;
  }
  // the fall speed of the last landing, read once (0 when none since)
  float TakeLandSpeed() {
    const float v = lastLandSpeed_;
    lastLandSpeed_ = 0.f;
    return v;
  }

  // duck button state of this tick
  void SetDuck(bool down) { duckDown_ = down; }

  // sv_gravity override (the demo console exposes it)
  void SetGravity(float g) { params_.gravity = g; }

  // moves the player so its feet are at the given map point (the duck state
  // resets: the stand hull is applied at spawns and level changes)
  void Teleport(const float feet[3]) {
    state_.origin = Vec3(feet[0], feet[1], feet[2]);
    state_.velocity = Vec3(0.f, 0.f, 0.f);
    duckDown_ = ducked_ = duckingUp_ = ducking_ = false;
    duckFraction_ = 0.f;
    duckTime_ = 0.f;
    prevOrigin_ = state_.origin;
    haveTick_ = false;
  }

  void Jump() { jumpEdge_ = true; }

  // a pusher (a door, a lift: MOVETYPE_PUSH) carries the player by d; the
  // drawn position moves with it (no jump in the interpolation)
  void Push(const Vec3& d) {
    state_.origin = state_.origin + d;
    prevOrigin_ = prevOrigin_ + d;
  }

  // SDK-style jump input (IN_JUMP): the movement makes CheckJumpButton from
  // the button state every tick, and its edge (a press, not a hold) jumps:
  //   if (mv->m_nOldButtons & IN_JUMP) return false;    // don't pogo stick
  // a press in the air latches too (oldButtons |= IN_JUMP), so a key held
  // through the landing does not fire on it; only a release and a new press
  // jump again (auto-jumps would need an explicit enable like CS:GO's
  // sv_autobunnyhopping, which is not on by default in Source)
  void SetJumpHeld(bool held) { jumpHeld_ = held; }

  // the movement runs in server ticks of DEFAULT_TICK_INTERVAL 0.015 s (one
  // usercmd each), whatever the frame rate; the drawn position is lerped
  // between the last two ticks (the client's interpolation), so jumps,
  // friction and acceleration come out the same at 30 or 300 fps
  static constexpr float kTick = 0.015f;
  void Tick(float dt) {
    if (!world_ || dt <= 0.f) return;
    accum_ += std::min(dt, 0.25f);
    while (accum_ >= kTick) {
      prevOrigin_ = state_.origin;
      prevEye_ = EyeHeightRaw();
      TickOnce(kTick);
      accum_ -= kTick;
      haveTick_ = true;
    }
  }

  void TickOnce(float dt) {
    UpdateDuck(dt);
    UpdateWaterLevel();
    HandleSpeedChanges();
    // Source's FullWalkMove uses the swimming branch only from WL_Waist
    // (waterlevel >= 2); at WL_Feet the player still walks (with the water's
    // surface friction), which is why InWater() alone is not enough here.
    if (waterLevel_ >= WaterLevel::Waist) {
      TickWater(dt);
      SuitPowerUpdate(dt);
      UpdateWaterLevel();
      return;
    }
    float wishSpeed = maxSpeed_;
    // HandleDuckingSpeedCrop: a third of the wish speed while ducked on ground
    float crop = ducked_ ? 0.33333333f : 1.f;
    if (!state_.onGround) crop = 1.f;
    auto trace = [this](const Vec3& a, const Vec3& b) { return Trace(a, b); };
    // the jump: a press edge this tick (one tick = one usercmd); the pressed-
    // -through-landing case follows from the edge itself: no new edge, no jump
    const bool downThisTick = jumpHeld_ || jumpEdge_;
    const bool wantJump = downThisTick && !jumpPrev_;
    jumpPrev_ = downThisTick;
    jumpEdge_ = false;
    // CheckJumpButton refuses while the hull is changing (m_bDucking with
    // FL_DUCKING) and while unducking
    xs::movement::Step(state_, wish_, wishSpeed * crop, wantJump, dt, params_, trace,
                       duckingUp_ || (ducking_ && ducked_));
    // the HL2 single-player jump: a share of the forward move joins the jump
    // (half of it, a tenth while sprinting or ducked), clipped so the speed
    // tops out at the max speed plus that share (CGameMovement::CheckJumpButton)
    if (state_.jumped && forwardMove_ != 0.f) {
      const float perc = (!sprinting_ && !ducked_) ? 0.5f : 0.1f;
      const float fwd = forwardMove_ * (ducked_ ? 0.33333333f : 1.f);
      float add = std::fabs(fwd * perc);
      const float flMax = maxSpeed_ + maxSpeed_ * perc;
      const float speed2d = std::hypot(state_.velocity.x, state_.velocity.y);
      if (add + speed2d > flMax) add -= add + speed2d - flMax;
      if (fwd < 0.f) add = -add;
      state_.velocity = state_.velocity + viewForward_ * add;
    }
    if (state_.landSpeed > 0.f) lastLandSpeed_ = state_.landSpeed;
    SuitPowerUpdate(dt);
  }

  // CHL2_Player::HandleSpeedChanges (сверено, код свой): the sprint wants
  // the suit, IN_SPEED and CanSprint (not fully ducked); it changes only on a
  // change of the IN_SPEED button; a press under 10 units of power plays
  // SprintNoPower, a sprint at zero power ends. Walking: IN_WALK (not
  // sprinting, not ducking) — and always without the suit (150 u/s, the
  // trainstation walk). Speeds: sprint 320, walk 150, normal 190.
  void HandleSpeedChanges() {
    const bool changed = speedHeld_ != speedHeldPrev_;
    const bool justPressed = changed && speedHeld_;
    speedHeldPrev_ = speedHeld_;
    const bool canSprint = !(ducked_ && !ducking_);
    const bool want = canSprint && suit_ && speedHeld_;
    bool spr = sprinting_;
    if (spr != want && changed) {
      if (want) {
        if (auxPower_ < SourceUnits::kSprintGate) {
          if (justPressed) sprintSound_ = 2;
        } else {
          spr = true;
        }
      } else {
        spr = false;
      }
    }
    if (auxPower_ < 0.01f) spr = false;
    const bool walking = suit_ ? (walkHeld_ && !spr && !duckDown_) : true;
    if (walking) spr = false;
    if (spr && !sprinting_ && justPressed) sprintSound_ = 1;
    sprinting_ = spr;
    maxSpeed_ = spr ? SourceUnits::kRun : walking ? SourceUnits::kWalkSlow : SourceUnits::kWalk;
  }

  // SuitPower_Update: the active devices drain their rates (the sprint only
  // while the player moves horizontally); with no device on, the suit charges
  // 12.5/s after 0.5 s; at zero every device switches off
  void SuitPowerUpdate(float dt) {
    float load = otherDrain_;
    if (sprinting_ && (std::fabs(state_.velocity.x) > 1e-3f || std::fabs(state_.velocity.y) > 1e-3f))
      load += SourceUnits::kSuitRate;
    const bool anyDevice = sprinting_ || otherDrain_ > 0.f;
    if (!anyDevice) {
      noDeviceTime_ += dt;
      if (noDeviceTime_ >= SourceUnits::kRechargeDelay && auxPower_ < 100.f)
        auxPower_ = std::min(100.f, auxPower_ + SourceUnits::kSuitRate * dt);
    } else {
      noDeviceTime_ = 0.f;
      auxPower_ -= load * dt;
      if (auxPower_ <= 0.f) {
        auxPower_ = 0.f;
        sprinting_ = false;
      }
    }
  }

  // suit power 0..100 and the sprint state (suit_scroll_amount proxies)
  float AuxPower() const { return auxPower_; }
  bool IsSprinting() const { return sprinting_; }

  // feet position in map coordinates, lerped between the last two ticks
  void Feet(float out[3]) const {
    const float f = haveTick_ ? std::clamp(accum_ / kTick, 0.f, 1.f) : 1.f;
    const Vec3 p = haveTick_ ? prevOrigin_ + (state_.origin - prevOrigin_) * f : state_.origin;
    out[0] = p.x;
    out[1] = p.y;
    out[2] = p.z;
  }

  // the simulated feet of the last tick (no interpolation: game logic, tests)
  void SimFeet(float out[3]) const {
    out[0] = state_.origin.x;
    out[1] = state_.origin.y;
    out[2] = state_.origin.z;
  }

  // cl_showpos: current velocity in map units/s
  void Velocity(float out[3]) const {
    out[0] = state_.velocity.x;
    out[1] = state_.velocity.y;
    out[2] = state_.velocity.z;
  }

  // a level change carries the player's velocity over (Source saves it with the player)
  void SetVelocity(const float v[3]) { state_.velocity = Vec3(v[0], v[1], v[2]); }

  // the eye height of this tick: lerped between standing and ducked over
  // TIME_TO_DUCK with the fraction the duck progress has reached
  float EyeHeight() const {
    if (!haveTick_) return EyeHeightRaw();
    const float f = std::clamp(accum_ / kTick, 0.f, 1.f);
    return prevEye_ + (EyeHeightRaw() - prevEye_) * f;
  }
  float EyeHeightRaw() const {
    return SourceUnits::kEyeDuck +
           (SourceUnits::kEyeHeight - SourceUnits::kEyeDuck) * (1.f - duckFraction_);
  }

  bool OnGround() const { return state_.onGround; }
  bool IsDucked() const { return ducked_; }
  // diagnostics (XS_DEBUGJUMP)
  float DebugVerticalSpeed() const { return state_.velocity.z; }

 private:
  void UpdateWaterLevel() {
    if (!world_) {
      waterLevel_ = WaterLevel::Dry;
      return;
    }
    const float eyeHeight = EyeHeightRaw();
    const Vec3 samples[] = {state_.origin + Vec3(0.f, 0.f, 1.f),
                            state_.origin + Vec3(0.f, 0.f, eyeHeight * 0.5f),
                            state_.origin + Vec3(0.f, 0.f, eyeHeight)};
    int count = 0;
    for (const Vec3& p : samples)
      if (xs::collision::PointContents(*world_, p) & xs::collision::kContentsWater) count++;
    waterLevel_ = count == 0 ? WaterLevel::Dry : count == 1 ? WaterLevel::Feet :
                  count == 2 ? WaterLevel::Waist : WaterLevel::Eyes;
  }

  void TickWater(float dt) {
    auto trace = [this](const Vec3& a, const Vec3& b) { return Trace(a, b); };
    // Source's FullWalkMove: CheckWaterJump runs only at WL_Waist (not at the
    // eyes), before the jump button and WaterMove. The function was present in
    // XSource but never called, so the low-ledge climb-out never happened.
    if (waterLevel_ == WaterLevel::Waist) CheckWaterJump(trace);
    // a started out-of-water hop freezes the horizontal velocity
    if (waterJumpTime_ > 0.f) {
      waterJumpTime_ = std::max(0.f, waterJumpTime_ - dt);
      state_.velocity.x = waterJumpVel_.x;
      state_.velocity.y = waterJumpVel_.y;
      state_.onGround = false;
      state_.jumped = false;
      state_.landSpeed = 0.f;
      xs::movement::TryPlayerMove(state_, dt, trace);
      UpdateWaterLevel();
      return;
    }
    state_.onGround = false;
    state_.jumped = false;
    state_.landSpeed = 0.f;
    // CheckJumpButton in the water (SDK gamemovement.cpp): the swimming branch
    // calls it while IN_JUMP is HELD (no press edge), setting z = 100 every
    // tick (CONTENTS_WATER; slime would be 80). A press edge here made holding
    // space do nothing after the first tick and broke the swim stroke.
    const bool downThisTick = jumpHeld_ || jumpEdge_;
    // Source's swimming branch leaves m_nOldButtons alone while IN_JUMP is
    // held and clears it when released (the walking branch then sees the edge
    // if the player leaves the water still holding the key).
    if (!downThisTick) jumpPrev_ = false;
    jumpEdge_ = false;
    if (downThisTick) {
      state_.onGround = false;
      state_.velocity.z = 100.f;
    }
    // falling again cancels a running out-of-water hop (FullWalkMove)
    if (state_.velocity.z < 0.f && waterJumpTime_ > 0.f) waterJumpTime_ = 0.f;
    // WaterMove (CGameMovement::WaterMove; facts checked, code ours): the
    // wish's z, the water friction and the water acceleration
    Vec3 wishvel = wish_ * (float)SourceUnits::kRun;  // m_flClientMaxSpeed
    if (jumpHeld_) {
      wishvel.z += (float)SourceUnits::kRun;  // IN_JUMP swims up
    } else if (!hasWish_ && !duckDown_) {
      wishvel.z -= 60.f;  // nothing held: a slow drift towards the bottom
    } else {
      // swimming forward: the view pitch carries a share of the forward move
      // up (upwardMovement, clamped to the max speed)
      float upward = std::clamp(swimForwardZ_ * forwardMove_ * 2.f, 0.f, (float)maxSpeed_);
      if (duckDown_) upward -= (float)maxSpeed_;  // the duck swims down
      wishvel.z += upward;
    }
    // the wish speed capped at the max speed, then 0.8 of it ("Slow us down
    // a bit" — the water's own responsiveness)
    float wishspeed = wishvel.Length();
    if (wishspeed > (float)maxSpeed_) {
      wishvel = wishvel * ((float)maxSpeed_ / wishspeed);
      wishspeed = (float)maxSpeed_;
    }
    wishspeed *= 0.8f;
    // the water friction: the whole velocity decays (sv_friction *
    // m_surfaceFriction); the slide on the bottom's slopes dies with it
    const float speed = state_.velocity.Length();
    float newspeed = 0.f;
    if (speed > 0.f) {
      newspeed = speed - dt * speed * params_.friction;
      if (newspeed < 0.1f) newspeed = 0.f;
      state_.velocity = state_.velocity * (newspeed / speed);
    }
    // the water acceleration along the wish
    if (wishspeed >= 0.1f) {
      const float addspeed = wishspeed - newspeed;
      if (addspeed > 0.f) {
        float accelspeed = params_.accelerate * wishspeed * dt;
        if (accelspeed > addspeed) accelspeed = addspeed;
        state_.velocity = state_.velocity + wishvel * (accelspeed / wishspeed);
      }
    }
    // the move, then CategorizePosition (SDK): a 2-unit trace down sets ONLY
    // the ground flag — it never teleports the origin. The old post-move snap
    // to down.endPos + 1/32 yanked the player up by up to a whole step height
    // and made swimming on the canal bottom stutter. Shooting up faster than
    // NON_JUMP_VELOCITY (140) is never ground (Source's bMovingUpRapidly).
    xs::movement::TryPlayerMove(state_, dt, trace);
    if (state_.velocity.z <= 140.f) {
      const collision::TraceResult down =
          trace(state_.origin, state_.origin - Vec3(0.f, 0.f, 2.f));
      if (down.hit && !down.startSolid && down.planeNormal.z >= params_.groundNormalMin)
        state_.onGround = true;
    }
    // after the move a walkable surface under the feet zeroes a downward speed
    if (state_.onGround && state_.velocity.z < 0.f) state_.velocity.z = 0.f;
    if (trace(state_.origin, state_.origin).startSolid)
      xs::movement::Unstick(state_, trace);
  }

  // CheckWaterJump (CGameMovement::CheckWaterJump; facts checked, code ours):
  // swimming against a low ledge at waist level hops out automatically — the
  // wall at the waist's centre 24 ahead, open at eye level + 8, and a standable
  // surface within 1024 beyond it; the push is 256 up and -50 of the wall's
  // normal horizontally, the velocity frozen for 2 s (WaterJump)
  void CheckWaterJump(const std::function<collision::TraceResult(const Vec3&, const Vec3&)>& trace) {
    if (waterJumpTime_ > 0.f) return;
    if (state_.velocity.z < -180.f) return;  // only hop out while moving up
    const Vec3 flat = Vec3(state_.velocity.x, state_.velocity.y, 0.f);
    const float curspeed = flat.Length();
    const Vec3 fwdFlat = viewForward_;
    if (curspeed > 0.f && flat.Dot(fwdFlat) < 0.f) return;  // backing away
    const Vec3 centre = state_.origin + Vec3(0.f, 0.f, SourceUnits::kCentreSpan * 0.5f);
    const auto solid = [&](const Vec3& at) {
      const collision::TraceResult t = trace(at, at);
      return t.startSolid;
    };
    if (!solid(centre + fwdFlat * 24.f)) return;  // no wall at the waist
    const Vec3 eye = state_.origin + Vec3(0.f, 0.f, SourceUnits::kEyeHeight + 8.f);
    if (solid(eye + fwdFlat * 24.f)) return;      // no headroom over the ledge
    const collision::TraceResult land =
        trace(eye + fwdFlat * 24.f, eye + fwdFlat * 24.f - Vec3(0.f, 0.f, 1024.f));
    if (!land.hit || land.planeNormal.z < params_.groundNormalMin) return;
    // the wall's plane normal points back at the player; -50 of it pushes in
    const collision::TraceResult wall = trace(centre, centre + fwdFlat * 24.f);
    waterJumpVel_ = wall.planeNormal * -50.f;
    waterJumpVel_.z = 0.f;
    state_.velocity.z = 256.f;  // push up
    waterJumpTime_ = 2.f;       // do this for 2 seconds
  }

  // the duck state machine: a full hull switch (instant), the eye lerped over
  // TIME_TO_DUCK; unducking traces the stand hull first (headroom check)
  // CGameMovement::Duck in short (facts checked against the SDK, code ours):
  //  - on the ground a press starts the duck: the stand hull stays while the
  //    eye sinks along SimpleSpline over TIME_TO_DUCK, then FinishDuck swaps
  //    to the duck hull in place;
  //  - in the air the duck finishes at once and the feet are pulled up by the
  //    hull difference (the head stays: the crouch jump reaches 36 higher);
  //  - a release in the air drops the feet back (when there is room below),
  //    on the ground the eye rises over TIME_TO_UNDUCK and the stand hull comes
  //    back at the end, when the head room allows it; no jump meanwhile
  void UpdateDuck(float dt) {
    // on the ground right now (the movement's own check, fresh: a spawn or a
    // teleport has not been categorized by a move yet)
    const bool inAir = !xs::movement::IsOnGround(
        state_, [this](const Vec3& a, const Vec3& b) { return Trace(a, b); }, params_);
    const float diff = SourceUnits::kStandHeight - SourceUnits::kDuckHeight;  // 36
    auto spline = [](float x) { x = std::clamp(x, 0.f, 1.f); return x * x * (3.f - 2.f * x); };
    if (duckDown_) {
      duckingUp_ = false;
      if (!ducked_) {
        if (!ducking_) { ducking_ = true; duckTime_ = 0.f; }
        duckTime_ += dt;
        if (inAir || duckTime_ >= SourceUnits::kTimeToDuck) {
          // FinishDuck
          ducked_ = true;
          ducking_ = false;
          duckFraction_ = 1.f;
          if (inAir) {
            state_.origin.z += diff;  // the legs come up
            xs::movement::Unstick(state_, [this](const Vec3& a, const Vec3& b) { return Trace(a, b); });
          }
        } else {
          duckFraction_ = spline(duckTime_ / SourceUnits::kTimeToDuck);
        }
      }
      return;
    }
    // the button is up
    if (ducking_) {  // released before the duck finished: back up
      ducking_ = false;
      duckingUp_ = true;
      duckTime_ = 0.f;
    }
    if (ducked_) {
      if (inAir) {
        // FinishUnDuck in the air: the feet go down when they fit
        const Vec3 down = state_.origin - Vec3(0.f, 0.f, diff);
        if (!TraceAll(kMins, Vec3(16.f, 16.f, SourceUnits::kStandHeight), down, down)
                 .startSolid) {
          state_.origin = down;
          ducked_ = false;
          duckFraction_ = 0.f;
        }
      } else if (!duckingUp_ && CanUnDuck()) {
        duckingUp_ = true;
        duckTime_ = 0.f;
      }
    }
    if (duckingUp_) {
      duckTime_ += dt;
      const float f = 1.f - duckTime_ / SourceUnits::kTimeToUnduck;
      duckFraction_ = std::min(duckFraction_, spline(f));
      if (duckTime_ >= SourceUnits::kTimeToUnduck) {
        if (!ducked_ || CanUnDuck()) {
          ducked_ = false;  // FinishUnDuck: the stand hull
          duckingUp_ = false;
          duckFraction_ = 0.f;
        } else {
          duckTime_ = SourceUnits::kTimeToUnduck;  // the head room is gone: wait
        }
      }
    }
  }

  // can the stand hull fit the current feet point?
  bool CanUnDuck() const {
    return !TraceAll(kMins, Vec3(16.f, 16.f, SourceUnits::kStandHeight), state_.origin, state_.origin).startSolid;
  }

  bool duckedOrDucking() const { return ducked_; }

  xs::collision::TraceResult Trace(const Vec3& a, const Vec3& b) const {
    const Vec3 top =
        ducked_ ? Vec3(16.f, 16.f, SourceUnits::kDuckHeight)
                : Vec3(16.f, 16.f, SourceUnits::kStandHeight);
    return TraceAll(kMins, top, a, b);
  }
  // the map and the dynamic props (set by the host each frame): the nearer hit
  // wins; a start inside the map is a start inside
  xs::collision::TraceResult TraceAll(const Vec3& mins, const Vec3& maxs, const Vec3& a, const Vec3& b) const {
    const xs::collision::TraceResult r = xs::collision::TraceBoxBrushes(*world_, mins, maxs, a, b);
    if (r.startSolid) return r;
    if (!dynamicWorld_ || dynamicWorld_->brushes.empty()) return r;
    const xs::collision::TraceResult d =
        xs::collision::TraceBoxBrushes(*dynamicWorld_, mins, maxs, a, b,
                                       xs::collision::kContentsSolidSource | xs::collision::kContentsPlayerClip, true);
    // a start inside a prop is a real overlap: the prop is solid to the player
    // (Source's player shadow holds it out). The old code dropped this hit, so
    // the player walked through crates; PhysProps::PlayerPush resolves the
    // overlap by moving the body first (mass/friction limited), and a prop
    // wedged against a wall now honestly stops the player.
    // Only when the map itself has no start-inside does the nearest prop hit win.
    if (d.startSolid) return propSolid_ && !r.startSolid ? d : r;
    return d.fraction < r.fraction ? d : r;
  }
  bool propSolid_ = true;
  const xs::XWorld* dynamicWorld_ = nullptr;

  static inline const Vec3 kMins{-16.f, -16.f, 0.f};

  const xs::XWorld* world_ = nullptr;
  xs::movement::State state_;
  xs::movement::Params params_ = [] {
    xs::movement::Params p;
    p.accelerate = 10.f;      // sv_accelerate (Half-Life 2 branch of the SDK)
    p.airAccelerate = 10.f;   // sv_airaccelerate
    p.stepHeight = SourceUnits::kStep;
    p.jumpSpeed = SourceUnits::kJump;
    p.gravity = SourceUnits::kGravity;
    return p;
  }();
  Vec3 wish_;
  bool hasWish_ = false;
  bool speedHeld_ = false;
  bool speedHeldPrev_ = false;
  bool sprinting_ = false;
  bool walkHeld_ = false;
  bool suit_ = false;
  float otherDrain_ = 0.f;
  float maxSpeed_ = SourceUnits::kWalk;
  int sprintSound_ = 0;
  float accum_ = 0.f;
  bool haveTick_ = false;
  Vec3 prevOrigin_;
  float prevEye_ = SourceUnits::kEyeHeight;
  float auxPower_ = 100.f;    // m_flSuitPower
  float noDeviceTime_ = 0.f;  // m_flTimeAllSuitDevicesOff
  bool jumpEdge_ = false;
  bool jumpHeld_ = false;
  bool jumpPrev_ = false;  // the button state last tick (the button edge)

  Vec3 viewForward_;
  float forwardMove_ = 0.f;
  float swimForwardZ_ = 0.f;  // sin(pitch): the swim's forward pitch assist
  // the out-of-water hop (CGameMovement::WaterJump): m_flWaterJumpTime and
  // m_vecWaterJumpVel — the horizontal velocity is frozen to the push for 2 s
  float waterJumpTime_ = 0.f;
  Vec3 waterJumpVel_;
  float lastLandSpeed_ = 0.f;
  bool duckDown_ = false;
  WaterLevel waterLevel_ = WaterLevel::Dry;
  bool ducked_ = false;
  bool duckingUp_ = false;
  bool ducking_ = false;      // the duck in progress (still the stand hull)
  float duckTime_ = 0.f;      // seconds into the duck / unduck transition
  float duckFraction_ = 0.f;  // 0 standing .. 1 fully ducked (eye lerp)
};

}  // namespace xs::play
