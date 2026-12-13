// xsource: bridge between the engine EntityWorld/datamap and the Source
// JSAV/VALV container. Entity fields become ETABLE entries plus entity data
// blocks; restoring rebuilds the world through the registered class factories.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <string>
#include <vector>

#include "source_sav.hpp"
#include "xsource/entity_io.hpp"

namespace xs::demo {

inline void SaveEntityWorld(const xs::io::EntityWorld& world, sav::SourceSaveGame& save) {
  std::vector<xs::io::EntitySaveRecord> records;
  world.SaveEntities(records);
  save.entities.clear();
  save.tableEntries = records.size();
  for (size_t i = 0; i < records.size(); i++) {
    sav::SourceEntity e;
    e.table.id = (int)i;
    e.table.edictindex = (int)i;
    e.table.classname = records[i].classname;
    e.data = records[i].fields;
    save.entities.push_back(std::move(e));
  }
}

inline bool IsPhysicsMapClass(const std::string& cls) {
  return cls == "prop_physics" || cls == "prop_physics_override" ||
         cls == "prop_physics_multiplayer" || cls == "prop_physics_respawnable" ||
         cls == "prop_ragdoll";
}

// skipPhysics: the caller has an existing PhysProps world whose bodies are
// restored by the xs_physics_state snapshot; spawning the map prop entities
// again would duplicate those bodies.
inline void RestoreEntityWorld(xs::io::EntityWorld& world, const sav::SourceSaveGame& save,
                               bool skipPhysics = false) {
  std::vector<xs::io::EntitySaveRecord> records;
  records.reserve(save.entities.size());
  for (const sav::SourceEntity& e : save.entities) {
    // The player/weapon/NPC and physics records are host state, not
    // EntityWorld classes.
    if (e.table.classname == "xs_player_state" || e.table.classname == "xs_physics_state") continue;
    if (skipPhysics && IsPhysicsMapClass(e.table.classname)) continue;
    xs::io::EntitySaveRecord rec;
    rec.classname = e.table.classname;
    if (rec.classname.empty()) rec.classname = e.data.String("classname");
    rec.fields = e.data;
    records.push_back(std::move(rec));
  }
  world.RestoreEntities(records);
}

inline std::string SaveEntityWorldBytes(const xs::io::EntityWorld& world, std::string* err = nullptr) {
  sav::SourceSaveGame save;
  SaveEntityWorld(world, save);
  std::vector<uint8_t> bytes;
  if (!sav::WriteSaveGame(save, bytes, err)) return {};
  return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

inline bool LoadEntityWorldBytes(xs::io::EntityWorld& world, const std::string& bytes,
                                 std::string* err = nullptr) {
  sav::SourceSaveGame save;
  const std::vector<uint8_t> data(bytes.begin(), bytes.end());
  if (!sav::ParseSaveGame(data, save, err)) return false;
  RestoreEntityWorld(world, save);
  return true;
}

}  // namespace xs::demo
