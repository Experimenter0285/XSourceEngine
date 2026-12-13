// xsource: quoted key/value entity block parser (Source syntax)
// Written from scratch. Handles Source's \n, \", \\ escapes; GoldSrc leaves
// values as-is (they never contain escapes). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdio>
#include <string>
#include <vector>

namespace xs {

struct EntityKVPair {
  std::string key;
  std::string value;
};

struct Entity {
  std::vector<EntityKVPair> pairs;

  const std::string* Get(const char* key) const {
    for (const auto& p : pairs)
      if (p.key == key) return &p.value;
    return nullptr;
  }
  const std::string* GetClassname() const { return Get("classname"); }
};

// Parses the raw entity/def string (both engines store almost the same
// "{ key "value" ... }" blocks; Source additionally escapes \n inside values).
std::vector<Entity> ParseEntityBlock(const std::string& text);

// The Source spawn rules (game rules find a player start, then the game's
// EntSelectSpawnPoint): an info_player_start with the Master spawn flag (1,
// the Hammer checkbox) wins, else the first info_player_start in map order,
// else the first info_player_deathmatch. Copies the found entity's fields out
// (ParseEntityBlock returns a temporary vector, so a pointer kept after a
// loop over it would dangle). Returns false when the map has neither class.
inline bool PickSpawnEntity(const std::vector<Entity>& ents, Entity& out) {
  const Entity* start = nullptr;
  const Entity* master = nullptr;
  const Entity* deathmatch = nullptr;
  for (const Entity& e : ents) {
    const std::string* cls = e.GetClassname();
    if (!cls || cls->empty()) continue;
    if (*cls == "info_player_start") {
      if (!master) {
        const std::string* sf = e.Get("spawnflags");
        int flags = 0;
        if (sf) std::sscanf(sf->c_str(), "%d", &flags);
        if (flags & 1) master = &e;
      }
      if (!start) start = &e;
    } else if (*cls == "info_player_deathmatch" && !deathmatch) {
      deathmatch = &e;
    }
  }
  const Entity* pick = master ? master : (start ? start : deathmatch);
  if (!pick) return false;
  out = *pick;
  return true;
}

} // namespace xs
