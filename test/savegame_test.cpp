// Save/load round-trip tests for the weapon state: owned weapons, active and
// last selection, clips, reserve/ammo pool, and NPC weapon/health/burning.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "savegame.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

using xs::demo::SaveFile;
using xs::demo::SerializeSave;
using xs::demo::ParseSave;
using xs::demo::SerializeSourceSav;
using xs::demo::ParseSourceSav;
using xs::demo::WeaponDef;
using xs::demo::Weapons;

WeaponDef Def(const char* cls, int clip, const char* ammo, const char* ammo2 = "None") {
  WeaponDef d;
  d.cls = cls;
  d.clip = clip;
  d.ammo = ammo;
  d.ammo2 = ammo2;
  xs::demo::ApplyBehaviour(d);
  return d;
}

void TestRoundTrip() {
  std::vector<WeaponDef> defs = {Def("weapon_crowbar", -1, "None"),
                                 Def("weapon_pistol", 18, "Pistol"),
                                 Def("weapon_smg1", 45, "SMG1", "SMG1_Grenade"),
                                 Def("weapon_ar2", 30, "AR2")};
  Weapons w;
  w.SetDefinitionsForTest(defs);
  w.GiveWeapon("weapon_pistol", 12, 90, true);
  w.GiveWeapon("weapon_smg1", 31, 120, true);
  w.GiveWeapon("weapon_ar2", 7, 20, true);
  // make SMG1 current and give the NPC a state worth checking
  w.GiveWeapon("weapon_smg1", 31, 120, true);
  w.SetSecondaryAmmo("weapon_smg1", 2);
  xs::demo::WeaponEvents ev;
  w.Update(1.f, false, false, false, ev);  // finish the switch into SMG1
  w.Update(1.f, false, false, false, ev);
  w.RevokeWeapon("weapon_crowbar");  // an unowned state to verify the round-trip

  SaveFile s;
  s.map = "testroom_v20";
  s.health = 73;
  s.weapons = w.Snapshot();
  xs::npc::Agent a;
  a.name = "npc_weapon_0";
  a.weapon = "weapon_ar2";
  a.health = 57.f;
  a.feet = xs::Vec3(-29.f, 11.f, 110.f);
  a.eye = xs::Vec3(-29.f, 11.f, 146.f);
  a.clip = 6;
  a.reserve = 30;
  a.ammo2 = 2;
  a.burning = true;
  s.npcs.push_back(a);

  const std::string text = SerializeSave(s);
  SaveFile back;
  CHECK(ParseSave(text, back), "parse serialized save");
  CHECK(back.map == "testroom_v20", "map round-trips");
  CHECK(back.health == 73, "player health round-trips");
  CHECK(back.weapons.current == "weapon_smg1", "active weapon round-trips");
  CHECK(back.npcs.size() == 1, "NPC count round-trips");
  CHECK(back.npcs[0].weapon == "weapon_ar2" && std::fabs(back.npcs[0].health - 57.f) < 0.01f,
        "NPC weapon/health round-trip");
  CHECK(back.npcs[0].burning, "NPC burning round-trip");
  CHECK(back.npcs[0].clip == 6 && back.npcs[0].reserve == 30 && back.npcs[0].ammo2 == 2,
        "NPC clip/reserve/ammo2 round-trip");

  const std::string sav = SerializeSourceSav(s);
  CHECK(sav.size() > 12 && sav[0] == 'J' && sav[1] == 'S' && sav[2] == 'A' && sav[3] == 'V',
        "source .sav JSAV magic");
  SaveFile sourceBack;
  CHECK(ParseSourceSav(sav, sourceBack), "parse source-format .sav");
  CHECK(sourceBack.weapons.current == "weapon_smg1" && sourceBack.npcs.size() == 1,
        "source .sav carries the weapon/NPC state");
  CHECK(!ParseSourceSav("JSAV", sourceBack), "truncated .sav rejected");

  Weapons restored;
  restored.SetDefinitionsForTest(defs);
  CHECK(restored.Restore(back.weapons), "restore weapon state");
  CHECK(restored.Current() && restored.Current()->cls == "weapon_smg1", "current weapon restored");
  CHECK(restored.ClipOf("weapon_pistol") == 12, "pistol clip restored");
  CHECK(restored.ClipOf("weapon_smg1") == 31, "SMG1 clip restored");
  CHECK(restored.ClipOf("weapon_ar2") == 7, "AR2 clip restored");
  CHECK(restored.ReserveOf("weapon_smg1") == 120, "SMG1 reserve restored");
  CHECK(restored.HudSecondary() == 2, "SMG1 secondary ammo restored");
  CHECK(restored.Owns(restored.IndexOf("weapon_ar2")), "owned AR2 restored");
  CHECK(!restored.Owns(restored.IndexOf("weapon_crowbar")), "crowbar stayed unowned");
}

void TestEmptyAndMalformed() {
  SaveFile s;
  CHECK(!ParseSave("", s), "empty save rejected");
  CHECK(!ParseSave("not a save\n", s), "wrong header rejected");
  CHECK(ParseSave("XS_SAVE 1\nmap test\n", s), "minimal save accepted");
  CHECK(s.map == "test", "minimal map parsed");
  CHECK(s.health == 100, "default health");
}

}  // namespace

int main() {
  TestRoundTrip();
  TestEmptyAndMalformed();
  if (g_fail == 0) std::printf("savegame tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
