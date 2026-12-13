// xsource: dynamic prop/ragdoll physics state as a Source field block.
// The block is an entity-like record named xs_physics_state; it carries every
// prop's transform/velocity and every ragdoll body's transform/velocity.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <string>
#include <vector>

#include "phys_props.hpp"
#include "source_sav.hpp"

namespace xs::demo {

inline void SavePhysicsStateEntity(const PhysProps::PhysicsSnapshot& s, sav::SourceEntity& e) {
  e.table.classname = "xs_physics_state";
  e.data.blockName = "Entity";
  e.data.SetInt("prop_count", (int)s.props.size());
  for (size_t i = 0; i < s.props.size(); i++) {
    const auto& p = s.props[i];
    const std::string n = "prop_" + std::to_string(i) + "_";
    e.data.SetBool(n + "valid", p.valid);
    e.data.SetVector(n + "pos", p.position);
    e.data.SetFloat(n + "rot_x", p.rotation.x);
    e.data.SetFloat(n + "rot_y", p.rotation.y);
    e.data.SetFloat(n + "rot_z", p.rotation.z);
    e.data.SetFloat(n + "rot_w", p.rotation.w);
    e.data.SetVector(n + "lin", p.linear);
    e.data.SetVector(n + "ang", p.angular);
    e.data.SetVector(n + "spawn", p.spawn);
    e.data.SetString(n + "name", p.name);
  }
  e.data.SetInt("ragdoll_count", (int)s.ragdolls.size());
  for (size_t i = 0; i < s.ragdolls.size(); i++) {
    const auto& bodies = s.ragdolls[i];
    const std::string n = "ragdoll_" + std::to_string(i) + "_";
    e.data.SetInt(n + "body_count", (int)bodies.size());
    for (size_t b = 0; b < bodies.size(); b++) {
      const auto& bs = bodies[b];
      const std::string m = n + "body_" + std::to_string(b) + "_";
      e.data.SetBool(m + "valid", bs.valid);
      e.data.SetVector(m + "pos", bs.position);
      e.data.SetFloat(m + "rot_x", bs.rotation.x);
      e.data.SetFloat(m + "rot_y", bs.rotation.y);
      e.data.SetFloat(m + "rot_z", bs.rotation.z);
      e.data.SetFloat(m + "rot_w", bs.rotation.w);
      e.data.SetVector(m + "lin", bs.linear);
      e.data.SetVector(m + "ang", bs.angular);
    }
  }
  e.data.SetInt("constraint_count", (int)s.constraints.size());
  for (size_t i = 0; i < s.constraints.size(); i++) {
    const auto& c = s.constraints[i];
    const std::string n = "constraint_" + std::to_string(i) + "_";
    e.data.SetString(n + "class", c.classname);
    e.data.SetString(n + "attach1", c.attach1);
    e.data.SetString(n + "attach2", c.attach2);
    e.data.SetInt(n + "type", (int)c.type);
    e.data.SetVector(n + "anchor", c.anchor);
    e.data.SetVector(n + "anchorb", c.anchorB);
    e.data.SetVector(n + "axis", c.axis);
    e.data.SetFloat(n + "frame_x", c.frame.x);
    e.data.SetFloat(n + "frame_y", c.frame.y);
    e.data.SetFloat(n + "frame_z", c.frame.z);
    e.data.SetFloat(n + "frame_w", c.frame.w);
    e.data.SetBool(n + "limit", c.enableLimit);
    e.data.SetBool(n + "motor", c.enableMotor);
    e.data.SetBool(n + "collide", c.collideConnected);
    e.data.SetBool(n + "cone", c.enableCone);
    e.data.SetBool(n + "twist", c.enableTwist);
    e.data.SetFloat(n + "lower", c.lowerLimit);
    e.data.SetFloat(n + "upper", c.upperLimit);
    e.data.SetFloat(n + "motorspeed", c.motorSpeed);
    e.data.SetFloat(n + "motorforce", c.maxMotorForce);
    e.data.SetFloat(n + "minlength", c.minLength);
    e.data.SetFloat(n + "maxlength", c.maxLength);
    e.data.SetFloat(n + "forcelimit", c.forceLimit);
    e.data.SetFloat(n + "torquelimit", c.torqueLimit);
    e.data.SetFloat(n + "friction", c.friction);
    e.data.SetFloat(n + "coneangle", c.coneAngle);
    e.data.SetFloat(n + "twistlower", c.twistLower);
    e.data.SetFloat(n + "twistupper", c.twistUpper);
    e.data.SetFloat(n + "current", c.current);
    e.data.SetBool(n + "broken", c.broken);
    e.data.SetBool(n + "valid", c.valid);
  }
}

inline bool LoadPhysicsStateEntity(const sav::SourceEntity& e, PhysProps::PhysicsSnapshot& s) {
  if (e.table.classname != "xs_physics_state") return false;
  s.props.clear();
  const int np = e.data.Int("prop_count");
  for (int i = 0; i < np; i++) {
    const std::string n = "prop_" + std::to_string(i) + "_";
    PhysProps::PropSnapshot p;
    p.valid = e.data.Bool(n + "valid");
    p.position = e.data.Vector(n + "pos");
    p.rotation.x = e.data.Float(n + "rot_x");
    p.rotation.y = e.data.Float(n + "rot_y");
    p.rotation.z = e.data.Float(n + "rot_z");
    p.rotation.w = e.data.Float(n + "rot_w", 1.f);
    p.linear = e.data.Vector(n + "lin");
    p.angular = e.data.Vector(n + "ang");
    p.spawn = e.data.Vector(n + "spawn");
    p.name = e.data.String(n + "name");
    s.props.push_back(std::move(p));
  }
  s.ragdolls.clear();
  const int nr = e.data.Int("ragdoll_count");
  for (int i = 0; i < nr; i++) {
    const std::string n = "ragdoll_" + std::to_string(i) + "_";
    const int nb = e.data.Int(n + "body_count");
    std::vector<PhysProps::RagdollBodySnapshot> bodies;
    for (int b = 0; b < nb; b++) {
      const std::string m = n + "body_" + std::to_string(b) + "_";
      PhysProps::RagdollBodySnapshot bs;
      bs.valid = e.data.Bool(m + "valid");
      bs.position = e.data.Vector(m + "pos");
      bs.rotation.x = e.data.Float(m + "rot_x");
      bs.rotation.y = e.data.Float(m + "rot_y");
      bs.rotation.z = e.data.Float(m + "rot_z");
      bs.rotation.w = e.data.Float(m + "rot_w", 1.f);
      bs.linear = e.data.Vector(m + "lin");
      bs.angular = e.data.Vector(m + "ang");
      bodies.push_back(std::move(bs));
    }
    s.ragdolls.push_back(std::move(bodies));
  }
  s.constraints.clear();
  const int nc = e.data.Int("constraint_count");
  for (int i = 0; i < nc; i++) {
    const std::string n = "constraint_" + std::to_string(i) + "_";
    PhysProps::ConstraintSnapshot c;
    c.classname = e.data.String(n + "class");
    c.attach1 = e.data.String(n + "attach1");
    c.attach2 = e.data.String(n + "attach2");
    c.type = (xs::phys::ConstraintType)e.data.Int(n + "type");
    c.anchor = e.data.Vector(n + "anchor");
    c.anchorB = e.data.Vector(n + "anchorb");
    c.axis = e.data.Vector(n + "axis");
    c.frame.x = e.data.Float(n + "frame_x");
    c.frame.y = e.data.Float(n + "frame_y");
    c.frame.z = e.data.Float(n + "frame_z");
    c.frame.w = e.data.Float(n + "frame_w", 1.f);
    c.enableLimit = e.data.Bool(n + "limit");
    c.enableMotor = e.data.Bool(n + "motor");
    c.collideConnected = e.data.Bool(n + "collide");
    c.enableCone = e.data.Bool(n + "cone");
    c.enableTwist = e.data.Bool(n + "twist");
    c.lowerLimit = e.data.Float(n + "lower");
    c.upperLimit = e.data.Float(n + "upper");
    c.motorSpeed = e.data.Float(n + "motorspeed");
    c.maxMotorForce = e.data.Float(n + "motorforce");
    c.minLength = e.data.Float(n + "minlength");
    c.maxLength = e.data.Float(n + "maxlength");
    c.forceLimit = e.data.Float(n + "forcelimit");
    c.torqueLimit = e.data.Float(n + "torquelimit");
    c.friction = e.data.Float(n + "friction");
    c.coneAngle = e.data.Float(n + "coneangle");
    c.twistLower = e.data.Float(n + "twistlower");
    c.twistUpper = e.data.Float(n + "twistupper");
    c.current = e.data.Float(n + "current");
    c.broken = e.data.Bool(n + "broken");
    c.valid = e.data.Bool(n + "valid");
    s.constraints.push_back(std::move(c));
  }
  return true;
}

}  // namespace xs::demo
