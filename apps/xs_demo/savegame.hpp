// xs_demo: the weapon-state part of a save file. The text format stores the
// map, player health, every weapon class's owned/clip state, the ammo pool,
// the active/last weapon, and the NPC combatants' weapon/health/burning state.
// The real Source JSAV/VALV container, token table, ETABLE and typed field
// records live in source_sav.hpp; this file keeps the compact XS payload used
// by the existing save/load commands until the entity graph is wired through.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "npc_weapons.hpp"
#include "weapons.hpp"

namespace xs::demo {

struct SaveFile {
  std::string map;
  int health = 100;
  WeaponSaveState weapons;
  std::vector<npc::Agent> npcs;
};

inline std::string SerializeSave(const SaveFile& s) {
  std::ostringstream o;
  o << "XS_SAVE 1\n";
  o << "map " << s.map << "\n";
  o << "health " << s.health << "\n";
  o << "current " << s.weapons.current << "\n";
  o << "last " << s.weapons.last << "\n";
  for (const auto& [cls, owned] : s.weapons.owned)
    o << "weapon " << cls << ' ' << (owned ? 1 : 0) << ' ' << 0 << "\n";
  // the clips are written separately; the duplicate weapon line above keeps
  // the format easy to extend (the parser takes the last clip value)
  for (const auto& [cls, clip] : s.weapons.clips)
    o << "clip " << cls << ' ' << clip << "\n";
  for (const auto& [ammo, count] : s.weapons.ammo)
    o << "ammo " << ammo << ' ' << count << "\n";
  for (const npc::Agent& a : s.npcs) {
    o << "npc " << a.name << ' ' << a.weapon << ' ' << a.health << ' ' << a.feet.x << ' ' << a.feet.y << ' '
      << a.feet.z << ' ' << a.eye.x << ' ' << a.eye.y << ' ' << a.eye.z << ' ' << a.clip << ' ' << a.reserve
      << ' ' << a.ammo2 << ' ' << (a.dead ? 1 : 0) << ' ' << (a.burning ? 1 : 0) << "\n";
  }
  return o.str();
}

inline bool ParseSave(const std::string& text, SaveFile& s) {
  s = SaveFile{};
  std::istringstream in(text);
  std::string line;
  if (!std::getline(in, line)) return false;
  if (line.rfind("XS_SAVE", 0) != 0) return false;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    std::istringstream ls(line);
    std::string tag;
    ls >> tag;
    if (tag == "map") {
      ls >> s.map;
    } else if (tag == "health") {
      ls >> s.health;
    } else if (tag == "current") {
      ls >> s.weapons.current;
    } else if (tag == "last") {
      ls >> s.weapons.last;
    } else if (tag == "weapon") {
      std::string cls;
      int owned = 0, ignored = 0;
      ls >> cls >> owned >> ignored;
      s.weapons.owned.emplace_back(cls, owned != 0);
      s.weapons.clips.emplace_back(cls, 0);
    } else if (tag == "clip") {
      std::string cls;
      int clip = 0;
      ls >> cls >> clip;
      bool found = false;
      for (auto& p : s.weapons.clips)
        if (p.first == cls) { p.second = clip; found = true; break; }
      if (!found) s.weapons.clips.emplace_back(cls, clip);
    } else if (tag == "ammo") {
      std::string name;
      int count = 0;
      ls >> name >> count;
      s.weapons.ammo[name] = count;
    } else if (tag == "npc") {
      npc::Agent a;
      int dead = 0, burning = 0;
      ls >> a.name >> a.weapon >> a.health >> a.feet.x >> a.feet.y >> a.feet.z >> a.eye.x >> a.eye.y >>
          a.eye.z >> a.clip >> a.reserve >> a.ammo2 >> dead >> burning;
      a.dead = dead != 0;
      a.burning = burning != 0;
      a.maxHealth = 100.f;
      a.reportedDead = a.dead;
      s.npcs.push_back(a);
    }
  }
  return !s.map.empty();
}

// Source save files begin with the "JSAV" magic and a little-endian version
// (the shipped saves use 0x73). The engine's full object graph is not
// reproduced; this minimal JSAV envelope carries the XS weapon/NPC state so a
// `.sav` file still has the Source header and can be round-tripped.
inline std::string SerializeSourceSav(const SaveFile& s) {
  const std::string payload = SerializeSave(s);
  std::string out = "JSAV";
  auto put32 = [&](uint32_t v) {
    for (int i = 0; i < 4; i++) out.push_back((char)((v >> (i * 8)) & 0xFF));
  };
  put32(0x73);
  put32((uint32_t)payload.size());
  out += payload;
  return out;
}

inline bool ParseSourceSav(const std::string& data, SaveFile& s) {
  if (data.size() < 12 || data.compare(0, 4, "JSAV") != 0) return false;
  auto get32 = [&](size_t at) {
    return (uint32_t)(uint8_t)data[at] | ((uint32_t)(uint8_t)data[at + 1] << 8) |
           ((uint32_t)(uint8_t)data[at + 2] << 16) | ((uint32_t)(uint8_t)data[at + 3] << 24);
  };
  const uint32_t version = get32(4);
  if (version == 0) return false;
  const uint32_t size = get32(8);
  if (size > data.size() - 12) return false;
  return ParseSave(data.substr(12, size), s);
}

}  // namespace xs::demo
