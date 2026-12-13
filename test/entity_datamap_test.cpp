// Entity datamap + native JSAV/VALV round-trip tests: field descriptors,
// EntityWorld -> SourceSaveGame/ETABLE, key/output restoration and a full
// bytes -> entities restore.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "entity_save.hpp"
#include "player_save.hpp"
#include "physics_save.hpp"
#include "source_sav.hpp"
#include "xsource/brush_entities.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

using xs::demo::sav::SourceEntity;
using xs::demo::sav::SourceSaveGame;
using xs::io::Entity;
using xs::io::EntityWorld;

void TestDataMap() {
  struct Obj {
    int i = 0;
    float f = 0.f;
    double d = 0.0;
    bool b = false;
    std::string s;
    xs::Vec3 v;
  };
  xs::datamap::DataMap map;
  map.Int("i", offsetof(Obj, i));
  map.Float("f", offsetof(Obj, f));
  map.Double("d", offsetof(Obj, d));
  map.Bool("b", offsetof(Obj, b));
  map.String("s", offsetof(Obj, s));
  map.Vector("v", offsetof(Obj, v));
  CHECK(map.Fields().size() == 6, "six field descriptors");

  Obj a;
  a.i = -42;
  a.f = 2.5f;
  a.d = 12.25;
  a.b = true;
  a.s = "entity";
  a.v = xs::Vec3(1, -2, 3);
  xs::datamap::FieldBlock block;
  CHECK(map.Save(&a, block), "datamap saves");
  CHECK(block.blockName == "Block", "block name");
  CHECK(block.Int("i") == -42, "int field");
  CHECK(std::fabs(block.Float("f") - 2.5f) < 0.001f, "float field");
  CHECK(std::fabs(block.Double("d") - 12.25) < 0.001, "double field");
  CHECK(block.Bool("b"), "bool field");
  CHECK(block.String("s") == "entity", "string field");
  CHECK((block.Vector("v") - xs::Vec3(1, -2, 3)).Length() < 0.001f, "vector field");

  Obj b;
  CHECK(map.Load(&b, block), "datamap restores");
  CHECK(b.i == -42 && std::fabs(b.f - 2.5f) < 0.001f, "int/float restored");
  CHECK(std::fabs(b.d - 12.25) < 0.001 && b.b && b.s == "entity", "other fields restored");
  CHECK((b.v - a.v).Length() < 0.001f, "vector restored");

  Obj c;
  c.i = 7;
  CHECK(map.Load(&c, xs::datamap::FieldBlock{}), "missing fields keep current values");
  CHECK(c.i == 7, "missing int kept");
}

void TestEntityWorldRoundTrip() {
  EntityWorld src;
  xs::io::RegisterLogicEntities(src);
  src.SetNow(10.0);
  src.Spawn("worldspawn", {});
  src.Spawn("logic_relay", {{"targetname", "relay1"},
                            {"StartDisabled", "1"},
                            {"OnTrigger", "door,Open,,0.25,-1"}});
  const int propId = src.Spawn("prop_physics", {{"targetname", "crate"},
                                                {"origin", "1 2 3"},
                                                {"angles", "0 90 0"},
                                                {"model", "models/props_junk/wood_crate001a.mdl"},
                                                {"health", "75"},
                                                {"spawnflags", "4"}});
  Entity* prop = src.Get(propId);
  CHECK(prop != nullptr, "prop spawned");
  if (prop) prop->SetNextThink(12.5);

  SourceSaveGame save;
  xs::demo::SaveEntityWorld(src, save);
  CHECK(save.entities.size() == 3, "three ETABLE entities");
  CHECK(save.entities[2].table.classname == "prop_physics", "prop class in ETABLE");
  CHECK(save.entities[1].table.classname == "logic_relay", "relay class in ETABLE");
  CHECK(save.entities[2].data.String("targetname") == "crate", "targetname field");
  CHECK(save.entities[2].data.Int("id") == propId, "entity id field");

  std::string err;
  const std::string bytes = xs::demo::SaveEntityWorldBytes(src, &err);
  CHECK(!bytes.empty(), "world serializes to JSAV/VALV bytes");
  CHECK(bytes.size() > 4 && bytes.compare(0, 4, "JSAV") == 0, "JSAV header");

  // Reparse the container itself and confirm ETABLE/data are present.
  SourceSaveGame parsed;
  CHECK(xs::demo::sav::ParseSaveGame(
            std::vector<uint8_t>(bytes.begin(), bytes.end()), parsed, &err),
        "JSAV/VALV parses back");
  CHECK(parsed.entities.size() == 3 && parsed.tableEntries == 3, "parsed ETABLE count");
  CHECK(parsed.entities[2].table.classname == "prop_physics", "parsed classname");

  EntityWorld dst;
  xs::io::RegisterLogicEntities(dst);
  CHECK(xs::demo::LoadEntityWorldBytes(dst, bytes, &err), "world restores from bytes");
  CHECK(dst.Count() == 3, "restored entity count");
  CHECK(dst.Get(2) && dst.Get(2)->ClassName() == "prop_physics", "restored prop class");
  CHECK(dst.Get(2) && dst.Get(2)->Name() == "crate", "restored targetname");
  CHECK(dst.Get(2) && dst.Get(2)->Key("origin") == "1 2 3", "restored origin key");
  CHECK(dst.Get(2) && dst.Get(2)->Key("health") == "75", "restored health key");
  CHECK(dst.Get(2) && dst.Get(2)->SpawnFlags() == 4, "restored spawnflags");
  CHECK(dst.Get(2) && std::fabs(dst.Get(2)->NextThink() - 12.5) < 0.001, "restored nextthink");
  CHECK(dst.Get(1) && dst.Get(1)->Key("StartDisabled") == "1", "restored relay key");
  CHECK(dst.Get(1) && dst.Get(1)->FindOutput("OnTrigger") != nullptr, "restored output");
  if (dst.Get(1)) {
    const auto* out = dst.Get(1)->FindOutput("OnTrigger");
    CHECK(out && out->Actions().size() == 1, "restored output action count");
    if (out && !out->Actions().empty()) {
      CHECK(out->Actions()[0].target == "door" && out->Actions()[0].input == "Open",
            "restored output target/input");
      CHECK(std::fabs(out->Actions()[0].delay - 0.25f) < 0.001f, "restored output delay");
    }
  }
}

void TestDerivedEntityFields() {
  xs::io::BrushHost host;
  host.modelBounds = [](int, xs::Vec3& mn, xs::Vec3& mx) {
    mn = xs::Vec3(-10, -10, 0);
    mx = xs::Vec3(10, 10, 20);
    return true;
  };
  host.emitSound = [](int, const std::string&, const xs::Vec3&) {};

  EntityWorld src;
  xs::io::RegisterLogicEntities(src);
  xs::io::RegisterBrushEntities(src, &host);
  src.SetNow(0.0);
  const int timerId = src.Spawn("logic_timer", {{"targetname", "timer"},
                                                {"RefireTime", "2"},
                                                {"StartDisabled", "0"}});
  const int counterId = src.Spawn("math_counter", {{"targetname", "counter"},
                                                   {"startvalue", "0"},
                                                   {"min", "0"},
                                                   {"max", "100"}});
  const int rotateId = src.Spawn("func_rotating", {{"targetname", "fan"},
                                                   {"model", "*1"},
                                                   {"origin", "0 0 0"},
                                                   {"maxspeed", "90"},
                                                   {"spawnflags", "1"}});
  const int brushId = src.Spawn("func_brush", {{"targetname", "brush"},
                                               {"model", "*1"},
                                               {"origin", "0 0 0"},
                                               {"Solidity", "0"}});
  const int linearId = src.Spawn("func_movelinear", {{"targetname", "linear"},
                                                     {"model", "*1"},
                                                     {"origin", "0 0 0"},
                                                     {"movedir", "1 0 0"},
                                                     {"MoveDistance", "100"},
                                                     {"speed", "50"}});
  const int doorId = src.Spawn("func_door", {{"targetname", "door"},
                                             {"model", "*1"},
                                             {"origin", "0 0 0"},
                                             {"movedir", "1 0 0"},
                                             {"speed", "10"},
                                             {"wait", "2"},
                                             {"lip", "0"}});
  CHECK(timerId == 0 && counterId == 1 && rotateId == 2, "derived entity ids");
  CHECK(src.Get(timerId) && src.Get(counterId) && src.Get(rotateId), "derived entities spawned");

  src.InputTo(timerId, "Disable", xs::io::Variant::Void(), 0, 0);
  src.InputTo(counterId, "Add", xs::io::Variant::Float(7), 0, 0);
  src.InputTo(brushId, "Disable", xs::io::Variant::Void(), 0, 0);
  src.InputTo(linearId, "Open", xs::io::Variant::Void(), 0, 0);
  src.InputTo(doorId, "Open", xs::io::Variant::Void(), 0, 0);
  src.InputTo(rotateId, "Start", xs::io::Variant::Void(), 0, 0);
  src.Update(0.1);
  src.Update(0.2);
  src.Update(0.3);
  CHECK(src.Get(counterId)->ClassName() == "math_counter", "counter class");
  xs::datamap::FieldBlock srcFields[6];
  const int ids[6] = {timerId, counterId, rotateId, brushId, linearId, doorId};
  for (int i = 0; i < 6; i++) src.Get(ids[i])->SaveFields(srcFields[i]);
  CHECK(std::fabs(srcFields[1].Float("counter_value") - 7.f) < 0.001f, "counter runtime value");
  CHECK(!srcFields[3].Bool("funcbrushon") && !srcFields[3].Bool("drawn"), "brush hidden state");
  CHECK(srcFields[4].Bool("moving"), "linear mover moving");
  CHECK(srcFields[5].Bool("moving"), "door moving");
  CHECK(srcFields[2].Vector("angles").Length() > 0.001f, "rotating mover has an angle");

  SourceSaveGame save;
  xs::demo::SaveEntityWorld(src, save);
  CHECK(save.entities.size() >= 6, "derived entities saved");
  std::string err;
  const std::string bytes = xs::demo::SaveEntityWorldBytes(src, &err);
  CHECK(!bytes.empty(), "derived entity save serializes");

  EntityWorld dst;
  xs::io::RegisterLogicEntities(dst);
  xs::io::RegisterBrushEntities(dst, &host);
  CHECK(xs::demo::LoadEntityWorldBytes(dst, bytes, &err), "derived entities restore");
  CHECK(dst.Count() == src.Count(), "derived entity count");
  xs::datamap::FieldBlock dstFields[6];
  for (int i = 0; i < 6; i++) dst.Get(ids[i])->SaveFields(dstFields[i]);
  CHECK(std::fabs(dstFields[1].Float("counter_value") - 7.f) < 0.001f,
        "counter value round-trip");
  CHECK(!dstFields[3].Bool("funcbrushon") && !dstFields[3].Bool("drawn"),
        "brush hidden round-trip");
  CHECK(dstFields[4].Bool("moving"), "linear mover round-trip");
  CHECK(dstFields[5].Bool("moving"), "door mover round-trip");
  CHECK((dstFields[2].Vector("angles") - srcFields[2].Vector("angles")).Length() < 0.01f,
        "rotating angle round-trip");
  CHECK(dstFields[0].Double("nextthink") > 1e299, "timer disabled/nextthink round-trip");
}

void TestPlayerWeaponNpcFields() {
  xs::demo::SaveFile sf;
  sf.map = "testroom_v20";
  sf.weapons.current = "weapon_smg1";
  sf.weapons.last = "weapon_pistol";
  sf.weapons.owned = {{"weapon_smg1", true}, {"weapon_pistol", true}, {"weapon_ar2", false}};
  sf.weapons.clips = {{"weapon_smg1", 31}, {"weapon_pistol", 12}, {"weapon_ar2", 0}};
  sf.weapons.ammo = {{"SMG1", 120}, {"Pistol", 90}};
  xs::npc::Agent a;
  a.name = "Alyx";
  a.weapon = "weapon_smg1";
  a.model = "models/alyx.mdl";
  a.health = 87.f;
  a.feet = xs::Vec3(1, 2, 3);
  a.eye = xs::Vec3(1, 2, 39);
  a.clip = 5;
  a.reserve = 40;
  a.ammo2 = 2;
  a.dead = true;
  a.burning = false;
  a.squad = 1;
  a.schedule = 7;
  a.task = 5;
  a.bodyYaw = 42.f;
  sf.npcs.push_back(a);

  xs::demo::PlayerRuntime pr;
  pr.health = 73;
  pr.dead = false;
  pr.hasSuit = true;
  pr.auxPower = 44.5f;
  pr.yaw = 123.f;
  pr.pitch = -7.f;
  pr.feet = xs::Vec3(10, 20, 30);
  pr.velocity = xs::Vec3(4, 5, 6);
  xs::demo::sav::SourceEntity e;
  xs::demo::SavePlayerStateEntity(sf, pr, e);
  CHECK(e.table.classname == "xs_player_state", "player state classname");
  CHECK(e.data.Int("health") == 73 && e.data.Bool("has_suit"), "player primitives");
  CHECK(e.data.Int("weapon_count") == 3, "weapon count field");
  CHECK(e.data.Int("ammo_count") == 2, "ammo count field");
  CHECK(e.data.Int("npc_count") == 1, "npc count field");

  xs::demo::sav::SourceSaveGame out;
  out.entities.push_back(e);
  std::vector<uint8_t> bytes;
  std::string err;
  CHECK(xs::demo::sav::WriteSaveGame(out, bytes, &err), "player fields serialize");
  xs::demo::sav::SourceSaveGame parsed;
  CHECK(xs::demo::sav::ParseSaveGame(bytes, parsed, &err), "player fields parse");
  CHECK(parsed.entities.size() == 1, "player entity parsed");
  xs::demo::SaveFile back;
  xs::demo::PlayerRuntime pr2;
  CHECK(xs::demo::LoadPlayerStateEntity(parsed.entities[0], back, pr2), "player fields restore");
  CHECK(back.map == "testroom_v20" && back.weapons.current == "weapon_smg1", "map/current weapon");
  CHECK(back.weapons.ammo["SMG1"] == 120, "ammo pool");
  CHECK(back.weapons.clips.size() == 3 && back.weapons.clips[0].second == 31, "clip state");
  CHECK(back.npcs.size() == 1 && back.npcs[0].name == "Alyx", "NPC name");
  CHECK(std::fabs(back.npcs[0].health - 87.f) < 0.001f && back.npcs[0].dead, "NPC health/dead");
  CHECK(std::fabs(pr2.health - 73.f) < 0.001f && pr2.hasSuit && std::fabs(pr2.auxPower - 44.5f) < 0.001f,
        "player runtime");
  CHECK((pr2.feet - pr.feet).Length() < 0.001f && (pr2.velocity - pr.velocity).Length() < 0.001f,
        "player feet/velocity");
}

void TestPhysicsStateFields() {
  xs::demo::PhysProps::PhysicsSnapshot in;
  xs::demo::PhysProps::PropSnapshot p0;
  p0.valid = true;
  p0.position = xs::Vec3(1, 2, 3);
  p0.rotation = xs::phys::PhysQuat{0.1f, 0.2f, 0.3f, 0.9f};
  p0.linear = xs::Vec3(4, 5, 6);
  p0.angular = xs::Vec3(0.1f, 0.2f, 0.3f);
  p0.spawn = xs::Vec3(7, 8, 9);
  p0.name = "crate";
  in.props.push_back(p0);
  xs::demo::PhysProps::PropSnapshot p1;
  p1.valid = false;
  p1.name = "gone";
  in.props.push_back(p1);
  std::vector<xs::demo::PhysProps::RagdollBodySnapshot> doll;
  xs::demo::PhysProps::RagdollBodySnapshot b0;
  b0.valid = true;
  b0.position = xs::Vec3(10, 11, 12);
  b0.rotation = xs::phys::PhysQuat{0.f, 0.f, 0.f, 1.f};
  b0.linear = xs::Vec3(1, 0, 0);
  doll.push_back(b0);
  in.ragdolls.push_back(doll);
  xs::demo::PhysProps::ConstraintSnapshot c;
  c.classname = "phys_hinge";
  c.attach1 = "crate";
  c.attach2 = "door";
  c.type = xs::phys::ConstraintType::Hinge;
  c.anchor = xs::Vec3(0.5f, 0.5f, 0.5f);
  c.anchorB = xs::Vec3(1, 1, 1);
  c.axis = xs::Vec3(0, 0, 1);
  c.enableLimit = true;
  c.lowerLimit = -0.5f;
  c.upperLimit = 0.5f;
  c.forceLimit = 100.f;
  c.torqueLimit = 20.f;
  c.friction = 2.f;
  c.current = 0.25f;
  c.valid = true;
  in.constraints.push_back(c);

  xs::demo::sav::SourceEntity e;
  xs::demo::SavePhysicsStateEntity(in, e);
  CHECK(e.table.classname == "xs_physics_state", "physics state class");
  CHECK(e.data.Int("prop_count") == 2 && e.data.Int("ragdoll_count") == 1 &&
            e.data.Int("constraint_count") == 1,
        "physics counts");
  xs::demo::PhysProps::PhysicsSnapshot out;
  CHECK(xs::demo::LoadPhysicsStateEntity(e, out), "physics fields restore");
  CHECK(out.props.size() == 2 && out.ragdolls.size() == 1, "physics sizes");
  CHECK(out.props[0].valid && (out.props[0].position - p0.position).Length() < 0.001f,
        "prop position");
  CHECK(std::fabs(out.props[0].rotation.w - 0.9f) < 0.001f && out.props[0].name == "crate",
        "prop rotation/name");
  CHECK((out.props[0].linear - p0.linear).Length() < 0.001f &&
            (out.props[0].angular - p0.angular).Length() < 0.001f,
        "prop velocities");
  CHECK(out.ragdolls[0].size() == 1 && (out.ragdolls[0][0].position - b0.position).Length() < 0.001f,
        "ragdoll body");
  CHECK(out.constraints.size() == 1, "constraint count");
  CHECK(out.constraints[0].classname == "phys_hinge" && out.constraints[0].attach1 == "crate" &&
            out.constraints[0].attach2 == "door",
        "constraint names");
  CHECK(out.constraints[0].type == xs::phys::ConstraintType::Hinge &&
            std::fabs(out.constraints[0].lowerLimit + 0.5f) < 0.001f &&
            std::fabs(out.constraints[0].upperLimit - 0.5f) < 0.001f,
        "constraint limits");
  CHECK(std::fabs(out.constraints[0].current - 0.25f) < 0.001f && out.constraints[0].forceLimit == 100.f,
        "constraint current/force");
}

}  // namespace

int main() {
  TestDataMap();
  TestEntityWorldRoundTrip();
  TestDerivedEntityFields();
  TestPlayerWeaponNpcFields();
  TestPhysicsStateFields();
  if (g_fail == 0) std::printf("entity datamap tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
