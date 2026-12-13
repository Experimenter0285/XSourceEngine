// xsource: player/weapon/NPC state as Source datamap field blocks.
// The runtime values no longer need the opaque XS payload; the old text payload
// is only a compatibility fallback for saves written before build 72.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <string>
#include <vector>

#include "savegame.hpp"
#include "source_sav.hpp"

namespace xs::demo {

struct PlayerRuntime {
  int health = 100;
  bool dead = false;
  bool hasSuit = false;
  float auxPower = 100.f;
  float yaw = 0.f, pitch = 0.f;
  Vec3 feet, velocity;
};

inline const int* FindClip(const WeaponSaveState& w, const std::string& cls) {
  for (const auto& [name, clip] : w.clips)
    if (name == cls) return &clip;
  return nullptr;
}

inline void SavePlayerStateEntity(const SaveFile& s, const PlayerRuntime& r, sav::SourceEntity& e) {
  e.table.classname = "xs_player_state";
  e.data.blockName = "Entity";
  e.data.SetString("map", s.map);
  e.data.SetInt("health", r.health);
  e.data.SetBool("dead", r.dead);
  e.data.SetBool("has_suit", r.hasSuit);
  e.data.SetFloat("aux_power", r.auxPower);
  e.data.SetFloat("yaw", r.yaw);
  e.data.SetFloat("pitch", r.pitch);
  e.data.SetVector("feet", r.feet);
  e.data.SetVector("velocity", r.velocity);
  e.data.SetString("current_weapon", s.weapons.current);
  e.data.SetString("last_weapon", s.weapons.last);

  const int nw = (int)s.weapons.owned.size();
  e.data.SetInt("weapon_count", nw);
  for (int i = 0; i < nw; i++) {
    const auto& [cls, owned] = s.weapons.owned[(size_t)i];
    const std::string p = "weapon_" + std::to_string(i) + "_";
    e.data.SetString(p + "class", cls);
    e.data.SetBool(p + "owned", owned);
    const int* clip = FindClip(s.weapons, cls);
    e.data.SetInt(p + "clip", clip ? *clip : 0);
  }
  int ai = 0;
  for (const auto& [name, count] : s.weapons.ammo) {
    const std::string p = "ammo_" + std::to_string(ai++) + "_";
    e.data.SetString(p + "name", name);
    e.data.SetInt(p + "count", count);
  }
  e.data.SetInt("ammo_count", ai);

  e.data.SetInt("npc_count", (int)s.npcs.size());
  for (size_t i = 0; i < s.npcs.size(); i++) {
    const npc::Agent& a = s.npcs[i];
    const std::string p = "npc_" + std::to_string(i) + "_";
    e.data.SetString(p + "name", a.name);
    e.data.SetString(p + "weapon", a.weapon);
    e.data.SetString(p + "model", a.model);
    e.data.SetFloat(p + "health", a.health);
    e.data.SetFloat(p + "maxhealth", a.maxHealth);
    e.data.SetVector(p + "feet", a.feet);
    e.data.SetVector(p + "eye", a.eye);
    e.data.SetInt(p + "clip", a.clip);
    e.data.SetInt(p + "reserve", a.reserve);
    e.data.SetInt(p + "ammo2", a.ammo2);
    e.data.SetBool(p + "dead", a.dead);
    e.data.SetBool(p + "burning", a.burning);
    e.data.SetInt(p + "squad", a.squad);
    e.data.SetInt(p + "schedule", a.schedule);
    e.data.SetInt(p + "task", a.task);
    e.data.SetFloat(p + "bodyyaw", a.bodyYaw);
  }
}

inline bool LoadPlayerStateEntity(const sav::SourceEntity& e, SaveFile& s, PlayerRuntime& r) {
  if (e.table.classname != "xs_player_state") return false;
  s.map = e.data.String("map");
  r.health = e.data.Int("health", 100);
  r.dead = e.data.Bool("dead");
  r.hasSuit = e.data.Bool("has_suit");
  r.auxPower = e.data.Float("aux_power", 100.f);
  r.yaw = e.data.Float("yaw");
  r.pitch = e.data.Float("pitch");
  r.feet = e.data.Vector("feet");
  r.velocity = e.data.Vector("velocity");
  s.weapons = WeaponSaveState{};
  s.weapons.current = e.data.String("current_weapon");
  s.weapons.last = e.data.String("last_weapon");
  const int nw = std::max(0, e.data.Int("weapon_count"));
  for (int i = 0; i < nw; i++) {
    const std::string p = "weapon_" + std::to_string(i) + "_";
    const std::string cls = e.data.String(p + "class");
    if (cls.empty()) continue;
    s.weapons.owned.emplace_back(cls, e.data.Bool(p + "owned"));
    s.weapons.clips.emplace_back(cls, e.data.Int(p + "clip"));
  }
  const int na = std::max(0, e.data.Int("ammo_count"));
  for (int i = 0; i < na; i++) {
    const std::string p = "ammo_" + std::to_string(i) + "_";
    const std::string name = e.data.String(p + "name");
    if (!name.empty()) s.weapons.ammo[name] = e.data.Int(p + "count");
  }
  s.npcs.clear();
  const int nn = std::max(0, e.data.Int("npc_count"));
  for (int i = 0; i < nn; i++) {
    const std::string p = "npc_" + std::to_string(i) + "_";
    npc::Agent a;
    a.name = e.data.String(p + "name");
    if (a.name.empty()) continue;
    a.weapon = e.data.String(p + "weapon");
    a.model = e.data.String(p + "model");
    a.health = e.data.Float(p + "health", 100.f);
    a.maxHealth = e.data.Float(p + "maxhealth", 100.f);
    a.feet = e.data.Vector(p + "feet");
    a.eye = e.data.Vector(p + "eye");
    a.clip = e.data.Int(p + "clip");
    a.reserve = e.data.Int(p + "reserve");
    a.ammo2 = e.data.Int(p + "ammo2");
    a.dead = e.data.Bool(p + "dead");
    a.burning = e.data.Bool(p + "burning");
    a.squad = e.data.Int(p + "squad", -1);
    a.schedule = e.data.Int(p + "schedule");
    a.task = e.data.Int(p + "task");
    a.bodyYaw = e.data.Float(p + "bodyyaw");
    a.reportedDead = a.dead;
    s.npcs.push_back(std::move(a));
  }
  return true;
}

}  // namespace xs::demo
