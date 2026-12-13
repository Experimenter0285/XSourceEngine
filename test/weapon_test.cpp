// Weapon behaviour tests: the HL2 secondary attacks (SMG1 grenade, AR2 combine
// ball, shotgun double load, crowbar/stunstick swing, crossbow zoom), the
// crossbow's reload-after-every-shot, and the underwater rules. The weapon data
// comes from the game scripts at run time, so the tests install the same
// WeaponDefs ApplyBehaviour builds and step the weapon system directly.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "weapons.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

using xs::demo::WeaponDef;
using xs::demo::WeaponEvents;
using xs::demo::Weapons;

WeaponDef Def(const char* cls, int clip, const char* ammo, const char* ammo2 = "None") {
  WeaponDef d;
  d.cls = cls;
  d.viewModel = "models/weapons/v_test.mdl";
  d.clip = clip;
  d.ammo = ammo;
  d.ammo2 = ammo2;
  xs::demo::ApplyBehaviour(d);
  return d;
}

// step the weapon for a while; `claim` is true while +attack2 is held, and the
// press edge happens on the first frame only
WeaponEvents Run(Weapons& w, float seconds, bool attack1, bool attack2, bool press2, int water = 0) {
  WeaponEvents ev;
  const float dt = 1.f / 60.f;
  for (float t = 0.f; t < seconds; t += dt) {
    const bool p2 = press2 && t == 0.f;
    w.Update(dt, attack1, attack1, false, ev, attack2, water, p2);
    if (ev.fired || ev.firedSecondary || ev.spray) return ev;
  }
  return ev;
}

void TestSMGGrenade() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_smg1", 45, "SMG1", "SMG1_Grenade")});
  w.SetSecondaryAmmo("weapon_smg1", 3);
  const WeaponEvents ev = Run(w, 0.25f, false, true, false);
  CHECK(ev.firedSecondary, "SMG1 secondary fires");
  CHECK(ev.secondaryKind == (int)WeaponDef::Secondary::SmgGrenade, "SMG1 secondary is a grenade");
  CHECK(ev.def && ev.def->cls == "weapon_smg1", "SMG1 secondary reports its weapon");
  CHECK(w.HudSecondary() == 2, "SMG1 grenade ammo went from 3 to 2");
}

void TestAR2Orb() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_ar2", 30, "AR2", "AR2AltFire")});
  w.SetSecondaryAmmo("weapon_ar2", 3);
  WeaponEvents ev;
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);  // press: charge starts
  CHECK(ev.secondaryCharge, "AR2 secondary starts the FIDGET charge");
  CHECK(!ev.firedSecondary, "AR2 orb is delayed, not instant");
  const WeaponEvents ev2 = Run(w, 0.7f, false, false, false);  // charge completes while held is off
  CHECK(ev2.firedSecondary, "AR2 orb leaves after the 0.5 s charge");
  CHECK(ev2.secondaryKind == (int)WeaponDef::Secondary::Ar2Orb, "AR2 secondary is the orb");
  CHECK(w.HudSecondary() == 2, "AR2 alt ammo went from 3 to 2");
}

void TestShotgunDouble() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_shotgun", 6, "Buckshot")});
  w.SetAmmo("weapon_shotgun", 6, 30);
  const WeaponEvents ev = Run(w, 0.25f, false, true, false);
  CHECK(ev.firedSecondary, "shotgun secondary fires");
  CHECK(ev.secondaryKind == (int)WeaponDef::Secondary::ShotgunDouble, "shotgun secondary is the double");
  CHECK(ev.secondaryPellets == 12, "shotgun double has 12 pellets");
  CHECK(w.Clip() == 4, "shotgun double uses two shells");
}

void TestCrossbowZoom() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_crossbow", 1, "XBowBolt")});
  WeaponEvents ev;
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(ev.zoomChanged && ev.zoomed && w.Zoomed(), "crossbow +attack2 zooms in");
  CHECK(std::fabs(w.ZoomFov() - 20.f) < 0.01f, "crossbow scope is 20 degrees");
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(ev.zoomChanged && !ev.zoomed && !w.Zoomed(), "crossbow +attack2 zooms out");
}

void TestMeleeSecondary() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_crowbar", -1, "None")});
  const WeaponEvents ev = Run(w, 0.2f, false, true, false);
  CHECK(ev.firedSecondary && ev.secondaryMelee, "crowbar +attack2 swings");
  CHECK(ev.secondaryKind == (int)WeaponDef::Secondary::Melee, "crowbar secondary is a melee swing");

  Weapons s;
  s.SetDefinitionsForTest({Def("weapon_stunstick", -1, "None")});
  const WeaponEvents ev2 = Run(s, 0.2f, false, true, false);
  CHECK(ev2.firedSecondary && ev2.secondaryMelee, "stunstick is a working melee weapon");
}

void TestCrossbowAutoReload() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_crossbow", 1, "XBowBolt")});
  w.SetAmmo("weapon_crossbow", 1, 10);
  const WeaponEvents ev = Run(w, 0.2f, true, false, false);
  CHECK(ev.fired, "crossbow fires a bolt");
  CHECK(w.Clip() == 0, "crossbow magazine is empty after the bolt");
  // the reload starts once the primary attack sequence is over (nextFire 0.75)
  WeaponEvents reload;
  for (int i = 0; i < 90 && !reload.reloadStart; i++)
    w.Update(1.f / 60.f, false, false, false, reload, false, 0, false);
  CHECK(reload.reloadStart, "crossbow reloads after the shot");
}

void TestShotgunShellReload() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_shotgun", 6, "Buckshot")});
  w.SetAmmo("weapon_shotgun", 0, 6);
  w.SetReloadTime(0, 0.11f);  // the real duration comes from the view model
  bool start = false, end = false;
  int shells = 0;
  WeaponEvents ev;
  for (int i = 0; i < 400; i++) {
    w.Update(1.f / 60.f, false, false, false, ev, false, 0, false);
    if (ev.reloadStart) start = true;
    if (ev.reloadShell) shells++;
    if (ev.reloadEnd) end = true;
    if (end) break;
  }
  CHECK(start, "shotgun reload starts");
  CHECK(shells >= 1, "shotgun reloads one shell per step");
  CHECK(end, "shotgun reload finishes");
  CHECK(w.Clip() == 6, "shotgun reload filled the magazine");
}

void TestUnderwater() {
  Weapons pistol;
  pistol.SetDefinitionsForTest({Def("weapon_pistol", 18, "Pistol")});
  const WeaponEvents ev = Run(pistol, 0.2f, true, false, false, 3);
  CHECK(ev.fired, "pistol fires underwater (m_bFiresUnderwater)");

  Weapons smg;
  smg.SetDefinitionsForTest({Def("weapon_smg1", 45, "SMG1", "SMG1_Grenade")});
  const WeaponEvents ev2 = Run(smg, 0.2f, true, false, false, 3);
  CHECK(!ev2.fired && ev2.dryFire, "SMG1 cannot fire underwater");

  Weapons crossbow;
  crossbow.SetDefinitionsForTest({Def("weapon_crossbow", 1, "XBowBolt")});
  const WeaponEvents ev3 = Run(crossbow, 0.2f, true, false, false, 3);
  CHECK(ev3.fired, "crossbow fires underwater (BOLT_WATER_VELOCITY in main)");

  Weapons crowbar;
  crowbar.SetDefinitionsForTest({Def("weapon_crowbar", -1, "None")});
  const WeaponEvents ev4 = Run(crowbar, 0.2f, false, true, false, 3);
  CHECK(ev4.firedSecondary && ev4.secondaryMelee, "crowbar +attack2 swings underwater");
}

void TestAllSdkClasses() {
  // every weapon_*.cpp class in the SP tree has a definition; the shipped
  // scripts or the built-in fallback both count
  static const char* kClasses[] = {
      "weapon_357", "weapon_alyxgun", "weapon_annabelle", "weapon_ar1", "weapon_ar2",
      "weapon_brickbat", "weapon_bugbait", "weapon_cguard", "weapon_citizenpackage",
      "weapon_citizensuitcase", "weapon_crossbow", "weapon_crowbar", "weapon_cubemap",
      "weapon_extinguisher", "weapon_flaregun", "weapon_frag", "weapon_immolator",
      "weapon_irifle", "weapon_manhack", "weapon_manifest", "weapon_molotov",
      "weapon_physcannon", "weapon_physgun", "weapon_pistol", "weapon_rpg",
      "weapon_shotgun", "weapon_slam", "weapon_smg1", "weapon_smg2",
      "weapon_sniperrifle", "weapon_stunstick", "weapon_thumper", "weapon_tripwire"};
  const auto& list = xs::demo::WeaponClasses();
  for (const char* c : kClasses)
    CHECK(std::find(list.begin(), list.end(), c) != list.end(), c);

  // the classes without shipped scripts get their SDK fallback
  for (const char* c : {"weapon_ar1", "weapon_brickbat", "weapon_cguard", "weapon_extinguisher",
                        "weapon_flaregun", "weapon_immolator", "weapon_irifle", "weapon_manhack",
                        "weapon_molotov", "weapon_slam", "weapon_smg2", "weapon_sniperrifle",
                        "weapon_thumper", "weapon_tripwire"}) {
    WeaponDef d;
    CHECK(xs::demo::DefaultWeaponDef(c, d), c);
    CHECK(d.worldModel.find("w_") != std::string::npos, c);
  }
}

void TestGiveAndDrop() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_pistol", 18, "Pistol"), Def("weapon_smg2", 30, "SMG1")});
  CHECK(w.GiveWeapon("weapon_smg2", 30, 90, true), "give weapon_smg2");
  CHECK(w.Owns(w.IndexOf("weapon_smg2")), "SMG2 is owned");
  Run(w, 1.2f, false, false, false);  // the switch animation completes
  CHECK(w.Current() && w.Current()->cls == "weapon_smg2", "SMG2 is held");
  std::string cls;
  int clip = 0, reserve = 0;
  CHECK(w.DropCurrent(&cls, &clip, &reserve), "drop the held weapon");
  CHECK(cls == "weapon_smg2" && clip == 30 && reserve == 90, "drop preserves clip and reserve");
  CHECK(!w.Owns(w.IndexOf("weapon_smg2")), "dropped weapon is no longer owned");
  CHECK(w.Current() && w.Current()->cls == "weapon_pistol", "the pistol is drawn after the drop");
}

void TestSniperZoomCycle() {
  Weapons w;
  WeaponDef d;
  xs::demo::DefaultWeaponDef("weapon_sniperrifle", d);
  w.SetDefinitionsForTest({d});
  WeaponEvents ev;
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(w.Zoomed() && std::fabs(w.ZoomFov() - 20.f) < 0.01f, "sniper first zoom is 20 degrees");
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(w.Zoomed() && std::fabs(w.ZoomFov() - 5.f) < 0.01f, "sniper second zoom is 5 degrees");
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(!w.Zoomed(), "sniper third press leaves the scope");
}

void TestAr1ModeCycle() {
  Weapons w;
  WeaponDef d;
  xs::demo::DefaultWeaponDef("weapon_ar1", d);
  w.SetDefinitionsForTest({d});
  WeaponEvents ev;
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(ev.modeChanged, "AR1 secondary cycles the fire mode");
  CHECK(w.Current() && w.Current()->mode == 1, "AR1 mode moved to 1");
  CHECK(w.Current() && std::fabs(w.Current()->rate - 0.2f) < 0.01f, "AR1 mode 1 rate is 0.2");
  const WeaponEvents fired = Run(w, 0.3f, true, false, false);
  CHECK(fired.fired, "AR1 fires after the mode cycle");
}

void TestCguardCharge() {
  Weapons w;
  WeaponDef d;
  xs::demo::DefaultWeaponDef("weapon_cguard", d);
  w.SetDefinitionsForTest({d});
  WeaponEvents ev;
  w.Update(1.f / 60.f, true, true, false, ev, false, 0, false);
  CHECK(ev.primaryChargeStarted, "CGuard press starts the 1 s charge");
  WeaponEvents fired;
  for (int i = 0; i < 90 && !fired.fired; i++)
    w.Update(1.f / 60.f, false, false, false, fired, false, 0, false);
  CHECK(fired.fired, "CGuard fires when the charge ends, even after release");
  CHECK(w.Clip() == 0, "CGuard consumed its round");
}

void TestSlamPrimary() {
  Weapons w;
  WeaponDef d;
  xs::demo::DefaultWeaponDef("weapon_slam", d);
  w.SetDefinitionsForTest({d});
  const WeaponEvents ev = Run(w, 0.2f, true, false, false);
  CHECK(ev.fired, "SLAM primary places a charge");
  CHECK(w.Clip() == 0, "SLAM consumes one charge");
}

void TestSlam() {
  Weapons w;
  WeaponDef d;
  xs::demo::DefaultWeaponDef("weapon_slam", d);
  w.SetDefinitionsForTest({d});
  WeaponEvents ev;
  w.Update(1.f / 60.f, false, false, false, ev, true, 0, true);
  CHECK(ev.slamDetonate, "SLAM secondary is the detonator");
}

void TestSprays() {
  Weapons ext;
  WeaponDef e;
  xs::demo::DefaultWeaponDef("weapon_extinguisher", e);
  ext.SetDefinitionsForTest({e});
  const WeaponEvents ev = Run(ext, 0.3f, true, false, false);
  CHECK(ev.spray, "extinguisher emits a jet tick");
  CHECK(ext.HudClip() == 99, "extinguisher spends its ammo");

  Weapons imm;
  WeaponDef im;
  xs::demo::DefaultWeaponDef("weapon_immolator", im);
  imm.SetDefinitionsForTest({im});
  const WeaponEvents ev2 = Run(imm, 0.3f, true, false, false);
  CHECK(ev2.spray, "immolator emits a jet tick");
}

void TestRemainingClasses() {
  struct Case {
    const char* cls;
    int clip;
    const char* ammo;
    bool fires;
  };
  static const Case cases[] = {
      {"weapon_alyxgun", 30, "AlyxGun", true},
      {"weapon_annabelle", 2, "357", true},
      {"weapon_irifle", 30, "AR2", true},
      {"weapon_ar1", 30, "AR2", true},
      {"weapon_smg2", 30, "SMG1", true},
      {"weapon_sniperrifle", 1, "SniperRound", true},
      {"weapon_flaregun", 1, "Flare", true},
      {"weapon_molotov", -1, "Molotov", true},
      {"weapon_brickbat", -1, "Brickbat", true},
      {"weapon_thumper", -1, "Thumper", true},
      {"weapon_tripwire", 1, "SLAM", true},
      {"weapon_extinguisher", -1, "extinguisher", true},
      {"weapon_immolator", -1, "Immolator", true},
  };
  for (const Case& c : cases) {
    Weapons w;
    WeaponDef d;
    bool ok = xs::demo::DefaultWeaponDef(c.cls, d);
    if (!ok) {
      d = Def(c.cls, c.clip, c.ammo);
    }
    w.SetDefinitionsForTest({d});
    const WeaponEvents ev = Run(w, c.cls == std::string("weapon_thumper") ? 0.8f : 0.4f, true, false, false);
    CHECK(ev.fired || ev.spray, c.cls);
  }

  // the non-combat classes are entities with no trigger
  for (const char* c : {"weapon_citizenpackage", "weapon_citizensuitcase", "weapon_cubemap",
                        "weapon_manifest", "weapon_manhack"}) {
    WeaponDef d;
    if (!xs::demo::DefaultWeaponDef(c, d)) d = Def(c, -1, "None");
    CHECK(d.kind == WeaponDef::Kind::None, c);
  }
  // the physgun is its own beam path (GMod: grab/freeze/rotate), not the HL2
  // physcannon's punt/launch path
  WeaponDef phys;
  if (!xs::demo::DefaultWeaponDef("weapon_physgun", phys)) phys = Def("weapon_physgun", 1, "None");
  CHECK(phys.kind == WeaponDef::Kind::Physgun, "physgun uses the GMod beam path");
}

void TestPhysgun() {
  // the GMod easter egg: the beam-driven weapon has no ammunition, and the
  // generic gun path must not fire it or switch away from it
  const WeaponDef d = Def("weapon_physgun", -1, "None");
  CHECK(d.kind == WeaponDef::Kind::Physgun, "weapon_physgun is the beam kind");
  Weapons w;
  w.SetDefinitionsForTest({d, Def("weapon_crowbar", -1, "None")});
  w.GiveWeapon("weapon_physgun", -1, -1, true);
  WeaponEvents ev;
  for (int i = 0; i < 30; i++)
    w.Update(1.f / 60.f, true, i == 0, false, ev, false, 0, false);
  CHECK(!ev.fired && !ev.dryFire, "the physgun's trigger does not run the gun path");
  CHECK(w.Current() && w.Current()->cls == "weapon_physgun", "the physgun stays drawn");
}

void TestRpgLaser() {
  Weapons w;
  w.SetDefinitionsForTest({Def("weapon_rpg", -1, "rpg_round")});
  CHECK(w.RpgLaserActive(), "RPG laser guide is always on in single player");
  const WeaponEvents ev = Run(w, 0.2f, true, false, false);
  CHECK(ev.fired && ev.def && ev.def->cls == "weapon_rpg", "RPG fires from its ammunition");
}

}  // namespace

int main() {
  TestSMGGrenade();
  TestAR2Orb();
  TestShotgunDouble();
  TestCrossbowZoom();
  TestMeleeSecondary();
  TestCrossbowAutoReload();
  TestShotgunShellReload();
  TestUnderwater();
  TestAllSdkClasses();
  TestGiveAndDrop();
  TestSniperZoomCycle();
  TestAr1ModeCycle();
  TestSlam();
  TestCguardCharge();
  TestSlamPrimary();
  TestSprays();
  TestRemainingClasses();
  TestPhysgun();
  TestRpgLaser();
  if (g_fail == 0) std::printf("weapon tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
