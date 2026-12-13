// xsource: the brush entities of a map ("*N" models): where each one is, whether
// it is drawn and solid, and how it moves. Reproduces Source's CBaseToggle
// movement (LinearMove / AngularMove: constant speed, the move-done callback on
// arrival) and the classes func_door, func_door_rotating, func_button,
// func_rot_button, func_movelinear, func_brush, func_wall_toggle, func_breakable,
// func_rotating, func_illusionary, func_wall. Facts checked against SDK 2013
// game/server/doors.cpp, buttons.cpp, func_movelinear.cpp, modelentities.cpp,
// subs.cpp (CBaseToggle), bmodels.cpp (CFuncRotating); the code is ours. The
// rules are written down in docs/study/brush_entities.md.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <functional>
#include <string>

#include "xsource/entity_io.hpp"
#include "xsource/math.hpp"

namespace xs::io {

// what the brush entities ask of the game
struct BrushHost {
  // the bounds of a "*N" model in its own frame (the BSP model's mins/maxs)
  std::function<bool(int model, Vec3& mins, Vec3& maxs)> modelBounds;
  // a sound from a soundscript name or a wave, at a point
  std::function<void(int entity, const std::string& sound, const Vec3& at)> emitSound;
  // the player's feet (the box's base) for the doors that open away from him
  std::function<bool(Vec3& feet)> playerFeet;
};

// Source's QAngle (pitch, yaw, roll in degrees) to its forward vector (AngleVectors)
Vec3 AngleForward(const Vec3& angles);
// the rotation matrix of an angle set (AngleMatrix): columns forward, left, up
void AngleMatrix(const Vec3& angles, float m[3][3]);

// a brush entity: its model, origin, angles, visibility and solidity; moves
class BrushEntity : public Entity {
 public:
  BrushEntity(EntityWorld& w, int id, std::string cls, const BrushHost* host);
  void Spawn() override;
  void Tick(double now) override;
  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) override;
  void SaveFields(xs::datamap::FieldBlock& out) const override;
  bool RestoreFields(const xs::datamap::FieldBlock& in) override;
  // Push: a velocity an entity maker gives a freshly spawned entity; brush
  // entities are not physics props so this does nothing
  void ApplyVelocity(const Vec3& velocity) override { (void)velocity; }

  int Model() const { return model_; }
  // the pose at the world's current time (a move in progress is interpolated)
  Vec3 Origin() const;
  Vec3 Angles() const;
  Vec3 SpawnAngles() const { return spawnAngles_; }
  bool Drawn() const { return drawn_ && !Removed(); }
  bool IsSolid() const { return solid_ && !Removed(); }
  // rendermode 0 normal, 1..5 / 7..9 blended with renderamt, 10 none
  int RenderMode() const { return renderMode_; }
  float RenderAlpha() const { return renderAmt_ / 255.f; }
  bool Moving() const { return moving_; }
  // the player's +use (FCAP_IMPULSE_USE); false when this class takes no use
  virtual bool PlayerUse(int activator) {
    (void)activator;
    return false;
  }

 protected:
  // CBaseToggle::LinearMove: to dest at speed units per second; MoveDone on arrival
  void LinearMove(const Vec3& dest, float speed);
  // AngularMove: to the angles at speed degrees per second
  void AngularMove(const Vec3& dest, float speed);
  virtual void MoveDone() {}
  void EmitSound(const std::string& sound);
  bool ModelSize(Vec3& size) const;  // the OBB size minus the engine's 1-unit bloat on each side

  const BrushHost* host_;
  int model_ = -1;
  Vec3 origin_, angles_, spawnAngles_;
  bool drawn_ = true, solid_ = true;
  int renderMode_ = 0;
  float renderAmt_ = 255.f;

 private:
  bool moving_ = false, angular_ = false;
  Vec3 from_, to_;
  double moveStart_ = 0.0, moveEnd_ = 0.0;
};

// the toggle states of a mover (TS_AT_TOP ...)
enum class Toggle { AtTop, AtBottom, GoingUp, GoingDown };

// registers the brush classes; host must outlive the world
void RegisterBrushEntities(EntityWorld& world, const BrushHost* host);

}  // namespace xs::io
