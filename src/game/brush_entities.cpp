// xsource: the brush entities (see brush_entities.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/brush_entities.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>

namespace xs::io {

namespace {

constexpr float kDegToRad = 3.14159265358979f / 180.f;

bool Is(const std::string& a, const char* b) {
  size_t i = 0;
  for (; i < a.size() && b[i]; i++)
    if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
  return i == a.size() && b[i] == 0;
}

Vec3 ParseVec(const std::string& s, const Vec3& def) {
  Vec3 v = def;
  if (!s.empty() && std::sscanf(s.c_str(), "%f %f %f", &v.x, &v.y, &v.z) != 3) return def;
  return v;
}

Vec3 Lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

// door spawnflags (doors.h)
constexpr int kDoorStartOpenObsolete = 1, kDoorRotateBackwards = 2, kDoorNonSolidToPlayer = 4, kDoorPassable = 8,
              kDoorOneWay = 16, kDoorNoAutoReturn = 32, kDoorRotateRoll = 64, kDoorRotatePitch = 128,
              kDoorPUse = 256, kDoorPTouch = 1024, kDoorLocked = 2048, kDoorSilent = 4096,
              kDoorIgnoreUse = 32768, kDoorNewUseRules = 65536;
// button spawnflags (buttons.cpp)
constexpr int kButtonDontMove = 1, kButtonToggle = 32, kButtonTouchActivates = 256, kButtonUseActivates = 1024,
              kButtonLocked = 2048;

}  // namespace

Vec3 AngleForward(const Vec3& a) {
  const float p = a.x * kDegToRad, y = a.y * kDegToRad;
  return Vec3(std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), -std::sin(p));
}

void AngleMatrix(const Vec3& a, float m[3][3]) {
  const float sp = std::sin(a.x * kDegToRad), cp = std::cos(a.x * kDegToRad);
  const float sy = std::sin(a.y * kDegToRad), cy = std::cos(a.y * kDegToRad);
  const float sr = std::sin(a.z * kDegToRad), cr = std::cos(a.z * kDegToRad);
  m[0][0] = cp * cy;
  m[1][0] = cp * sy;
  m[2][0] = -sp;
  m[0][1] = sr * sp * cy + cr * -sy;
  m[1][1] = sr * sp * sy + cr * cy;
  m[2][1] = sr * cp;
  m[0][2] = cr * sp * cy + -sr * -sy;
  m[1][2] = cr * sp * sy + -sr * cy;
  m[2][2] = cr * cp;
}

// ------------------------------------------------------------- BrushEntity --

BrushEntity::BrushEntity(EntityWorld& w, int id, std::string cls, const BrushHost* host)
    : Entity(w, id, std::move(cls)), host_(host) {}

void BrushEntity::SaveFields(xs::datamap::FieldBlock& out) const {
  Entity::SaveFields(out);
  out.SetInt("model", model_);
  out.SetVector("origin", origin_);
  out.SetVector("angles", angles_);
  out.SetVector("spawnangles", spawnAngles_);
  out.SetBool("drawn", drawn_);
  out.SetBool("solid", solid_);
  out.SetInt("rendermode", renderMode_);
  out.SetFloat("renderamt", renderAmt_);
  out.SetBool("moving", moving_);
  out.SetBool("angular", angular_);
  out.SetVector("from", from_);
  out.SetVector("to", to_);
  out.SetDouble("movestart", moveStart_);
  out.SetDouble("moveend", moveEnd_);
}

bool BrushEntity::RestoreFields(const xs::datamap::FieldBlock& in) {
  if (!Entity::RestoreFields(in)) return false;
  model_ = in.Int("model", model_);
  origin_ = in.Vector("origin", origin_);
  angles_ = in.Vector("angles", angles_);
  spawnAngles_ = in.Vector("spawnangles", spawnAngles_);
  drawn_ = in.Bool("drawn", drawn_);
  solid_ = in.Bool("solid", solid_);
  renderMode_ = in.Int("rendermode", renderMode_);
  renderAmt_ = in.Float("renderamt", renderAmt_);
  moving_ = in.Bool("moving");
  angular_ = in.Bool("angular");
  from_ = in.Vector("from", from_);
  to_ = in.Vector("to", to_);
  moveStart_ = in.Double("movestart", moveStart_);
  moveEnd_ = in.Double("moveend", moveEnd_);
  return true;
}

void BrushEntity::Spawn() {
  const std::string m = Key("model");
  model_ = m.size() > 1 && m[0] == '*' ? std::atoi(m.c_str() + 1) : -1;
  origin_ = ParseVec(Key("origin"), Vec3(0, 0, 0));
  angles_ = spawnAngles_ = ParseVec(Key("angles"), Vec3(0, 0, 0));
  renderMode_ = KeyInt("rendermode", 0);
  renderAmt_ = KeyFloat("renderamt", 255.f);
  drawn_ = renderMode_ != 10;
  solid_ = !Is(ClassName(), "func_illusionary");
}

Vec3 BrushEntity::Origin() const {
  if (!moving_ || angular_) return origin_;
  const double span = moveEnd_ - moveStart_;
  const float t = span > 0.0 ? (float)std::clamp((world_.Now() - moveStart_) / span, 0.0, 1.0) : 1.f;
  return Lerp(from_, to_, t);
}

Vec3 BrushEntity::Angles() const {
  if (!moving_ || !angular_) return angles_;
  const double span = moveEnd_ - moveStart_;
  const float t = span > 0.0 ? (float)std::clamp((world_.Now() - moveStart_) / span, 0.0, 1.0) : 1.f;
  return Lerp(from_, to_, t);
}

void BrushEntity::Tick(double now) {
  if (!moving_ || now < moveEnd_) return;
  moving_ = false;
  if (angular_) angles_ = to_;
  else origin_ = to_;
  MoveDone();
}

void BrushEntity::LinearMove(const Vec3& dest, float speed) {
  const Vec3 cur = Origin();
  if (moving_ && angular_) angles_ = Angles();
  const float dist = (dest - cur).Length();
  origin_ = cur;
  if (dist < 1e-3f || speed <= 0.f) {  // already there: done at once
    moving_ = false;
    origin_ = dest;
    MoveDone();
    return;
  }
  from_ = cur;
  to_ = dest;
  moveStart_ = world_.Now();
  moveEnd_ = moveStart_ + dist / speed;
  moving_ = true;
  angular_ = false;
}

void BrushEntity::AngularMove(const Vec3& dest, float speed) {
  const Vec3 cur = Angles();
  if (moving_ && !angular_) origin_ = Origin();
  const float dist = (dest - cur).Length();
  angles_ = cur;
  if (dist < 1e-3f || speed <= 0.f) {
    moving_ = false;
    angles_ = dest;
    MoveDone();
    return;
  }
  from_ = cur;
  to_ = dest;
  moveStart_ = world_.Now();
  moveEnd_ = moveStart_ + dist / speed;
  moving_ = true;
  angular_ = true;
}

void BrushEntity::EmitSound(const std::string& sound) {
  if (sound.empty() || !host_ || !host_->emitSound) return;
  host_->emitSound(Id(), sound, Origin());
}

bool BrushEntity::ModelSize(Vec3& size) const {
  Vec3 mn, mx;
  if (!host_ || !host_->modelBounds || !host_->modelBounds(model_, mn, mx)) return false;
  size = (mx - mn) - Vec3(2.f, 2.f, 2.f);  // the engine's bounds are 1 unit bigger on each side
  return true;
}

bool BrushEntity::AcceptInput(const std::string& input, int activator, int caller, const Variant& value,
                              int outputId) {
  (void)activator;
  (void)caller;
  (void)outputId;
  // CBaseEntity's inputs the brushes use: Kill, render alpha
  if (Is(input, "Kill") || Is(input, "KillHierarchy")) {
    MarkRemoved();
    return true;
  }
  if (Is(input, "Alpha")) {
    renderAmt_ = std::clamp(value.AsFloat(), 0.f, 255.f);
    return true;
  }
  if (Is(input, "DisableDraw")) {
    drawn_ = false;
    return true;
  }
  if (Is(input, "EnableDraw")) {
    drawn_ = renderMode_ != 10;
    return true;
  }
  return false;
}

namespace {

float DotAbs(const Vec3& a, const Vec3& b) { return std::fabs(a.x * b.x) + std::fabs(a.y * b.y) + std::fabs(a.z * b.z); }

// ---------------------------------------------------------------- func_door --
// CBaseDoor and CRotDoor: Open / Close / Toggle / Lock / Unlock / SetSpeed,
// touch (SF_DOOR_PTOUCH) and +use (SF_DOOR_PUSE) opening, the automatic return
// after "wait" seconds (-1 or SF_DOOR_NO_AUTO_RETURN: stays), the outputs
// OnOpen / OnClose / OnFullyOpen / OnFullyClosed / OnLockedUse, noise1 (moving),
// noise2 (arrived), startclosesound / closesound, locked_sound
class FuncDoor : public BrushEntity {
 public:
  FuncDoor(EntityWorld& w, int id, std::string cls, const BrushHost* host, bool rotating)
      : BrushEntity(w, id, std::move(cls), host), rotating_(rotating) {}

  void Spawn() override {
    BrushEntity::Spawn();
    speed_ = KeyFloat("speed", 0.f);
    if (speed_ == 0.f) speed_ = 100.f;
    wait_ = KeyFloat("wait", 0.f);
    lip_ = KeyFloat("lip", 0.f);
    locked_ = HasSpawnFlag(kDoorLocked);
    if (HasSpawnFlag(kDoorPassable) || HasSpawnFlag(kDoorNonSolidToPlayer)) solid_ = false;
    const bool spawnOpen = KeyInt("spawnpos", 0) == 1;
    if (rotating_) {
      // CBaseToggle::AxisDir: yaw unless the roll or pitch flag
      Vec3 axis(0, 1, 0);
      if (HasSpawnFlag(kDoorRotateRoll)) axis = Vec3(0, 0, 1);
      else if (HasSpawnFlag(kDoorRotatePitch)) axis = Vec3(1, 0, 0);
      if (HasSpawnFlag(kDoorRotateBackwards)) axis = axis * -1.f;
      moveAng_ = axis;
      const float distance = KeyFloat("distance", 90.f);
      angle1_ = angles_;
      angle2_ = angles_ + moveAng_ * distance;
      if (HasSpawnFlag(kDoorStartOpenObsolete)) {  // the closed pose is the open one
        std::swap(angle1_, angle2_);
        moveAng_ = moveAng_ * -1.f;
        angles_ = angle1_;
        state_ = Toggle::AtBottom;
      } else if (spawnOpen) {
        angles_ = angle2_;
        state_ = Toggle::AtTop;
      }
    } else {
      // movedir: angles to a direction (AngleVectors)
      dir_ = AngleForward(ParseVec(Key("movedir"), Vec3(0, 0, 0)));
      pos1_ = origin_;
      Vec3 size(0, 0, 0);
      ModelSize(size);
      pos2_ = pos1_ + dir_ * (DotAbs(dir_, size) - lip_);
      if (spawnOpen || HasSpawnFlag(kDoorStartOpenObsolete)) {
        origin_ = pos2_;
        state_ = Toggle::AtTop;
      }
    }
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override {
    activator_ = activator;
    if (Is(input, "Open")) {
      if (state_ != Toggle::AtTop && state_ != Toggle::GoingUp && !locked_) GoUp();
    } else if (Is(input, "Close")) {
      if (state_ != Toggle::AtBottom) GoDown();
    } else if (Is(input, "Toggle")) {
      if (locked_) return true;
      if (state_ == Toggle::AtBottom) GoUp();
      else if (state_ == Toggle::AtTop) GoDown();
    } else if (Is(input, "Lock")) {
      locked_ = true;
    } else if (Is(input, "Unlock")) {
      locked_ = false;
    } else if (Is(input, "SetSpeed")) {
      speed_ = value.AsFloat();
    } else {
      return BrushEntity::AcceptInput(input, activator, caller, value, outputId);
    }
    return true;
  }

  // CBaseDoor::Use
  bool PlayerUse(int activator) override {
    if (HasSpawnFlag(kDoorIgnoreUse)) return false;
    activator_ = activator;
    if (!HasSpawnFlag(kDoorPUse)) {
      EmitSound(Key("locked_sound"));
      return true;
    }
    bool allow;
    if (HasSpawnFlag(kDoorNewUseRules))
      allow = state_ == Toggle::AtBottom || state_ == Toggle::GoingDown ||
              (HasSpawnFlag(kDoorNoAutoReturn) && (state_ == Toggle::AtTop || state_ == Toggle::GoingUp));
    else
      allow = state_ == Toggle::AtBottom || (HasSpawnFlag(kDoorNoAutoReturn) && state_ == Toggle::AtTop);
    if (!allow) return true;
    if (locked_) {
      FireOutput("OnLockedUse", Variant::Void(), activator, Id());
      EmitSound(Key("locked_sound"));
    } else {
      Activate();
    }
    return true;
  }

  // DoorTouch: the player touching a touch-open door
  void TouchCheck(double) override {
    if (!touchArmed_ || !HasSpawnFlag(kDoorPTouch) || model_ <= 0) return;
    if (!world_.PlayerTouches(model_)) return;
    activator_ = world_.PlayerId();
    if (locked_) {
      FireOutput("OnLockedUse", Variant::Void(), activator_, activator_);
      EmitSound(Key("locked_sound"));
      return;
    }
    if (Activate()) touchArmed_ = false;
  }

  void Think(double) override {
    if (returnPending_) {  // the wait after DoorHitTop is over: back down
      returnPending_ = false;
      if (state_ == Toggle::AtTop) GoDown();
    }
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    BrushEntity::SaveFields(out);
    out.SetInt("doorstate", (int)state_);
    out.SetFloat("doorspeed", speed_);
    out.SetFloat("doorwait", wait_);
    out.SetFloat("doorlip", lip_);
    out.SetBool("doorlocked", locked_);
    out.SetBool("doortoucharmed", touchArmed_);
    out.SetBool("doorreturnpending", returnPending_);
    out.SetVector("doordir", dir_);
    out.SetVector("doorpos1", pos1_);
    out.SetVector("doorpos2", pos2_);
    out.SetVector("doormoveang", moveAng_);
    out.SetVector("doorangle1", angle1_);
    out.SetVector("doorangle2", angle2_);
    out.SetInt("dooractivator", activator_);
  }

  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!BrushEntity::RestoreFields(in)) return false;
    state_ = (Toggle)in.Int("doorstate", (int)state_);
    speed_ = in.Float("doorspeed", speed_);
    wait_ = in.Float("doorwait", wait_);
    lip_ = in.Float("doorlip", lip_);
    locked_ = in.Bool("doorlocked");
    touchArmed_ = in.Bool("doortoucharmed");
    returnPending_ = in.Bool("doorreturnpending");
    dir_ = in.Vector("doordir", dir_);
    pos1_ = in.Vector("doorpos1", pos1_);
    pos2_ = in.Vector("doorpos2", pos2_);
    moveAng_ = in.Vector("doormoveang", moveAng_);
    angle1_ = in.Vector("doorangle1", angle1_);
    angle2_ = in.Vector("doorangle2", angle2_);
    activator_ = in.Int("dooractivator", activator_);
    return true;
  }

 protected:
  void MoveDone() override {
    if (state_ == Toggle::GoingUp) HitTop();
    else if (state_ == Toggle::GoingDown) HitBottom();
  }

 private:
  // DoorActivate
  bool Activate() {
    if (HasSpawnFlag(kDoorNoAutoReturn) && state_ == Toggle::AtTop) {
      GoDown();
    } else {
      if (state_ != Toggle::AtTop && state_ != Toggle::GoingUp) GoUp();
    }
    return true;
  }

  void GoUp() {
    if (!HasSpawnFlag(kDoorSilent) && state_ != Toggle::GoingUp && state_ != Toggle::GoingDown)
      EmitSound(Key("noise1"));
    state_ = Toggle::GoingUp;
    returnPending_ = false;
    SetNextThink(kNever);
    if (rotating_) {
      // open away from the activator on a yaw door (not one-way): the side of
      // the door's nearest point against its origin, seen from the player
      float sign = 1.f;
      Vec3 feet;
      if (!HasSpawnFlag(kDoorOneWay) && moveAng_.y != 0.f && activator_ == world_.PlayerId() && host_ &&
          host_->playerFeet && host_->playerFeet(feet)) {
        Vec3 mn, mx;
        if (host_->modelBounds && host_->modelBounds(model_, mn, mx)) {
          const Vec3 o = Origin();
          const Vec3 lo = o + mn, hi = o + mx;
          const Vec3 nearest(std::clamp(feet.x, lo.x, hi.x), std::clamp(feet.y, lo.y, hi.y),
                             std::clamp(feet.z, lo.z, hi.z));
          Vec3 toNearest = nearest - feet, toOrigin = o - feet;
          toNearest.z = toOrigin.z = 0.f;
          if (toOrigin.Cross(toNearest).z > 0.f) sign = -1.f;
        }
      }
      AngularMove(angle1_ + (angle2_ - angle1_) * sign, speed_);
    } else {
      LinearMove(pos2_, speed_);
    }
    FireOutput("OnOpen", Variant::Void(), Id(), Id());
  }

  void GoDown() {
    if (!HasSpawnFlag(kDoorSilent) && state_ != Toggle::GoingUp && state_ != Toggle::GoingDown) {
      const std::string s = Key("startclosesound");
      EmitSound(s.empty() ? Key("noise1") : s);
    }
    state_ = Toggle::GoingDown;
    returnPending_ = false;
    SetNextThink(kNever);
    if (rotating_) AngularMove(angle1_, speed_);
    else LinearMove(pos1_, speed_);
    FireOutput("OnClose", Variant::Void(), Id(), Id());
  }

  void HitTop() {
    if (!HasSpawnFlag(kDoorSilent)) EmitSound(Key("noise2"));
    state_ = Toggle::AtTop;
    if (HasSpawnFlag(kDoorNoAutoReturn)) {
      touchArmed_ = true;
    } else if (wait_ != -1.f) {
      returnPending_ = true;
      SetNextThink(world_.Now() + std::max(0.f, wait_));
    }
    FireOutput(HasSpawnFlag(kDoorStartOpenObsolete) ? "OnFullyClosed" : "OnFullyOpen", Variant::Void(), Id(),
               Id());
  }

  void HitBottom() {
    if (!HasSpawnFlag(kDoorSilent)) {
      const std::string s = Key("closesound");
      EmitSound(s.empty() ? Key("noise2") : s);
    }
    state_ = Toggle::AtBottom;
    touchArmed_ = true;
    FireOutput(HasSpawnFlag(kDoorStartOpenObsolete) ? "OnFullyOpen" : "OnFullyClosed", Variant::Void(), activator_,
               Id());
  }

  bool rotating_;
  Toggle state_ = Toggle::AtBottom;
  float speed_ = 100.f, wait_ = 0.f, lip_ = 0.f;
  bool locked_ = false, touchArmed_ = true, returnPending_ = false;
  Vec3 dir_, pos1_, pos2_;
  Vec3 moveAng_, angle1_, angle2_;
  int activator_ = kNoEntity;
};

// -------------------------------------------------------------- func_button --
// CBaseButton: pressed by +use (SF_BUTTON_USE_ACTIVATES), touch or the Press
// input; moves in along movedir (lip 4, speed 40 by default), fires OnPressed
// and on arrival OnIn, returns after "wait" (default 1; -1 stays) and fires
// OnOut. Lock / Unlock, PressIn / PressOut; "sounds" plays Buttons.snd<N>.
class FuncButton : public BrushEntity {
 public:
  FuncButton(EntityWorld& w, int id, std::string cls, const BrushHost* host, bool rotating)
      : BrushEntity(w, id, std::move(cls), host), rotating_(rotating) {}

  void Spawn() override {
    BrushEntity::Spawn();
    speed_ = KeyFloat("speed", 0.f);
    if (speed_ == 0.f) speed_ = 40.f;
    wait_ = KeyFloat("wait", 0.f);
    if (wait_ == 0.f) wait_ = 1.f;
    lip_ = KeyFloat("lip", 0.f);
    if (lip_ == 0.f) lip_ = 4.f;
    locked_ = HasSpawnFlag(kButtonLocked);
    stayPushed_ = wait_ == -1.f;
    const int snd = KeyInt("sounds", 0);
    if (snd > 0) {
      char b[32];
      std::snprintf(b, sizeof b, "Buttons.snd%d", snd);
      noise_ = b;
    }
    if (rotating_) {  // func_rot_button: the door's axis rules, "distance" degrees
      Vec3 axis(0, 1, 0);
      if (HasSpawnFlag(kDoorRotateRoll)) axis = Vec3(0, 0, 1);
      else if (HasSpawnFlag(kDoorRotatePitch)) axis = Vec3(1, 0, 0);
      if (HasSpawnFlag(kDoorRotateBackwards)) axis = axis * -1.f;
      angle1_ = angles_;
      angle2_ = angles_ + axis * KeyFloat("distance", 90.f);
    } else {
      const Vec3 dir = AngleForward(ParseVec(Key("movedir"), Vec3(0, 0, 0)));
      pos1_ = origin_;
      Vec3 size(0, 0, 0);
      ModelSize(size);
      pos2_ = pos1_ + dir * (DotAbs(dir, size) - lip_);
      if ((pos2_ - pos1_).Length() < 1.f || HasSpawnFlag(kButtonDontMove)) pos2_ = pos1_;
    }
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override {
    if (Is(input, "Lock")) locked_ = true;
    else if (Is(input, "Unlock")) locked_ = false;
    else if (Is(input, "Press")) Press(activator, false);
    else if (Is(input, "PressIn")) Press(activator, true);
    else if (Is(input, "PressOut")) {
      if (state_ == Toggle::AtTop || state_ == Toggle::GoingUp) Return();
    } else {
      return BrushEntity::AcceptInput(input, activator, caller, value, outputId);
    }
    return true;
  }

  // ButtonUse
  bool PlayerUse(int activator) override {
    if (!HasSpawnFlag(kButtonUseActivates)) return false;
    if (state_ == Toggle::GoingUp || state_ == Toggle::GoingDown) return true;
    activator_ = activator;
    if (locked_) {
      FireOutput("OnUseLocked", Variant::Void(), activator, Id());
      EmitSound(Key("locked_sound"));
      return true;
    }
    if (state_ == Toggle::AtTop) {
      if (HasSpawnFlag(kButtonToggle)) {
        EmitSound(noise_);
        FireOutput("OnPressed", Variant::Void(), activator_, Id());
        Return();
      }
    } else {
      FireOutput("OnPressed", Variant::Void(), activator_, Id());
      ButtonActivate();
    }
    return true;
  }

  // ButtonTouch
  void TouchCheck(double) override {
    if (!touchArmed_ || !HasSpawnFlag(kButtonTouchActivates) || model_ <= 0) return;
    if (!world_.PlayerTouches(model_)) return;
    activator_ = world_.PlayerId();
    const bool ret = state_ == Toggle::AtTop && HasSpawnFlag(kButtonToggle) && !stayPushed_;
    if (state_ == Toggle::GoingUp || state_ == Toggle::GoingDown ||
        (state_ == Toggle::AtTop && !ret))
      return;
    if (locked_) {
      EmitSound(Key("locked_sound"));
      return;
    }
    touchArmed_ = false;
    if (ret) EmitSound(noise_);
    FireOutput("OnPressed", Variant::Void(), activator_, Id());
    if (ret) Return();
    else ButtonActivate();
  }

  void Think(double) override {
    if (state_ == Toggle::AtTop && !stayPushed_ && !HasSpawnFlag(kButtonToggle)) Return();
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    BrushEntity::SaveFields(out);
    out.SetInt("buttonstate", (int)state_);
    out.SetFloat("buttonspeed", speed_);
    out.SetFloat("buttonwait", wait_);
    out.SetFloat("buttonlip", lip_);
    out.SetBool("buttonlocked", locked_);
    out.SetBool("buttonstaypushed", stayPushed_);
    out.SetBool("buttontoucharmed", touchArmed_);
    out.SetString("buttonnoise", noise_);
    out.SetVector("buttonpos1", pos1_);
    out.SetVector("buttonpos2", pos2_);
    out.SetVector("buttonangle1", angle1_);
    out.SetVector("buttonangle2", angle2_);
    out.SetInt("buttonactivator", activator_);
  }

  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!BrushEntity::RestoreFields(in)) return false;
    state_ = (Toggle)in.Int("buttonstate", (int)state_);
    speed_ = in.Float("buttonspeed", speed_);
    wait_ = in.Float("buttonwait", wait_);
    lip_ = in.Float("buttonlip", lip_);
    locked_ = in.Bool("buttonlocked");
    stayPushed_ = in.Bool("buttonstaypushed");
    touchArmed_ = in.Bool("buttontoucharmed");
    noise_ = in.String("buttonnoise", noise_);
    pos1_ = in.Vector("buttonpos1", pos1_);
    pos2_ = in.Vector("buttonpos2", pos2_);
    angle1_ = in.Vector("buttonangle1", angle1_);
    angle2_ = in.Vector("buttonangle2", angle2_);
    activator_ = in.Int("buttonactivator", activator_);
    return true;
  }

 protected:
  void MoveDone() override {
    if (state_ == Toggle::GoingUp) {  // TriggerAndWait
      state_ = Toggle::AtTop;
      if (stayPushed_ || HasSpawnFlag(kButtonToggle)) touchArmed_ = HasSpawnFlag(kButtonTouchActivates);
      else SetNextThink(world_.Now() + wait_);
      FireOutput("OnIn", Variant::Void(), activator_, Id());
    } else if (state_ == Toggle::GoingDown) {  // ButtonBackHome
      state_ = Toggle::AtBottom;
      FireOutput("OnOut", Variant::Void(), activator_, Id());
      touchArmed_ = HasSpawnFlag(kButtonTouchActivates);
    }
  }

 private:
  // the Press inputs (CBaseButton::Press): in and out like a use
  void Press(int activator, bool inOnly) {
    activator_ = activator;
    if (state_ == Toggle::AtBottom || state_ == Toggle::GoingDown) {
      FireOutput("OnPressed", Variant::Void(), activator_, Id());
      ButtonActivate();
    } else if (!inOnly && state_ == Toggle::AtTop) {
      FireOutput("OnPressed", Variant::Void(), activator_, Id());
      Return();
    }
  }

  void ButtonActivate() {
    EmitSound(noise_);
    if (locked_) {
      EmitSound(Key("locked_sound"));
      return;
    }
    state_ = Toggle::GoingUp;
    if (rotating_) AngularMove(angle2_, speed_);
    else LinearMove(pos2_, speed_);
  }

  void Return() {
    state_ = Toggle::GoingDown;
    SetNextThink(kNever);
    if (rotating_) AngularMove(angle1_, speed_);
    else LinearMove(pos1_, speed_);
  }

  bool rotating_;
  Toggle state_ = Toggle::AtBottom;
  float speed_ = 40.f, wait_ = 1.f, lip_ = 4.f;
  bool locked_ = false, stayPushed_ = false, touchArmed_ = true;
  std::string noise_;
  Vec3 pos1_, pos2_, angle1_, angle2_;
  int activator_ = kNoEntity;
};

// ---------------------------------------------------------- func_movelinear --
// CFuncMoveLinear: from position 1 (StartPosition shifts it back) to position 2
// at MoveDistance along movedir (default: the model's extent less the lip);
// Open / Close / SetPosition 0..1 / SetSpeed; OnFullyOpen at 2, OnFullyClosed at 1;
// StartSound while moving, StopSound on arrival
class FuncMoveLinear : public BrushEntity {
 public:
  using BrushEntity::BrushEntity;

  void Spawn() override {
    BrushEntity::Spawn();
    const Vec3 dir = AngleForward(ParseVec(Key("movedir"), Vec3(0, 0, 0)));
    speed_ = KeyFloat("speed", 0.f);
    if (speed_ <= 0.f) speed_ = 100.f;
    float distance = KeyFloat("MoveDistance", 0.f);
    if (distance <= 0.f) {
      Vec3 size(0, 0, 0);
      ModelSize(size);
      distance = DotAbs(dir, size) - KeyFloat("lip", 0.f);
    }
    const float startPos = KeyFloat("StartPosition", 0.f);
    pos1_ = origin_ - dir * (distance * startPos);
    pos2_ = pos1_ + dir * distance;
    if (HasSpawnFlag(8)) solid_ = false;  // SF_MOVELINEAR_NOTSOLID
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override {
    if (Is(input, "Open")) {
      MoveTo(pos2_, speed_);
    } else if (Is(input, "Close")) {
      MoveTo(pos1_, speed_);
    } else if (Is(input, "SetPosition")) {
      const Vec3 target = pos1_ + (pos2_ - pos1_) * value.AsFloat();
      if ((target - Origin()).Length() > 0.001f) MoveTo(target, speed_);
    } else if (Is(input, "SetSpeed")) {
      speed_ = value.AsFloat();
    } else {
      return BrushEntity::AcceptInput(input, activator, caller, value, outputId);
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    BrushEntity::SaveFields(out);
    out.SetFloat("linearspeed", speed_);
    out.SetVector("linearpos1", pos1_);
    out.SetVector("linearpos2", pos2_);
  }

  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!BrushEntity::RestoreFields(in)) return false;
    speed_ = in.Float("linearspeed", speed_);
    pos1_ = in.Vector("linearpos1", pos1_);
    pos2_ = in.Vector("linearpos2", pos2_);
    return true;
  }

 protected:
  void MoveDone() override {
    const std::string stop = Key("StopSound");
    if (!stop.empty()) EmitSound(stop);
    const Vec3 o = Origin();
    if ((o - pos2_).Length() < 0.01f) FireOutput("OnFullyOpen", Variant::Void(), Id(), Id());
    else if ((o - pos1_).Length() < 0.01f) FireOutput("OnFullyClosed", Variant::Void(), Id(), Id());
  }

 private:
  void MoveTo(const Vec3& p, float speed) {
    if (speed == 0.f) return;
    if ((p - Origin()).Length() < 0.001f) return;
    EmitSound(Key("StartSound"));
    LinearMove(p, speed);
  }

  float speed_ = 100.f;
  Vec3 pos1_, pos2_;
};

// --------------------------------------------- func_brush / func_wall_toggle --
// CFuncBrush: Enable / Disable / Toggle (TurnOn / TurnOff) show and hide it;
// "Solidity" 0 toggles with it, 1 never solid, 2 always; StartDisabled
class FuncBrush : public BrushEntity {
 public:
  using BrushEntity::BrushEntity;

  void Spawn() override {
    BrushEntity::Spawn();
    wallToggle_ = Is(ClassName(), "func_wall_toggle");
    solidity_ = wallToggle_ ? 0 : KeyInt("Solidity", 0);
    on_ = wallToggle_ ? !HasSpawnFlag(1) : KeyInt("StartDisabled", 0) == 0;
    Apply();
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override {
    if (Is(input, "Enable") || Is(input, "TurnOn")) on_ = true;
    else if (Is(input, "Disable") || Is(input, "TurnOff")) on_ = false;
    else if (Is(input, "Toggle")) on_ = !on_;
    else return BrushEntity::AcceptInput(input, activator, caller, value, outputId);
    Apply();
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    BrushEntity::SaveFields(out);
    out.SetBool("walltoggle", wallToggle_);
    out.SetBool("funcbrushon", on_);
    out.SetInt("solidity", solidity_);
  }

  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!BrushEntity::RestoreFields(in)) return false;
    wallToggle_ = in.Bool("walltoggle");
    on_ = in.Bool("funcbrushon", on_);
    solidity_ = in.Int("solidity", solidity_);
    Apply();
    return true;
  }

 private:
  void Apply() {
    drawn_ = on_ && renderMode_ != 10;
    solid_ = solidity_ == 2 || (solidity_ == 0 && on_);
  }

  bool wallToggle_ = false, on_ = true;
  int solidity_ = 0;
};

// ----------------------------------------------------------- func_breakable --
// CBreakable: the Break input (and the game's damage, later) removes it and
// fires OnBreak
class FuncBreakable : public BrushEntity {
 public:
  using BrushEntity::BrushEntity;
  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override {
    if (Is(input, "Break")) {
      FireOutput("OnBreak", Variant::Void(), activator, Id());
      MarkRemoved();
      return true;
    }
    return BrushEntity::AcceptInput(input, activator, caller, value, outputId);
  }
};

// ------------------------------------------------------------ func_rotating --
// CFuncRotating: turns about its axis (yaw; flag 4 roll, 8 pitch; 2 backwards)
// at maxspeed degrees per second; Start / Stop / Toggle / Reverse / SetSpeed
// (a fraction of maxspeed); flag 1 starts it on. The spin-up (fanfriction) is
// not modelled: the speed changes at once.
class FuncRotating : public BrushEntity {
 public:
  using BrushEntity::BrushEntity;

  void Spawn() override {
    BrushEntity::Spawn();
    axis_ = Vec3(0, 1, 0);
    if (HasSpawnFlag(4)) axis_ = Vec3(0, 0, 1);
    else if (HasSpawnFlag(8)) axis_ = Vec3(1, 0, 0);
    if (HasSpawnFlag(2)) axis_ = axis_ * -1.f;
    maxSpeed_ = std::fabs(KeyFloat("maxspeed", 0.f));
    if (maxSpeed_ == 0.f) maxSpeed_ = 100.f;
    if (HasSpawnFlag(64)) solid_ = false;  // SF_ROTATING_NOT_SOLID
    if (HasSpawnFlag(1)) SetNextThink(world_.Now() + 0.2);  // "a magic delay for client to start up"
  }

  void Think(double) override { speed_ = maxSpeed_; }

  void Tick(double now) override {
    if (last_ > 0.0 && speed_ != 0.f) angles_ = angles_ + axis_ * (speed_ * (float)(now - last_));
    for (float* a : {&angles_.x, &angles_.y, &angles_.z}) *a = std::fmod(*a, 360.f);
    last_ = now;
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override {
    if (Is(input, "Start")) speed_ = maxSpeed_;
    else if (Is(input, "Stop") || Is(input, "StopAtStartPos")) speed_ = 0.f;
    else if (Is(input, "Toggle")) speed_ = speed_ != 0.f ? 0.f : maxSpeed_;
    else if (Is(input, "Reverse")) axis_ = axis_ * -1.f;
    else if (Is(input, "StartForward")) speed_ = maxSpeed_;
    else if (Is(input, "StartBackward")) speed_ = -maxSpeed_;
    else if (Is(input, "SetSpeed")) speed_ = maxSpeed_ * std::clamp(value.AsFloat(), 0.f, 1.f);
    else return BrushEntity::AcceptInput(input, activator, caller, value, outputId);
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    BrushEntity::SaveFields(out);
    out.SetVector("rotateaxis", axis_);
    out.SetFloat("rotatemax", maxSpeed_);
    out.SetFloat("rotatespeed", speed_);
  }

  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!BrushEntity::RestoreFields(in)) return false;
    axis_ = in.Vector("rotateaxis", axis_);
    maxSpeed_ = in.Float("rotatemax", maxSpeed_);
    speed_ = in.Float("rotatespeed", speed_);
    last_ = world_.Now();
    return true;
  }

 private:
  Vec3 axis_;
  float maxSpeed_ = 100.f, speed_ = 0.f;
  double last_ = 0.0;
};

}  // namespace

void RegisterBrushEntities(EntityWorld& world, const BrushHost* host) {
  auto plain = [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<BrushEntity>(w, id, c, host);
  };
  for (const char* c : {"func_illusionary", "func_wall", "func_lod", "func_monitor", "func_reflective_glass",
                        "func_physbox", "func_tracktrain", "func_train", "func_tanktrain", "func_conveyor",
                        "func_guntarget", "func_platrot", "func_plat", "func_pushable", "func_water_analog"})
    world.Register(c, plain);
  world.Register("func_door", [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FuncDoor>(w, id, c, host, false);
  });
  world.Register("func_water", [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FuncDoor>(w, id, c, host, false);
  });
  world.Register("func_door_rotating",
                 [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<FuncDoor>(w, id, c, host, true);
                 });
  world.Register("func_button", [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FuncButton>(w, id, c, host, false);
  });
  world.Register("func_rot_button", [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FuncButton>(w, id, c, host, true);
  });
  world.Register("func_movelinear", [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FuncMoveLinear>(w, id, c, host);
  });
  for (const char* c : {"func_brush", "func_wall_toggle"})
    world.Register(c, [host](EntityWorld& w, int id, const std::string& cl) -> std::unique_ptr<Entity> {
      return std::make_unique<FuncBrush>(w, id, cl, host);
    });
  for (const char* c : {"func_breakable", "func_breakable_surf"})
    world.Register(c, [host](EntityWorld& w, int id, const std::string& cl) -> std::unique_ptr<Entity> {
      return std::make_unique<FuncBreakable>(w, id, cl, host);
    });
  world.Register("func_rotating", [host](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FuncRotating>(w, id, c, host);
  });
}

}  // namespace xs::io
