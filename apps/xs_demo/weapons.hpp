// xs_demo: the player's weapons (Half-Life 2 single player set). The weapon
// list and its data come from the game's scripts/weapon_*.txt (bucket and
// position, view model, magazine, ammunition, icon glyph, sounds); the fire
// behaviour of the guns is written here with the SDK's values (sk_plr_dmg_*,
// fire rates). Selection follows the game's bucket HUD (CHudWeaponSelection,
// HUDTYPE_BUCKETS): a slot key or the wheel opens the panel and moves the
// highlight, +attack (LMB) takes the highlighted weapon, Esc closes it, and
// the weapon is only switched on that confirm. With hud_fastswitch 1 a slot key
// or the wheel switches at once.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "xsource/keyvalues.hpp"
#include "xsource/math.hpp"
#include "xsource/rhi.hpp"
#include "xsource/source_fs.hpp"
#include "xsource/studio_model.hpp"
#include "xsource/xworld.hpp"

namespace xs::demo {

// the classes of the single player weapons, in the order of their scripts
inline const std::vector<std::string>& WeaponClasses() {
  // Every weapon class in the HL2/SDK single-player tree. The classes whose
  // scripts are not shipped (the cut/NPC weapons) get the built-in definitions
  // in DefaultWeaponDef below; the game scripts override those fields when
  // present. The HL2 player loadout is still GivenByImpulse101.
  static const std::vector<std::string> c = {
      // HL2 single-player player weapons
      "weapon_crowbar", "weapon_stunstick", "weapon_pistol", "weapon_357", "weapon_smg1",
      "weapon_ar2", "weapon_shotgun", "weapon_crossbow", "weapon_rpg", "weapon_frag",
      "weapon_physcannon", "weapon_bugbait",
      // NPC / cut / developer classes from the same tree
      "weapon_alyxgun", "weapon_annabelle", "weapon_ar1", "weapon_brickbat", "weapon_cguard",
      "weapon_citizenpackage", "weapon_citizensuitcase", "weapon_cubemap", "weapon_extinguisher",
      "weapon_flaregun", "weapon_immolator", "weapon_irifle", "weapon_manhack", "weapon_manifest",
      "weapon_molotov", "weapon_physgun", "weapon_slam", "weapon_smg2", "weapon_sniperrifle",
      "weapon_thumper", "weapon_tripwire"};
  return c;
}

// impulse 101 gives these (CBasePlayer::CheatImpulseCommands, the single player list)
inline bool GivenByImpulse101(const std::string& cls) {
  static const char* const k[] = {"weapon_smg1",    "weapon_frag",       "weapon_crowbar", "weapon_pistol",
                                  "weapon_ar2",     "weapon_shotgun",    "weapon_physcannon", "weapon_bugbait",
                                  "weapon_rpg",     "weapon_357",        "weapon_crossbow"};
  for (const char* c : k)
    if (cls == c) return true;
  return false;
}

struct WeaponDef {
  std::string cls;
  std::string printName;   // the localization token (#HL2_Pistol)
  std::string viewModel;   // models/weapons/v_*.mdl
  std::string worldModel;  // models/weapons/w_*.mdl (the dropped/pickup model)
  std::string iconChar;    // the glyph of the WeaponIcons font
  std::string crosshairChar;  // TextureData "crosshair": the Crosshairs font glyph (CHudCrosshair)
  std::string ammoIconChar;   // TextureData "ammo": the WeaponIconsSmall glyph over HudAmmo's label
  std::string ammo2IconChar;  // TextureData "ammo2": the same over HudAmmoSecondary's label
  std::string ammo;        // the primary ammunition ("" or "None": none)
  std::string ammo2;       // secondary_ammo (SMG1_Grenade, AR2AltFire; "" or "None": none)
  std::string sndSingle, sndEmpty, sndReload, sndDouble;
  std::string sndSpecial, sndMeleeHit, sndMeleeMiss, sndMeleeHitWorld;
  int bucket = 0;          // HUD bucket 0..5 (the slot key is bucket + 1)
  int pos = 0;             // the place in the bucket
  int clip = -1;           // magazine size (-1: no magazine)
  // what the weapon does here: the crowbar swings, the guns fire; the others are
  // selectable with their own view model but do not fire yet
  // Physcannon: HL2's gravity gun. Physgun: the Garry's Mod staff (the easter
  // egg weapon_physgun; hold the beam, freeze with secondary, rotate on reload).
  enum class Kind { None, Melee, Gun, Projectile, Physcannon, Physgun, Thrown, Spray };
  Kind kind = Kind::None;
  // the +attack2 behaviour of the weapon, the class behind it and its constants
  enum class Secondary {
    None,          // no secondary attack
    Melee,         // another swing (crowbar, stunstick)
    SmgGrenade,    // SMG1: a grenade_ar2 thrown at 1000 u/s, 1 SMG1_Grenade
    Ar2Orb,        // AR2: a 0.5 s charge, then the combine ball, 1 AR2AltFire
    ShotgunDouble, // two shells and 12 pellets in one shot
    Zoom,          // crossbow: toggle the 20-degree scope
    RpgLaser,      // RPG: the laser guidance always on in single player
    ZoomCycle,     // sniper: cycle FOV levels (20, then 5, then none)
    CycleMode,     // AR1: cycle the rate-of-fire/damage settings
    SlamDetonate   // satchel charge: detonate the placed charges
  };
  Secondary secondary = Secondary::None;
  // the projectile a Kind::Projectile weapon launches (the main maps this to
  // its own projectile types; 0 means derive it from the class for the old set)
  enum class Proj { None, Rocket, Bolt, Flare, Grenade, Orb, Concussive, Mine, Thumper, Molotov, Brick, Manhack };
  Proj projectile = Proj::None;
  float projectileSpeed = 0.f;
  float projectileRadius = 0.f;
  bool projectileGravity = false;
  float chargeDelay = 0.f;       // CWeaponCGuard: 1 s charge before the blast
  int zoomLevels = 0;            // 2 for the sniper (20 then 5 degrees)
  float zoomFov2 = 5.f;
  std::vector<float> modeRate;   // CWeaponAR1 RateOfFire/Damage tables
  std::vector<float> modeDamage;
  int mode = 0;
  bool npcOnly = false;          // not part of the HL2 player impulse-101 set
  float secondaryRate = 1.f;      // seconds between secondary attacks
  float secondaryDelay = 0.f;     // the charge time before the AR2 orb leaves
  int secondaryAmmoUse = 1;       // rounds of ammo2 (or of the clip) per secondary shot
  int secondaryPellets = 0;       // pellets of a secondary multi-shot (shotgun: 12)
  float secondaryCone = 0.f;      // the spread of the secondary pellets in degrees
  float zoomFov = 20.f;           // the scope's field of view (CWeaponCrossbow::ToggleZoom)
  bool altFiresUnderwater = false;  // m_bAltFiresUnderwater
  bool autoReloadAfterShot = false; // m_bMustReload (crossbow)
  bool shellReload = false;         // m_bReloadsSingly (shotgun: one shell per reload step)
  float rate = 0.5f;       // seconds between shots (GetFireRate)
  float damage = 5.f;      // per bullet / pellet (sk_plr_dmg_<ammo> of cfg/skill.cfg)
  // the bullet cone, full angle in degrees (VECTOR_CONE_<n>DEGREES = sin(n / 2));
  // the pistol widens from cone to coneMax with its accuracy penalty
  float cone = 0.f, coneMax = 0.f;
  float clickRate = 0.f;   // > 0: a new press fires this soon (the pistol's PISTOL_FASTEST_REFIRE_TIME)
  float reload = 1.f;      // seconds
  int pellets = 1;
  bool automatic = false;
  // the view kick (AddViewKick): the pistol's small random punch, the .357's and
  // the shotgun's fixed ones, the machine guns' DoMachineGunKick growing with the
  // time the trigger is held (MAX_VERTICAL_KICK over SLIDE_LIMIT seconds)
  enum class Kick { None, Pistol, Revolver, Shotgun, MachineGun };
  Kick kick = Kick::None;
  float kickMax = 0.f, kickSlide = 1.f;
  float range = 8192.f;
  int weight = 0;          // WeaponData "weight": a better weapon wins auto-switch
  // CBaseCombatWeapon::m_bFiresUnderwater / m_bAltFiresUnderwater: the crowbar
  // and the physcannon work at WL_Eyes (3); the guns do not (ItemPostFrame).
  bool firesUnderwater = false;
  // the accuracy model: the shot's spread is Spread + the inaccuracy of the
  // stance (standing, crouched, moving, in the air), as tangents
  float spread = 0.f, inaccStand = 0.f, inaccCrouch = 0.f, inaccMove = 0.f, inaccJump = 0.f;
  // BuiltRightHanded (default 1): the hand the view model was made for; it is
  // mirrored when that differs from cl_righthand (C_BaseViewModel::ShouldFlipViewModel)
  bool builtRightHanded = true;
};

// sk_* values of the game's cfg/skill.cfg (the single player skill table), with
// the defaults of the SDK's convars when the file lacks one
class Skill {
 public:
  void Load(const source::GameFileSystem& fs) {
    std::vector<uint8_t> b;
    if (!fs.ReadFile("cfg/skill.cfg", b)) return;
    std::string line;
    const std::string text(b.begin(), b.end());
    size_t i = 0;
    while (i < text.size()) {
      size_t e = text.find('\n', i);
      if (e == std::string::npos) e = text.size();
      line = text.substr(i, e - i);
      i = e + 1;
      if (const size_t c = line.find("//"); c != std::string::npos) line.resize(c);
      char key[128] = {0}, val[64] = {0};
      if (std::sscanf(line.c_str(), " %127s \"%63[^\"]\"", key, val) == 2 ||
          std::sscanf(line.c_str(), " %127s %63s", key, val) == 2)
        values_[kv::ToLower(key)] = (float)std::atof(val);
    }
  }
  float Get(const std::string& key, float def) const {
    const auto it = values_.find(kv::ToLower(key));
    return it == values_.end() ? def : it->second;
  }
  bool Empty() const { return values_.empty(); }

 private:
  std::map<std::string, float> values_;
};
inline Skill& GameSkill() {
  static Skill s;
  return s;
}

inline std::string WorldModelOf(const std::string& viewModel);

// the fire data of the guns: rates, cones and kicks of the SDK's hl2 weapons
// (weapon_pistol, _357, _smg1, _ar2, _shotgun, _crowbar ...; checked, written
// anew), the damage from the game's skill table by the ammunition
inline void ApplyBehaviour(WeaponDef& d) {
  const Skill& sk = GameSkill();
  using K = WeaponDef::Kind;
  using V = WeaponDef::Kick;
  if (d.cls == "weapon_crowbar") {
    d.kind = K::Melee; d.rate = 0.4f; d.range = 75.f; d.damage = sk.Get("sk_plr_dmg_crowbar", 10.f);
    d.secondary = WeaponDef::Secondary::Melee;  // CBaseHLBludgeonWeapon::SecondaryAttack
    d.firesUnderwater = true;  // CBaseBludgeonWeapon::Spawn
    d.altFiresUnderwater = true;
  } else if (d.cls == "weapon_stunstick") {
    d.kind = K::Melee; d.rate = 0.6f; d.range = 75.f; d.damage = sk.Get("sk_plr_dmg_stunstick", 10.f);
    d.secondary = WeaponDef::Secondary::Melee;
    d.firesUnderwater = true;
    d.altFiresUnderwater = true;
  } else if (d.cls == "weapon_pistol") {
    // 0.5 s held; a new click as soon as 0.1 s; the cone 1 -> 6 degrees with the
    // accuracy penalty (0.2 s a shot, at most 1.5 s, recovered while not firing)
    d.kind = K::Gun; d.rate = 0.5f; d.clickRate = 0.1f; d.cone = 1.f; d.coneMax = 6.f; d.reload = 1.5f;
    d.damage = sk.Get("sk_plr_dmg_pistol", 5.f); d.kick = V::Pistol;
    d.firesUnderwater = true;  // CWeaponPistol's constructor
  } else if (d.cls == "weapon_357") {
    d.kind = K::Gun; d.rate = 0.75f; d.damage = sk.Get("sk_plr_dmg_357", 40.f); d.reload = 3.5f; d.kick = V::Revolver;
  } else if (d.cls == "weapon_smg1") {
    d.kind = K::Gun; d.rate = 0.075f; d.cone = 5.f; d.automatic = true; d.reload = 1.6f;  // 13.3 Hz
    d.damage = sk.Get("sk_plr_dmg_smg1", 4.f); d.kick = V::MachineGun; d.kickMax = 1.f; d.kickSlide = 2.f;
    // a grenade_ar2 along the eye angles at 1000 u/s; next primary 0.5 s,
    // next secondary 1.0 s; an empty launcher clicks at 0.5 s
    d.secondary = WeaponDef::Secondary::SmgGrenade; d.secondaryRate = 1.f; d.secondaryAmmoUse = 1;
  } else if (d.cls == "weapon_ar2") {
    d.kind = K::Gun; d.rate = 0.1f; d.cone = 3.f; d.automatic = true; d.reload = 1.9f;
    d.damage = sk.Get("sk_plr_dmg_ar2", 8.f); d.kick = V::MachineGun; d.kickMax = 8.f; d.kickSlide = 5.f;
    // CWeaponAR2::SecondaryAttack: ACT_VM_FIDGET, 0.5 s, then the combine
    // ball (radius 10, mass 150, 2 s); next primary 0.5 s, secondary 1.0 s
    d.secondary = WeaponDef::Secondary::Ar2Orb; d.secondaryDelay = 0.5f; d.secondaryRate = 1.f;
  } else if (d.cls == "weapon_rpg") {
    d.kind = K::Projectile; d.rate = 0.5f; d.damage = sk.Get("sk_plr_dmg_rpg_round", 100.f);
    // in single player the laser guide is always on (CWeaponRPG::ItemPostFrame
    // only lets a player toggle it in multiplayer); the rocket follows it
    d.secondary = WeaponDef::Secondary::RpgLaser;
  } else if (d.cls == "weapon_crossbow") {
    d.kind = K::Projectile; d.rate = 0.75f; d.damage = sk.Get("sk_plr_dmg_crossbow", 100.f); d.reload = 1.9f;
    // CWeaponCrossbow: zoom 20 degrees, fire underwater, and the bolt has to be
    // reloaded after every shot (m_bMustReload)
    d.secondary = WeaponDef::Secondary::Zoom; d.zoomFov = 20.f;
    d.firesUnderwater = true; d.altFiresUnderwater = true;
    d.autoReloadAfterShot = true;
  } else if (d.cls == "weapon_frag") {
    // CWeaponFrag: the pin is pulled while the button is held, the grenade
    // leaves on the release; RETHROW_DELAY 0.5 s; GRENADE_TIMER 3 s fuse
    d.kind = K::Thrown; d.rate = 0.5f; d.damage = sk.Get("sk_plr_dmg_fraggrenade", 125.f);
  } else if (d.cls == "weapon_bugbait") {
    d.kind = K::Thrown; d.rate = 0.5f; d.damage = 0.f;
  } else if (d.cls == "weapon_physcannon") {
    d.kind = K::Physcannon; d.rate = 0.5f; d.firesUnderwater = true;  // CWeaponPhysCannon::Spawn
  } else if (d.cls == "weapon_shotgun") {
    d.kind = K::Gun; d.rate = 0.9f; d.cone = 10.f; d.reload = 2.4f;  // attack + pump
    d.pellets = (int)sk.Get("sk_plr_num_shotgun_pellets", 7.f);
    d.damage = sk.Get("sk_plr_dmg_buckshot", 8.f); d.kick = V::Shotgun;
    // CWeaponShotgun::SecondaryAttack: two shells, 12 pellets, no first-shot
    // accuracy bonus; the shotgun reloads one shell at a time
    d.secondary = WeaponDef::Secondary::ShotgunDouble;
    d.secondaryAmmoUse = 2; d.secondaryPellets = 12; d.secondaryCone = 10.f;
    d.secondaryRate = 0.9f; d.shellReload = true;
  } else if (d.cls == "weapon_alyxgun") {
    // CWeaponAlyxGun: a 30-round machine pistol, 0.1 s, 2-degree cone
    d.kind = K::Gun; d.rate = 0.1f; d.cone = 2.f; d.automatic = true; d.reload = 1.5f;
    d.damage = sk.Get("sk_plr_dmg_alyxgun", 5.f); d.kick = V::MachineGun; d.kickMax = 1.f; d.kickSlide = 1.f;
    d.npcOnly = true;
  } else if (d.cls == "weapon_annabelle") {
    // CWeaponAnnabelle: a two-round .357, one shell at a time, 1.5 s
    d.kind = K::Gun; d.rate = 1.5f; d.damage = sk.Get("sk_plr_dmg_357", 40.f);
    d.shellReload = true; d.reload = 2.0f; d.kick = V::Revolver; d.npcOnly = true;
  } else if (d.cls == "weapon_ar1") {
    // CWeaponAR1: the cut assault rifle; its secondary cycles the five
    // RateOfFire/Damage settings (the class prints the selected slot)
    d.kind = K::Gun; d.rate = 0.1f; d.damage = 2.f; d.cone = 10.f; d.automatic = true;
    d.reload = 1.5f; d.kick = V::MachineGun; d.kickMax = 1.f; d.kickSlide = 1.f;
    d.secondary = WeaponDef::Secondary::CycleMode;
    d.modeRate = {0.1f, 0.2f, 0.5f, 0.7f, 1.0f};
    d.modeDamage = {2.f, 4.f, 10.f, 14.f, 20.f};
    d.npcOnly = true;
  } else if (d.cls == "weapon_irifle") {
    d.kind = K::Gun; d.rate = 1.f; d.damage = sk.Get("sk_plr_dmg_ar2", 8.f); d.cone = 3.f;
    d.reload = 1.9f; d.damage = 8.f; d.npcOnly = true;
  } else if (d.cls == "weapon_smg2") {
    // CWeaponSMG2: the cut NPC SMG, 10-degree cone and a 3-round burst
    d.kind = K::Gun; d.rate = 0.1f; d.cone = 10.f; d.automatic = true; d.reload = 1.5f;
    d.damage = sk.Get("sk_plr_dmg_smg1", 4.f); d.kick = V::MachineGun; d.kickMax = 2.f; d.kickSlide = 1.f;
    d.npcOnly = true;
  } else if (d.cls == "weapon_sniperrifle") {
    // CWeaponSniperRifle: 1 s, no cone, two zoom levels (20 then 5 degrees)
    d.kind = K::Gun; d.rate = 1.f; d.damage = sk.Get("sk_plr_dmg_sniper_round", 20.f); d.cone = 0.f;
    d.reload = 2.f; d.secondary = WeaponDef::Secondary::ZoomCycle; d.zoomLevels = 2;
    d.zoomFov = 20.f; d.zoomFov2 = 5.f; d.npcOnly = true;
  } else if (d.cls == "weapon_cguard") {
    // CWeaponCGuard: a 1 s charge, then a concussive blast (200 damage)
    d.kind = K::Projectile; d.rate = 1.f; d.chargeDelay = 1.f; d.damage = 200.f;
    d.projectile = WeaponDef::Proj::Concussive; d.projectileSpeed = 10000.f; d.projectileRadius = 256.f;
    d.npcOnly = true;
  } else if (d.cls == "weapon_flaregun") {
    // CFlaregun / CFlare: a 1500 u/s burning flare
    d.kind = K::Projectile; d.rate = 0.75f; d.damage = 20.f; d.projectile = WeaponDef::Proj::Flare;
    d.projectileSpeed = 1500.f; d.projectileGravity = true; d.npcOnly = true;
  } else if (d.cls == "weapon_molotov") {
    d.kind = K::Projectile; d.rate = 1.f; d.damage = 90.f; d.projectile = WeaponDef::Proj::Molotov;
    d.projectileSpeed = 800.f; d.projectileGravity = true; d.projectileRadius = 150.f; d.npcOnly = true;
  } else if (d.cls == "weapon_brickbat") {
    d.kind = K::Projectile; d.rate = 0.5f; d.damage = 10.f; d.projectile = WeaponDef::Proj::Brick;
    d.projectileSpeed = 1000.f; d.projectileGravity = true; d.npcOnly = true;
  } else if (d.cls == "weapon_slam" || d.cls == "weapon_tripwire") {
    // CWeapon_SLAM / CWeapon_Tripwire: a tripmine attached to the aimed surface;
    // the SLAM's second button is the satchel detonator
    d.kind = K::Projectile; d.rate = 0.5f; d.damage = 150.f; d.projectile = WeaponDef::Proj::Mine;
    d.projectileRadius = 200.f; d.clip = 1; d.npcOnly = true;
    if (d.cls == "weapon_slam") d.secondary = WeaponDef::Secondary::SlamDetonate;
  } else if (d.cls == "weapon_thumper") {
    d.kind = K::Projectile; d.rate = 0.5f; d.damage = 0.f; d.projectile = WeaponDef::Proj::Thumper;
    d.projectileRadius = 512.f; d.npcOnly = true;
  } else if (d.cls == "weapon_extinguisher") {
    // CWeaponExtinguisher: an ammo-fed jet, fire_extinguisher_distance 200
    d.kind = K::Spray; d.rate = 0.2f; d.damage = 0.f; d.cone = 20.f; d.range = 200.f;
    d.ammo = "extinguisher"; d.clip = -1; d.npcOnly = true;
  } else if (d.cls == "weapon_immolator") {
    // CWeaponImmolator: a 256-unit growing burn cloud
    d.kind = K::Spray; d.rate = 0.2f; d.damage = 1.f; d.cone = 20.f; d.range = 256.f;
    d.ammo = "Immolator"; d.clip = -1; d.npcOnly = true;
  } else if (d.cls == "weapon_manhack") {
    d.kind = K::None; d.npcOnly = true;  // CWeapon_Manhack::PrimaryAttack is empty
  } else if (d.cls == "weapon_physgun") {
    // the Garry's Mod physgun easter egg. The GMod script supplies the
    // c_superphyscannon view model and w_physics world model when its content
    // is mounted; pure HL2 falls back to the shipped physcannon model.
    d.kind = K::Physgun; d.rate = 0.1f; d.firesUnderwater = true;
    if (d.viewModel.empty()) d.viewModel = "models/weapons/v_physcannon.mdl";
    if (d.worldModel.empty()) d.worldModel = WorldModelOf(d.viewModel);
    if (d.printName.empty()) d.printName = "#GMOD_Physgun";
    d.bucket = 0; d.pos = 5; d.weight = 2;
    d.npcOnly = false;  // the player can `give weapon_physgun`
  } else if (d.cls == "weapon_citizenpackage" || d.cls == "weapon_citizensuitcase" ||
             d.cls == "weapon_cubemap" || d.cls == "weapon_manifest") {
    d.kind = K::None; d.npcOnly = true;
  }
}

// Definitions for the classes whose scripts are not shipped with HL2 (the cut
// and NPC-only weapons). A game script, when present, overrides these fields.
inline bool DefaultWeaponDef(const std::string& cls, WeaponDef& d) {
  d = WeaponDef{};
  d.cls = cls;
  d.bucket = 2;
  d.npcOnly = true;
  if (cls == "weapon_ar1") {
    d.printName = "#HL2_AR1"; d.viewModel = "models/weapons/v_irifle.mdl";
    d.clip = 30; d.ammo = "AR2"; d.weight = 3;
  } else if (cls == "weapon_brickbat") {
    // the cut/NPC view models are not shipped with HL2; use the closest
    // shipped view model so the class is still drawable and testable
    d.printName = "#HL2_Brickbat"; d.viewModel = "models/weapons/v_grenade.mdl";
    d.clip = -1; d.ammo = "Brickbat"; d.bucket = 4;
  } else if (cls == "weapon_cguard") {
    d.printName = "#HL2_CGuard"; d.viewModel = "models/weapons/v_irifle.mdl";
    d.clip = 1; d.ammo = "AR2"; d.bucket = 2;
  } else if (cls == "weapon_extinguisher") {
    d.printName = "#HL2_Extinguisher"; d.viewModel = "models/weapons/v_smg1.mdl";
    d.clip = -1; d.ammo = "extinguisher"; d.bucket = 4;
  } else if (cls == "weapon_flaregun") {
    d.printName = "#HL2_Flaregun"; d.viewModel = "models/weapons/v_pistol.mdl";
    d.clip = 1; d.ammo = "Flare"; d.bucket = 4;
  } else if (cls == "weapon_immolator") {
    d.printName = "#HL2_Immolator"; d.viewModel = "models/weapons/v_smg1.mdl";
    d.clip = -1; d.ammo = "Immolator"; d.bucket = 4;
  } else if (cls == "weapon_irifle") {
    d.printName = "#HL2_IRifle"; d.viewModel = "models/weapons/v_irifle.mdl";
    d.clip = 30; d.ammo = "AR2"; d.weight = 5;
  } else if (cls == "weapon_manhack") {
    d.printName = "#HL2_Manhack"; d.viewModel = "models/weapons/v_grenade.mdl";
    d.clip = -1; d.ammo = "Manhack"; d.bucket = 5;
  } else if (cls == "weapon_molotov") {
    d.printName = "#HL2_Molotov"; d.viewModel = "models/weapons/v_grenade.mdl";
    d.clip = -1; d.ammo = "Molotov"; d.bucket = 4;
  } else if (cls == "weapon_slam") {
    d.printName = "#HL2_SLAM"; d.viewModel = "models/weapons/v_grenade.mdl";
    d.clip = 1; d.ammo = "SLAM"; d.bucket = 4;
  } else if (cls == "weapon_smg2") {
    d.printName = "#HL2_SMG2"; d.viewModel = "models/weapons/v_smg1.mdl";
    d.clip = 30; d.ammo = "SMG1"; d.weight = 3;
  } else if (cls == "weapon_sniperrifle") {
    d.printName = "#HL2_SniperRifle"; d.viewModel = "models/weapons/v_shotgun.mdl";
    d.clip = 1; d.ammo = "SniperRound"; d.weight = 6;
  } else if (cls == "weapon_thumper") {
    d.printName = "#HL2_Thumper"; d.viewModel = "models/weapons/v_shotgun.mdl";
    d.clip = -1; d.ammo = "Thumper"; d.bucket = 4;
  } else if (cls == "weapon_tripwire") {
    d.printName = "#HL2_Tripwire"; d.viewModel = "models/weapons/v_grenade.mdl";
    d.clip = 1; d.ammo = "SLAM"; d.bucket = 4;
  } else if (cls == "weapon_physgun") {
    // the GMod easter egg without its script: the same weapon data as the
    // Garry's Mod script, on the HL2 physcannon view model
    d.printName = "#GMOD_Physgun";
    d.viewModel = "models/weapons/v_physcannon.mdl";
    d.worldModel = "models/weapons/w_physics.mdl";
    d.clip = -1; d.ammo = "None"; d.bucket = 0; d.pos = 5; d.weight = 2;
  } else if (cls == "weapon_manifest" || cls == "weapon_cubemap") {
    // the developer tools are entities but have no combat behaviour
    d.printName = "#HL2_Cubemap"; d.clip = -1; d.ammo = "None"; d.bucket = 2;
  } else {
    return false;
  }
  d.worldModel = WorldModelOf(d.viewModel);
  ApplyBehaviour(d);
  return true;
}

// the most of each ammunition the player carries (sk_max_* of the skill table)
inline int AmmoMax(const std::string& ammo) {
  const Skill& sk = GameSkill();
  if (ammo == "Pistol") return (int)sk.Get("sk_max_pistol", 150.f);
  if (ammo == "SMG1") return (int)sk.Get("sk_max_smg1", 225.f);
  if (ammo == "357") return (int)sk.Get("sk_max_357", 12.f);
  if (ammo == "AR2") return (int)sk.Get("sk_max_ar2", 60.f);
  if (ammo == "Buckshot") return (int)sk.Get("sk_max_buckshot", 30.f);
  if (ammo == "XBowBolt") return (int)sk.Get("sk_max_crossbow", 10.f);
  if (ammo == "rpg_round") return (int)sk.Get("sk_max_rpg_round", 3.f);
  if (ammo == "grenade") return (int)sk.Get("sk_max_grenade", 5.f);
  if (ammo == "SMG1_Grenade") return (int)sk.Get("sk_max_smg1_grenade", 3.f);
  if (ammo == "AR2AltFire") return (int)sk.Get("sk_max_ar2_altfire", 3.f);
  if (ammo == "AlyxGun") return (int)sk.Get("sk_max_alyxgun", 150.f);
  if (ammo == "SniperRound" || ammo == "Sniper") return (int)sk.Get("sk_max_sniper_round", 30.f);
  if (ammo == "Flare") return 10;
  if (ammo == "extinguisher") return 100;
  if (ammo == "Immolator") return 100;
  if (ammo == "Brickbat") return 10;
  if (ammo == "Molotov") return 5;
  if (ammo == "Manhack") return 5;
  if (ammo == "SLAM") return 5;
  if (ammo == "Thumper") return 5;
  if (ammo == "Gravity") return 0;
  return 0;
}

// CBaseCombatWeapon::GetWorldModel: the world model is the view model with its
// "v_" prefix changed to "w_" (a model that is already a world model stays).
inline std::string WorldModelOf(const std::string& viewModel) {
  std::string w = viewModel;
  const size_t slash = w.find_last_of('/');
  const size_t at = w.find("v_", slash == std::string::npos ? 0 : slash);
  if (at != std::string::npos) w.replace(at, 2, "w_");
  const size_t atV = w.find("V_", slash == std::string::npos ? 0 : slash);
  if (atV != std::string::npos) w.replace(atV, 2, "W_");
  return w;
}

// reads one weapon's script: WeaponData (printname, viewmodel, bucket, clip, ammo),
// SoundData (single_shot, empty, reload), TextureData (the weapon icon glyph)
inline bool LoadWeaponScript(const source::GameFileSystem& fs, const std::string& cls, WeaponDef& d) {
  std::vector<uint8_t> b;
  // HL2 keeps scripts/weapon_*.txt; GMod's SWEPs use scripts/weapons/. For the
  // physgun prefer the GMod definition (its c_superphyscannon model) when that
  // content is mounted; the HL2 pre-release script names a v_Physics model
  // that was cut, so it falls back to the physcannon below.
  const std::string gmodPath = "scripts/weapons/" + cls + ".txt";
  const bool gmodScript = cls == "weapon_physgun" && fs.Exists(gmodPath);
  if (!fs.ReadFile(gmodScript ? gmodPath : "scripts/" + cls + ".txt", b)) return false;
  std::vector<kv::Node> top;
  if (!kv::Parse(std::string(b.begin(), b.end()), top)) return false;
  const kv::Node* wd = kv::Find(top, "WeaponData");
  if (!wd) return false;
  auto str = [&](const char* key, const std::string& def) {
    const kv::Node* n = kv::Find(wd->children, key);
    return n && !n->isBlock ? n->value : def;
  };
  d.cls = cls;
  d.printName = str("printname", "");
  d.viewModel = str("viewmodel", "");
  // GMod's SWEPs use a c_ view model and name the dropped model "playermodel";
  // HL2 scripts normally omit it and follow the v_ -> w_ convention.
  d.worldModel = str("playermodel", "");
  if (d.worldModel.empty()) d.worldModel = WorldModelOf(d.viewModel);
  if (cls == "weapon_physgun") {
    // GMod's script points at c_superphyscannon, the third-person model that
    // stands in the player's hands; the mounted content also ships the proper
    // v_superphyscannon view model. Prefer it so the player sees the hands and
    // the beam from the gun, not a world-model prop at the eye.
    if (fs.Exists("models/weapons/v_superphyscannon.mdl"))
      d.viewModel = "models/weapons/v_superphyscannon.mdl";
    // the HL2 pre-release script points at the cut v_Physics/w_Physics models;
    // when the mounted content lacks them, ApplyBehaviour picks the fallback
    if (!d.viewModel.empty() && !fs.Exists(d.viewModel)) d.viewModel.clear();
    if (!d.worldModel.empty() && !fs.Exists(d.worldModel)) d.worldModel.clear();
  }
  d.bucket = std::atoi(str("bucket", "0").c_str());
  d.pos = std::atoi(str("bucket_position", "0").c_str());
  d.clip = std::atoi(str("clip_size", "-1").c_str());
  d.weight = std::atoi(str("weight", "0").c_str());
  d.ammo = str("primary_ammo", "");
  d.ammo2 = str("secondary_ammo", "");
  if (d.ammo2 == "None") d.ammo2.clear();
  if (const kv::Node* sd = kv::Find(wd->children, "SoundData")) {
    auto snd = [&](const char* key) {
      const kv::Node* n = kv::Find(sd->children, key);
      return n && !n->isBlock ? n->value : std::string();
    };
    d.sndSingle = snd("single_shot");
    d.sndEmpty = snd("empty");
    d.sndReload = snd("reload");
    d.sndDouble = snd("double_shot");
    d.sndSpecial = snd("special1");
    d.sndMeleeHit = snd("melee_hit");
    d.sndMeleeMiss = snd("melee_miss");
    d.sndMeleeHitWorld = snd("melee_hit_world");
  }
  if (const kv::Node* td = kv::Find(wd->children, "TextureData")) {
    // a font glyph of TextureData (a "file" texture leaves it empty)
    auto glyph = [&](const char* key) {
      if (const kv::Node* w = kv::Find(td->children, key))
        if (const kv::Node* c = kv::Find(w->children, "character")) return c->value;
      return std::string();
    };
    d.iconChar = glyph("weapon");
    d.crosshairChar = glyph("crosshair");
    d.ammoIconChar = glyph("ammo");
    d.ammo2IconChar = glyph("ammo2");
  }
  ApplyBehaviour(d);
  return true;
}

// what one frame of the weapon system asks of the game
struct WeaponEvents {
  bool drawn = false;       // a weapon came up (ACT_VM_DRAW)
  bool holster = false;     // the held one goes down (ACT_VM_HOLSTER)
  bool fired = false;
  bool dryFire = false;     // the trigger on an empty magazine
  bool reloadStart = false;
  const WeaponDef* def = nullptr;
  int shots = 1;            // bullets of this frame (a fast gun fires several at a low frame rate)
  float coneSin = 0.f;      // the bullet spread of these shots: sin(cone / 2)
  bool firstAccurate = false;  // FIRE_BULLETS_FIRST_SHOT_ACCURATE (the buckshot's primary)
  bool hullPellets = false;    // odd pellets of a player multi-shot trace with a ±3 hull
  float holdTime = 0.f;     // m_fFireDuration: how long the trigger has been held (the machine guns' kick)
  int burst = 0;            // the pistol's shots in a row (its recoil activities)
  // the secondary attack: 1 SMG grenade, 2 AR2 orb, 3 shotgun double, 4 melee
  bool firedSecondary = false;
  int secondaryKind = 0;
  int secondaryPellets = 0;
  float secondaryConeSin = 0.f;
  bool secondaryCharge = false;  // the AR2's ACT_VM_FIDGET started; the orb comes later
  bool secondaryDry = false;     // the trigger on an empty secondary ammunition
  bool secondaryMelee = false;   // a melee weapon's +attack2 swing
  bool zoomChanged = false;      // the crossbow's scope was toggled
  bool zoomed = false;
  // the shotgun's one-shell-at-a-time reload: the start sequence, each shell,
  // and the finish sequence (all named by the view model's own activities)
  bool reloadShell = false;
  bool reloadEnd = false;
  bool pump = false;         // CWeaponShotgun::Pump (m_bNeedPump) after a shot
  bool slamDetonate = false; // the satchel detonator
  bool modeChanged = false;  // CWeaponAR1's secondary changed the fire mode
  bool primaryChargeStarted = false;  // CWeaponCGuard's 1 s charge began
  bool spray = false;        // extinguisher/immolator jet tick (the main does the cone)
  // the thrown weapons (frag grenade, bug bait): 1 the primary pullback began
  // (ACT_VM_PULLBACK_HIGH), 2 the secondary one (ACT_VM_PULLBACK_LOW /
  // the bait's squeeze), then the throw on the release: 1 throw, 2 lob/roll
  int pullback = 0;
  int thrown = 0;
  bool squeezed = false;    // the bug bait's secondary: squeezed, no throw
};

// the weapon part of a save file: every class's owned flag and clip, the ammo
// pool, and the active/last selection. The definitions themselves come from
// the game scripts and are rebuilt on load, so the save refers to classes.
struct WeaponSaveState {
  std::vector<std::pair<std::string, bool>> owned;
  std::vector<std::pair<std::string, int>> clips;
  std::map<std::string, int> ammo;
  std::string current, last;
};

class Weapons {
 public:
  Weapons() { Reset(); }

  // the weapon list from the game's scripts; false when none could be read.
  // `allowPhysgun` is the HL2-only easter egg: Source SDK Base and SDK mods
  // never get weapon_physgun in their definitions, even via `give`.
  bool Load(const source::GameFileSystem& fs, std::string* missing = nullptr,
            bool allowPhysgun = false) {
    defs_.clear();
    GameSkill().Load(fs);  // the damages and ammunition maxima
    for (const std::string& c : WeaponClasses()) {
      if (!allowPhysgun && c == "weapon_physgun") continue;
      WeaponDef d;
      if (!LoadWeaponScript(fs, c, d) && !DefaultWeaponDef(c, d)) {
        if (missing) *missing += c + " ";
        continue;
      }
      defs_.push_back(d);
    }
    clip_.assign(defs_.size(), 0);
    owned_.assign(defs_.size(), false);
    return !defs_.empty();
  }

  void Reset() {
    owned_.assign(defs_.size(), false);
    clip_.assign(defs_.size(), 0);
    ammo_.clear();
    cur_ = pending_ = last_ = -1;
    open_ = false;
    hl_ = -1;
    nextFire_ = reloadLeft_ = switchLeft_ = kick_ = 0.f;
    nextSecondary_ = orbCharge_ = primaryCharge_ = 0.f;
    reloadStage_ = 0;
    zoomed_ = false;
    zoomLevel_ = 0;
    sounds_.clear();
  }

  const std::vector<WeaponDef>& All() const { return defs_; }
  bool Owns(int i) const { return i >= 0 && i < (int)owned_.size() && owned_[(size_t)i]; }
  const WeaponDef* Current() const { return cur_ >= 0 ? &defs_[(size_t)cur_] : nullptr; }
  int CurrentIndex() const { return cur_; }

  // impulse 101: the single player list, the full ammunition
  void GiveAll() {
    for (size_t i = 0; i < defs_.size(); i++)
      if (GivenByImpulse101(defs_[i].cls)) {
        owned_[i] = true;
        clip_[i] = std::max(0, defs_[i].clip);
      }
    for (const WeaponDef& d : defs_) {
      if (!d.ammo.empty() && d.ammo != "None") ammo_[d.ammo] = AmmoMax(d.ammo);
      if (!d.ammo2.empty()) ammo_[d.ammo2] = AmmoMax(d.ammo2);
    }
    if (cur_ < 0) Select(IndexOf("weapon_pistol"));
  }

  // give one weapon by class (a pickup, the `give` command): a full magazine
  // when clip < 0; reserve < 0 keeps the current ammo, otherwise sets it
  bool GiveWeapon(const std::string& cls, int clip = -1, int reserve = -1, bool select = false) {
    const int i = IndexOf(cls);
    if (i < 0) return false;
    const WeaponDef& d = defs_[(size_t)i];
    owned_[(size_t)i] = true;
    clip_[(size_t)i] = clip >= 0 ? clip : std::max(0, d.clip);
    if (!d.ammo.empty() && d.ammo != "None") {
      if (reserve >= 0) ammo_[d.ammo] = reserve;
      else if (AmmoOf(d.ammo) <= 0) ammo_[d.ammo] = AmmoMax(d.ammo);
    }
    if (!d.ammo2.empty() && reserve < 0 && AmmoOf(d.ammo2) <= 0) ammo_[d.ammo2] = AmmoMax(d.ammo2);
    if (select || cur_ < 0) Select(i);
    return true;
  }
  // drop the held weapon: its class, clip and reserve come back for the world
  // pickup, the weapon leaves the list and the next best one is drawn
  bool DropCurrent(std::string* cls, int* clip, int* reserve) {
    if (cur_ < 0) return false;
    const WeaponDef& d = defs_[(size_t)cur_];
    if (cls) *cls = d.cls;
    if (clip) *clip = clip_[(size_t)cur_];
    if (reserve) *reserve = !d.ammo.empty() && d.ammo != "None" ? AmmoOf(d.ammo) : 0;
    owned_[(size_t)cur_] = false;
    clip_[(size_t)cur_] = 0;
    cur_ = pending_ = last_ = -1;
    reloadLeft_ = 0.f;
    reloadStage_ = 0;
    orbCharge_ = primaryCharge_ = 0.f;
    zoomed_ = false;
    zoomLevel_ = 0;
    const int best = BestWeapon();
    if (best >= 0) {
      cur_ = best;
      switchLeft_ = 0.5f;
      raising_ = true;
      drawnEvent_ = true;
    }
    return true;
  }
  // save/load: the owned flags, magazines, ammo pool and selection. The
  // definitions are the game scripts, so only the state is written.
  WeaponSaveState Snapshot() const {
    WeaponSaveState s;
    for (size_t i = 0; i < defs_.size(); i++) {
      s.owned.emplace_back(defs_[i].cls, owned_[i]);
      s.clips.emplace_back(defs_[i].cls, clip_[i]);
    }
    s.ammo = ammo_;
    if (cur_ >= 0) s.current = defs_[(size_t)cur_].cls;
    if (last_ >= 0) s.last = defs_[(size_t)last_].cls;
    return s;
  }
  bool Restore(const WeaponSaveState& s) {
    owned_.assign(defs_.size(), false);
    clip_.assign(defs_.size(), 0);
    ammo_.clear();
    for (const auto& [cls, own] : s.owned) {
      const int i = IndexOf(cls);
      if (i >= 0) owned_[(size_t)i] = own;
    }
    for (const auto& [cls, clip] : s.clips) {
      const int i = IndexOf(cls);
      if (i >= 0) clip_[(size_t)i] = clip;
    }
    ammo_ = s.ammo;
    pending_ = -1;
    cur_ = IndexOf(s.current);
    last_ = IndexOf(s.last);
    if (cur_ < 0) {
      for (size_t i = 0; i < owned_.size(); i++)
        if (owned_[i]) { cur_ = (int)i; break; }
    }
    reloadLeft_ = switchLeft_ = kick_ = 0.f;
    nextFire_ = nextSecondary_ = orbCharge_ = primaryCharge_ = 0.f;
    reloadStage_ = 0;
    zoomed_ = false;
    zoomLevel_ = 0;
    drawnEvent_ = holsterEvent_ = false;
    return !defs_.empty();
  }

  // remove a class from the inventory (save/load tests and death drops)
  bool RevokeWeapon(const std::string& cls) {
    const int i = IndexOf(cls);
    if (i < 0) return false;
    owned_[(size_t)i] = false;
    clip_[(size_t)i] = 0;
    if (cur_ == i) {
      cur_ = pending_ = last_ = -1;
      const int best = BestWeapon();
      if (best >= 0) cur_ = best;
    }
    return true;
  }
  int ClipOf(const std::string& cls) const {
    const int i = IndexOf(cls);
    return i >= 0 ? clip_[(size_t)i] : -1;
  }
  int ReserveOf(const std::string& cls) const {
    const int i = IndexOf(cls);
    return i >= 0 && !defs_[(size_t)i].ammo.empty() ? AmmoOf(defs_[(size_t)i].ammo) : 0;
  }

  // a spawn's equipment (CS: the knife, the team's pistol, a gun): these weapons
  // with full magazines and the most ammunition; the last one is held
  void GiveLoadout(const std::vector<std::string>& classes) {
    Reset();
    int last = -1;
    for (const std::string& c : classes) {
      const int i = IndexOf(c);
      if (i < 0) continue;
      owned_[(size_t)i] = true;
      clip_[(size_t)i] = std::max(0, defs_[(size_t)i].clip);
      const WeaponDef& d = defs_[(size_t)i];
      if (!d.ammo.empty() && d.ammo != "None") ammo_[d.ammo] = AmmoMax(d.ammo);
      last = i;
    }
    if (last >= 0) Select(last);
  }
  // the reload time of a weapon (the view model's ACT_VM_RELOAD length)
  void SetReloadTime(int i, float seconds) {
    if (i >= 0 && (size_t)i < defs_.size() && seconds > 0.1f) defs_[(size_t)i].reload = seconds;
  }
  // a headless test hook: empty a weapon to verify the auto-switch
  // an ammo item's GiveAmmo: add up to the skill table's maximum, return the
  // amount actually added (the item is consumed only when it was useful)
  int AddAmmo(const std::string& ammo, int amount) {
    if (ammo.empty() || ammo == "None" || amount <= 0) return 0;
    const int max = AmmoMax(ammo);
    const int before = AmmoOf(ammo);
    const int after = std::min(max, before + amount);
    if (after <= before) return 0;
    ammo_[ammo] = after;
    return after - before;
  }

  void SetAmmo(const std::string& cls, int clip, int reserve) {
    const int i = IndexOf(cls);
    if (i < 0) return;
    clip_[(size_t)i] = std::max(0, clip);
    if (!defs_[(size_t)i].ammo.empty() && defs_[(size_t)i].ammo != "None")
      ammo_[defs_[(size_t)i].ammo] = std::max(0, reserve);
  }
  void SetSecondaryAmmo(const std::string& cls, int count) {
    const int i = IndexOf(cls);
    if (i >= 0 && !defs_[(size_t)i].ammo2.empty()) ammo_[defs_[(size_t)i].ammo2] = std::max(0, count);
  }
  // a headless test hook: install weapon definitions without a game file
  // system. Every definition becomes owned and its magazine full.
  void SetDefinitionsForTest(std::vector<WeaponDef> defs) {
    defs_ = std::move(defs);
    owned_.assign(defs_.size(), true);
    clip_.assign(defs_.size(), 0);
    for (size_t i = 0; i < defs_.size(); i++) clip_[i] = std::max(0, defs_[i].clip);
    ammo_.clear();
    for (const WeaponDef& d : defs_) {
      if (!d.ammo.empty() && d.ammo != "None") ammo_[d.ammo] = AmmoMax(d.ammo);
      if (!d.ammo2.empty()) ammo_[d.ammo2] = AmmoMax(d.ammo2);
    }
    sounds_.clear();
    cur_ = 0;
    pending_ = last_ = -1;
    open_ = false;
    hl_ = -1;
    nextFire_ = reloadLeft_ = switchLeft_ = kick_ = 0.f;
    nextSecondary_ = orbCharge_ = primaryCharge_ = 0.f;
    reloadStage_ = 0;
    zoomed_ = false;
    zoomLevel_ = 0;
  }

  // the crossbow scope / sniper scope (and the FOV the game reads)
  bool Zoomed() const {
    if (cur_ < 0) return false;
    const WeaponDef& d = defs_[(size_t)cur_];
    return (zoomed_ && d.secondary == WeaponDef::Secondary::Zoom) ||
           (zoomLevel_ > 0 && d.secondary == WeaponDef::Secondary::ZoomCycle);
  }
  float ZoomFov() const {
    if (cur_ < 0) return 20.f;
    const WeaponDef& d = defs_[(size_t)cur_];
    if (d.secondary == WeaponDef::Secondary::ZoomCycle && zoomLevel_ >= 2) return d.zoomFov2;
    return d.zoomFov;
  }
  // the RPG's laser guide is always on in single player while the launcher is out
  bool RpgLaserActive() const {
    const WeaponDef* d = Current();
    return d && d->secondary == WeaponDef::Secondary::RpgLaser;
  }
  // the shotgun is in its one-shell reload sequence
  bool ShellReloading() const { return reloadStage_ != 0; }

  int IndexOf(const std::string& cls) const {
    for (size_t i = 0; i < defs_.size(); i++)
      if (defs_[i].cls == cls) return (int)i;
    return -1;
  }

  // the owned weapons in HUD order (bucket, then place)
  std::vector<int> Ordered() const {
    std::vector<int> o;
    for (size_t i = 0; i < defs_.size(); i++)
      if (owned_[i]) o.push_back((int)i);
    std::sort(o.begin(), o.end(), [this](int a, int b) {
      const WeaponDef &x = defs_[(size_t)a], &y = defs_[(size_t)b];
      return x.bucket != y.bucket ? x.bucket < y.bucket : x.pos < y.pos;
    });
    return o;
  }

  // HudAmmo: the magazine (or the ammunition of a weapon without one), <0 hides it
  int HudClip() const {
    const WeaponDef* d = Current();
    if (!d || d->kind == WeaponDef::Kind::Physcannon) return -1;  // the gravity gun has no counter
    if (d->clip > 0) return clip_[(size_t)cur_];
    if (d->ammo.empty() || d->ammo == "None") return -1;
    return AmmoOf(d->ammo);
  }
  int HudReserve() const {
    const WeaponDef* d = Current();
    return d && d->kind != WeaponDef::Kind::Physcannon && d->clip > 0 && !d->ammo.empty() && d->ammo != "None"
               ? AmmoOf(d->ammo)
               : -1;
  }

  // HudAmmoSecondary: the secondary ammunition of a weapon that has one, else -1
  int HudSecondary() const {
    const WeaponDef* d = Current();
    return d && !d->ammo2.empty() ? AmmoOf(d->ammo2) : -1;
  }
  // the held weapon's magazine size (CHUDQuickInfo's GetMaxClip1), -1 without one
  int ClipMax() const {
    const WeaponDef* d = Current();
    return d ? d->clip : -1;
  }
  int Clip() const { return cur_ >= 0 ? clip_[(size_t)cur_] : -1; }

  // ---- the selection panel (CBaseHudWeaponSelection) ----
  bool SelectionOpen() const { return open_; }
  int Highlight() const { return hl_; }

  // a slot key (1..6): opens the panel on that bucket, or moves on to the next
  // weapon of it; with fastSwitch the weapon is taken at once
  void SlotKey(int slot, bool fastSwitch) {
    selInput_ = time_;  // CHudWeaponSelection::SELECTION_TIMEOUT_THRESHOLD
    const int b = slot - 1;
    const std::vector<int> list = InBucket(b);
    QueueSound("Player.WeaponSelectionMoveSlot");
    if (list.empty()) return;
    const int from = open_ ? hl_ : cur_;
    int target = list[0];
    if (from >= 0 && defs_[(size_t)from].bucket == b)
      for (size_t k = 0; k < list.size(); k++)
        if (list[k] == from) target = list[(k + 1) % list.size()];
    if (fastSwitch) {
      Select(target);
      return;
    }
    if (!open_) {
      open_ = true;
      QueueSound("Player.WeaponSelectionOpen");
    }
    hl_ = target;
  }

  // the wheel (invprev / invnext): opens the panel, or moves the highlight
  void Cycle(int dir, bool fastSwitch) {
    selInput_ = time_;
    const std::vector<int> o = Ordered();
    if (o.empty()) {
      QueueSound("Player.DenyWeaponSelection");
      return;
    }
    QueueSound("Player.WeaponSelectionMoveSlot");
    const int from = open_ ? hl_ : cur_;
    size_t at = 0;
    for (size_t k = 0; k < o.size(); k++)
      if (o[k] == from) at = k;
    const size_t n = o.size();
    const int target = o[(at + (dir > 0 ? 1 : n - 1)) % n];
    if (fastSwitch) {
      Select(target);
      return;
    }
    if (!open_) {
      open_ = true;
      QueueSound("Player.WeaponSelectionOpen");
    }
    hl_ = target;
  }

  // +attack while the panel is open: takes the highlighted weapon, the panel closes
  void Confirm() {
    if (!open_) return;
    selInput_ = time_;
    open_ = false;
    if (hl_ < 0 || !Owns(hl_)) {
      QueueSound("Player.DenyWeaponSelection");
      return;
    }
    if (hl_ == cur_) return;
    QueueSound("Player.WeaponSelected");
    Select(hl_);
  }

  // Esc or cancelselect: closes the panel without a change
  void Cancel() {
    if (!open_) return;
    open_ = false;
    QueueSound("Player.WeaponSelectionClose");
  }

  // lastinv: back to the weapon held before
  bool SelectLast() { return last_ >= 0 && Select(last_); }

  // the pickup controller gives the weapon it holstered back: an attempted
  // switch made while the hands were full must not survive the drop
  void CancelPendingSwitch() { pending_ = -1; }

  // a weapon sound, optionally scheduled in the future (Source's
  // WeaponSound(name, scheduledTime) for the catch-up shots of a fast gun)
  void QueueSound(const std::string& name, float delay = 0.f) {
    if (!name.empty()) sounds_.emplace_back(name, time_ + std::max(0.f, delay));
  }
  // the sounds due this frame (UI and weapon sounds): the caller plays them;
  // a catch-up shot's later SINGLE stays queued until its scheduled time
  std::vector<std::string> TakeSounds() {
    std::vector<std::string> out;
    for (auto it = sounds_.begin(); it != sounds_.end();) {
      if (it->second <= time_) {
        out.push_back(it->first);
        it = sounds_.erase(it);
      } else {
        ++it;
      }
    }
    return out;
  }

  // the switch: the old weapon lowers, the new one rises
  bool Select(int i) {
    if (!Owns(i) || i == cur_ || i == pending_) return false;
    pending_ = i;
    reloadLeft_ = 0.f;
    reloadStage_ = 0;
    orbCharge_ = primaryCharge_ = 0.f;
    zoomed_ = false;  // CWeaponCrossbow::Holster stops the scope effect
    zoomLevel_ = 0;
    switchLeft_ = cur_ >= 0 ? 0.35f : 0.f;
    if (cur_ >= 0) holsterEvent_ = true;
    if (cur_ < 0) {
      cur_ = i;
      pending_ = -1;
      switchLeft_ = 0.5f;
      raising_ = true;
      drawnEvent_ = true;
    }
    return true;
  }

  // per frame: the trigger (+attack, held for the automatic guns), the reload
  // attack2Pressed is the press edge of +attack2 (the crossbow's zoom toggle);
  // the other secondary attacks repeat while held, as in ItemPostFrame
  void Update(float dt, bool attackHeld, bool attackPressed, bool reloadPressed, WeaponEvents& ev,
              bool attack2Held = false, int waterLevel = 0, bool attack2Pressed = false) {
    ev = WeaponEvents{};
    ev.drawn = drawnEvent_;
    ev.holster = holsterEvent_;
    ev.zoomed = zoomed_;
    drawnEvent_ = holsterEvent_ = false;
    time_ += dt;
    kick_ = std::max(0.f, kick_ - dt * 6.f);
    // CHudWeaponSelection: the panel hides 0.5 s after the last selection input
    if (open_ && time_ - selInput_ > 0.5f) open_ = false;
    if (switchLeft_ > 0.f) {
      pull_ = 0;  // a switch drops the drawback
      redrawLeft_ = 0.f;
      switchLeft_ -= dt;
      if (switchLeft_ <= 0.f) {
        if (pending_ >= 0) {
          last_ = cur_;
          cur_ = pending_;
          pending_ = -1;
          switchLeft_ = 0.5f;
          raising_ = true;
          ev.drawn = true;
        } else {
          switchLeft_ = 0.f;
          raising_ = false;
        }
      }
      return;
    }
    const WeaponDef* d = Current();
    if (!d || open_) return;  // the panel takes the attack button
    // CWeaponAR2::ItemPostFrame: the delayed combine ball leaves 0.5 s after the
    // press even if the button was released; the weapon cannot fire meanwhile
    if (orbCharge_ > 0.f && time_ >= orbCharge_) {
      orbCharge_ = 0.f;
      if (AmmoOf(d->ammo2) > 0) {
        ammo_[d->ammo2] = std::max(0, AmmoOf(d->ammo2) - 1);  // RemoveAmmo(1, m_iSecondaryAmmoType)
        ev.firedSecondary = true;
        ev.secondaryKind = (int)WeaponDef::Secondary::Ar2Orb;
        ev.def = d;
        QueueSound(d->sndDouble.empty() ? d->sndSingle : d->sndDouble);
        nextFire_ = time_ + 0.5f;
        nextSecondary_ = time_ + 1.0f;
      } else {
        ev.secondaryDry = true;
        ev.def = d;
        QueueSound(d->sndEmpty);
        nextSecondary_ = time_ + 0.5f;
      }
      return;
    }
    // CBaseCombatWeapon::ItemPostFrame: at WL_Eyes (3) a secondary that cannot
    // fire underwater plays EMPTY, then a primary that cannot fire does too for
    // 0.2 s. The secondary is checked first, as the base does.
    // the thrown weapons have their own pull/throw code and do not go through
    // the base ItemPostFrame water gate
    if (d->kind != WeaponDef::Kind::Thrown) {
      if (waterLevel >= 3 && attack2Held && !d->altFiresUnderwater) {
        if (time_ >= nextSecondary_) {
          QueueSound(d->sndEmpty);
          ev.secondaryDry = true;
          ev.def = d;
          nextSecondary_ = time_ + 0.5f;
        }
        return;
      }
      if (waterLevel >= 3 && !d->firesUnderwater && attackHeld) {
        QueueSound(d->sndEmpty);
        ev.dryFire = true;
        ev.def = d;
        nextFire_ = time_ + 0.2f;
        return;
      }
    }
    // CBaseCombatWeapon::ItemPostFrame / CHLCombatWeapon: an unusable weapon
    // with no ammunition at all switches to the best owned one (WeaponData's
    // "weight" decides, like CBasePlayer::SwitchToNextBestWeapon)
    if (!attackHeld && !attack2Held && time_ >= nextFire_ && !HasAnyAmmo(*d)) {
      const int best = BestWeapon();
      if (best >= 0 && best != cur_) {
        Select(best);
        nextFire_ = time_ + 0.3f;
        return;
      }
    }
    // the thrown weapons have their own pull/throw state machine
    if (d->kind == WeaponDef::Kind::Thrown) {
      ThrownUpdate(*d, dt, attackHeld, attack2Held, ev);
      return;
    }
    // the secondary attack has priority over the primary (base ItemPostFrame)
    if (SecondaryAttack(*d, attack2Held, attack2Pressed, ev)) return;
    // no trigger here: the gravity gun and the GMod physgun are driven by the
    // game loop (grab/punt/freeze/rotate), not by the generic gun path
    if (d->kind == WeaponDef::Kind::None || d->kind == WeaponDef::Kind::Physcannon ||
        d->kind == WeaponDef::Kind::Physgun)
      return;
    // CWeaponExtinguisher/CWeaponImmolator: a jet tick that spends ammo; the
    // main casts the cone and ignites/extinguishes the fires
    if (d->kind == WeaponDef::Kind::Spray) {
      if (!attackHeld || time_ < nextFire_) return;
      if (AmmoOf(d->ammo) <= 0) {
        QueueSound(d->sndEmpty);
        ev.dryFire = true;
        ev.def = d;
        nextFire_ = time_ + 0.2f;
        return;
      }
      ammo_[d->ammo] = std::max(0, AmmoOf(d->ammo) - 1);
      nextFire_ = time_ + std::max(0.05f, d->rate);
      ev.spray = true;
      ev.def = d;
      return;
    }
    // CWeaponCGuard::PrimaryAttack: press starts a 1 s charge; the blast leaves
    // when the charge ends even if the button was released
    bool chargedReady = false;
    if (d->chargeDelay > 0.f) {
      if (primaryCharge_ > 0.f) {
        if (time_ < primaryCharge_) return;
        primaryCharge_ = 0.f;
        chargedReady = true;
      } else if (attackPressed) {
        primaryCharge_ = time_ + d->chargeDelay;
        ev.primaryChargeStarted = true;
        ev.def = d;
        if (!d->sndSpecial.empty()) QueueSound(d->sndSpecial);
        nextFire_ = time_ + d->chargeDelay;
        return;
      }
    }
    // HL2's sk_auto_reload_time (3 s): an idle weapon with an empty magazine
    // reloads by itself; a dry fire starts it sooner. The crossbow (and any
    // m_bMustReload weapon) reloads as soon as its fire animation is over.
    const bool autoWait = d->autoReloadAfterShot ? time_ >= nextFire_ : time_ - lastShot_ >= 3.f;
    if (reloadLeft_ <= 0.f && d->clip > 0 && clip_[(size_t)cur_] == 0 &&
        !attackHeld && !reloadPressed && AmmoOf(d->ammo) > 0 && autoWait) {
      StartReload(*d, ev);
      return;
    }
    // the shotgun may interrupt a shell reload to fire if a shell is ready
    if (reloadLeft_ > 0.f && d->shellReload && attackHeld && clip_[(size_t)cur_] > 0) {
      reloadLeft_ = 0.f;
      reloadStage_ = 0;
    }
    if (reloadLeft_ > 0.f) {
      reloadLeft_ -= dt;
      if (reloadLeft_ > 0.f) return;
      reloadLeft_ = 0.f;
      if (!d->shellReload) {
        const int need = d->clip - clip_[(size_t)cur_];
        int& reserve = ammo_[d->ammo];
        const int take = std::min(need, reserve);
        clip_[(size_t)cur_] += take;
        reserve -= take;
      } else {
        // CWeaponShotgun::Reload: one shell per sequence, then ACT_SHOTGUN_RELOAD_FINISH
        if (reloadStage_ == 3) {
          reloadStage_ = 0;
        } else {
          if (clip_[(size_t)cur_] < d->clip && AmmoOf(d->ammo) > 0) {
            clip_[(size_t)cur_]++;
            ammo_[d->ammo] = std::max(0, AmmoOf(d->ammo) - 1);
          }
          if (clip_[(size_t)cur_] < d->clip && AmmoOf(d->ammo) > 0) {
            reloadStage_ = 2;
            reloadLeft_ = d->reload;
            ev.reloadShell = true;
            QueueSound(d->sndReload);
          } else {
            reloadStage_ = 3;
            reloadLeft_ = 0.35f;
            ev.reloadEnd = true;
            ev.def = d;
          }
        }
      }
      return;
    }
    if (reloadPressed && d->clip > 0 && clip_[(size_t)cur_] < d->clip && AmmoOf(d->ammo) > 0) {
      StartReload(*d, ev);
      return;
    }
    // CBaseCombatWeapon::ItemPostFrame: the time the trigger is held
    holdTime_ = attackHeld ? holdTime_ + dt : 0.f;
    // the pistol: the penalty decays while the trigger is up, and a new click may
    // fire as soon as 0.1 s after the last shot (ItemPostFrame's refire)
    if (d->coneMax > 0.f && !attackHeld && time_ > soonest_)
      penalty_ = std::clamp(penalty_ - dt, 0.f, 1.5f);
    if (d->clickRate > 0.f && !attackHeld && time_ > soonest_) nextFire_ = std::min(nextFire_, time_ - 0.1f);
    if (time_ < nextFire_ && !chargedReady) return;
    // ItemPostFrame fires whenever the trigger is down and the weapon is ready: a
    // held pistol, .357, shotgun or crowbar repeats at its own rate (no press edge)
    (void)attackPressed;
    if (!attackHeld && !chargedReady) return;
    // CBaseCombatWeapon::PrimaryAttack: one shot per elapsed fire interval since the
    // last one (a 13 Hz gun at 10 fps fires twice in a frame), capped by the magazine
    int shots = 0;
    if (d->automatic) {
      if (nextFire_ < time_ - d->rate) nextFire_ = time_;  // a fresh press starts now, not in the past
      while (nextFire_ <= time_ && shots < 16) { nextFire_ += d->rate; shots++; }
    } else {
      shots = 1;
      nextFire_ = time_ + d->rate;
    }
    if (d->clip > 0) {
      if (clip_[(size_t)cur_] <= 0) {
        ev.dryFire = true;
        ev.def = d;
        QueueSound(d->sndEmpty);
        nextFire_ = time_ + (d->clickRate > 0.f ? 0.2f : 0.3f);  // PISTOL_FASTEST_DRY_REFIRE_TIME
        if (AmmoOf(d->ammo) > 0) StartReload(*d, ev);
        return;
      }
      shots = std::min(shots, clip_[(size_t)cur_]);
      clip_[(size_t)cur_] -= shots;
      // CWeaponShotgun::PrimaryAttack: pump so long as some shells are left
      if (d->shellReload && clip_[(size_t)cur_] > 0) ev.pump = true;
    } else if (!d->ammo.empty() && d->ammo != "None") {  // fired straight from the ammunition (the RPG)
      if (AmmoOf(d->ammo) <= 0) {
        ev.dryFire = true;
        ev.def = d;
        QueueSound(d->sndEmpty);
        nextFire_ = time_ + 0.3f;
        return;
      }
      shots = std::min(shots, AmmoOf(d->ammo));
      ammo_[d->ammo] -= shots;
    }
    // the cone of these shots: the pistol's from its penalty before this shot
    float cone = d->cone;
    if (d->coneMax > 0.f) cone = d->cone + (d->coneMax - d->cone) * std::clamp(penalty_ / 1.5f, 0.f, 1.f);
    ev.coneSin = std::sin(cone * 0.5f * 3.14159265f / 180.f);
    if (d->clickRate > 0.f) {
      burst_ = time_ - lastShot_ > 0.5f ? 0 : burst_ + 1;  // m_nNumShotsFired
      soonest_ = time_ + d->clickRate;
      penalty_ += 0.2f * (float)shots;  // PISTOL_ACCURACY_SHOT_PENALTY_TIME (may pass the maximum)
    }
    lastShot_ = time_;
    ev.fired = true;
    ev.def = d;
    ev.shots = shots;
    ev.holdTime = holdTime_;
    ev.burst = burst_;
    ev.firstAccurate = d->cls == "weapon_shotgun";   // the primary's first pellet
    ev.hullPellets = d->pellets * shots > 1;         // odd pellets use a ±3 hull
    kick_ = d->kind == WeaponDef::Kind::Melee ? 0.6f : 1.f;
    if (!d->sndSingle.empty())
      for (int k = 0; k < (d->automatic ? shots : 1); k++)
        QueueSound(d->sndSingle, (float)k * d->rate);  // WeaponSound(SINGLE, scheduledTime)
  }

  // +attack2, the weapon's own SecondaryAttack. Returns true when it consumed
  // the frame (the primary is blocked, as ItemPostFrame's bFired does).
  bool SecondaryAttack(const WeaponDef& d, bool held, bool pressed, WeaponEvents& ev) {
    using S = WeaponDef::Secondary;
    if (d.secondary == S::None || d.secondary == S::RpgLaser) return false;
    if (d.secondary == S::Zoom) {
      // CWeaponCrossbow::CheckZoomToggle: the press toggles, the scope stays
      if (pressed) {
        zoomed_ = !zoomed_;
        ev.zoomChanged = true;
        ev.zoomed = zoomed_;
        ev.def = &d;
      }
      return false;  // the scope does not block the trigger
    }
    if (d.secondary == S::ZoomCycle) {
      // CWeaponSniperRifle::Zoom: 20 degrees, then 5, then back to none
      if (pressed) {
        const int levels = std::max(1, d.zoomLevels);
        zoomLevel_ = (zoomLevel_ + 1) % (levels + 1);
        ev.zoomChanged = true;
        ev.zoomed = zoomLevel_ > 0;
        ev.def = &d;
      }
      return false;
    }
    if (d.secondary == S::CycleMode) {
      // CWeaponAR1::SecondaryAttack: m_ROF cycles the RateOfFire/Damage tables
      if (!pressed) return false;
      if (!d.modeRate.empty()) {
        WeaponDef& dm = defs_[(size_t)cur_];
        dm.mode = (dm.mode + 1) % (int)dm.modeRate.size();
        dm.rate = dm.modeRate[(size_t)dm.mode];
        if ((size_t)dm.mode < dm.modeDamage.size()) dm.damage = dm.modeDamage[(size_t)dm.mode];
        ev.modeChanged = true;
        ev.def = &d;
        if (std::getenv("XS_WPNDIAG"))
          std::printf("[weapon] %s mode %d: rate %.2f damage %.0f\n", d.cls.c_str(), dm.mode, dm.rate, dm.damage);
      }
      nextSecondary_ = time_ + 0.1f;
      return true;
    }
    if (d.secondary == S::SlamDetonate) {
      if (!pressed) return false;
      ev.slamDetonate = true;
      ev.firedSecondary = true;
      ev.secondaryKind = (int)S::SlamDetonate;
      ev.def = &d;
      nextSecondary_ = time_ + 0.3f;
      return true;
    }
    if (d.secondary == S::Melee) {
      if (!held || time_ < nextSecondary_) return false;
      ev.firedSecondary = true;
      ev.secondaryMelee = true;
      ev.secondaryKind = (int)S::Melee;
      ev.def = &d;
      ev.holdTime = holdTime_;
      nextSecondary_ = time_ + d.rate;  // GetFireRate (the secondary's SequenceDuration is longer)
      kick_ = 0.6f;
      if (!d.sndSingle.empty()) QueueSound(d.sndSingle);  // CBaseHLBludgeonWeapon::Swing
      return true;
    }
    if (d.secondary == S::ShotgunDouble) {
      if (!held || time_ < nextSecondary_) return false;
      // a reload may be interrupted only when two shells are already in the gun
      if (reloadLeft_ > 0.f && clip_[(size_t)cur_] < 2) return false;
      if (clip_[(size_t)cur_] < 2) {
        ev.secondaryDry = true;
        ev.def = &d;
        QueueSound(d.sndEmpty);
        nextSecondary_ = time_ + 0.2f;
        return true;
      }
      reloadLeft_ = 0.f;
      reloadStage_ = 0;
      clip_[(size_t)cur_] -= 2;
      ev.firedSecondary = true;
      ev.secondaryKind = (int)S::ShotgunDouble;
      ev.secondaryPellets = d.secondaryPellets > 0 ? d.secondaryPellets : 12;
      ev.secondaryConeSin = std::sin(d.secondaryCone * 0.5f * 3.14159265f / 180.f);
      ev.def = &d;
      if (!d.sndDouble.empty()) QueueSound(d.sndDouble);
      if (clip_[(size_t)cur_] > 0) ev.pump = true;
      nextFire_ = time_ + d.secondaryRate;
      nextSecondary_ = nextFire_;
      kick_ = 1.f;
      return true;
    }
    if (d.secondary == S::SmgGrenade) {
      if (!held || time_ < nextSecondary_) return false;
      // base ItemPostFrame: UsesSecondaryAmmo with no rounds plays EMPTY at 0.5 s
      if (AmmoOf(d.ammo2) <= 0) {
        ev.secondaryDry = true;
        ev.def = &d;
        QueueSound(d.sndEmpty);
        nextSecondary_ = time_ + 0.5f;
        return true;
      }
      ammo_[d.ammo2] = std::max(0, AmmoOf(d.ammo2) - d.secondaryAmmoUse);
      reloadLeft_ = 0.f;
      reloadStage_ = 0;  // CWeaponSMG1::SecondaryAttack clears m_bInReload
      ev.firedSecondary = true;
      ev.secondaryKind = (int)S::SmgGrenade;
      ev.def = &d;
      if (!d.sndDouble.empty()) QueueSound(d.sndDouble);
      nextFire_ = time_ + 0.5f;
      nextSecondary_ = time_ + 1.0f;
      kick_ = 1.f;
      return true;
    }
    if (d.secondary == S::Ar2Orb) {
      if (!held || time_ < nextSecondary_ || orbCharge_ > 0.f) return false;
      if (AmmoOf(d.ammo2) <= 0) {
        ev.secondaryDry = true;
        ev.def = &d;
        QueueSound(d.sndEmpty);
        nextSecondary_ = time_ + 0.5f;
        return true;
      }
      // CWeaponAR2::SecondaryAttack: ACT_VM_FIDGET and the 0.5 s delayed shot
      orbCharge_ = time_ + d.secondaryDelay;
      reloadLeft_ = 0.f;
      reloadStage_ = 0;
      if (std::getenv("XS_WPNDIAG"))
        std::printf("[weapon] AR2 charge started (secondary ammo %d)\n", AmmoOf(d.ammo2));
      ev.secondaryCharge = true;
      ev.def = &d;
      if (!d.sndSpecial.empty()) QueueSound(d.sndSpecial);
      nextFire_ = time_ + 0.5f;
      nextSecondary_ = time_ + 0.5f;
      return true;
    }
    return false;
  }

  void StartReload(const WeaponDef& d, WeaponEvents& ev) {
    reloadLeft_ = d.reload;
    reloadStage_ = d.shellReload ? 1 : 0;
    ev.reloadStart = true;
    ev.def = &d;
    QueueSound(d.sndReload);
  }

  // CWeaponFrag / CWeaponBugBait (сверено, код свой): a press starts the
  // drawback (the pullback activity); once it is finished (the sequence: about
  // half a second) a release throws; then RETHROW_DELAY and the redraw
  // (ACT_VM_DRAW) while ammunition is left. The bait has no ammunition and
  // its secondary squeezes it (Weapon_Bugbait.Splat).
  void ThrownUpdate(const WeaponDef& d, float dt, bool atk, bool atk2, WeaponEvents& ev) {
    const bool frag = d.cls == "weapon_frag";
    if (redrawLeft_ > 0.f) {
      redrawLeft_ -= dt;
      if (redrawLeft_ <= 0.f) {
        redrawLeft_ = 0.f;
        if (!frag || AmmoOf(d.ammo) > 0) ev.drawn = true;
      }
      return;
    }
    if (time_ < nextFire_) return;
    if (pull_ == 0) {
      if (frag && AmmoOf(d.ammo) <= 0) return;
      if (atk) { pull_ = 1; pullTime_ = 0.f; ev.pullback = 1; ev.def = &d; }
      else if (atk2) {
        if (!frag) {  // the bait's squeeze
          ev.squeezed = true;
          ev.def = &d;
          QueueSound("Weapon_Bugbait.Splat");
          nextFire_ = time_ + 1.f;
          return;
        }
        pull_ = 2; pullTime_ = 0.f; ev.pullback = 2; ev.def = &d;
      }
      return;
    }
    pullTime_ += dt;
    const bool held = pull_ == 1 ? atk : atk2;
    if (held || pullTime_ < 0.5f) return;  // m_fDrawbackFinished
    ev.thrown = pull_;
    ev.def = &d;
    ev.fired = true;
    pull_ = 0;
    if (frag) ammo_[d.ammo] = std::max(0, AmmoOf(d.ammo) - 1);
    if (!d.sndSingle.empty()) QueueSound(ev.thrown == 2 && !d.sndDouble.empty() ? d.sndDouble : d.sndSingle);
    nextFire_ = time_ + d.rate;
    redrawLeft_ = d.rate;
  }

  // the redraw of a thrown weapon waits for the throw's own sequence
  // (CWeaponFrag::ItemPostFrame: m_bRedraw, then IsViewModelSequenceFinished)
  void SetRedraw(float seconds) { redrawLeft_ = std::max(redrawLeft_, seconds); }
  // Source derives the reload duration from SequenceDuration(ACT_VM_RELOAD);
  // the view model's animation length is known only after the caller plays it
  void SetReloadFromAnim(float seconds) {
    if (reloadLeft_ > 0.f && seconds > 0.1f) reloadLeft_ = std::clamp(seconds, 0.1f, 10.f);
  }

  // 0 = raised, 1 = fully lowered (the switch animation)
  float Lowered() const {
    if (switchLeft_ <= 0.f) return 0.f;
    return raising_ ? std::clamp(switchLeft_ / 0.5f, 0.f, 1.f) : 1.f - std::clamp(switchLeft_ / 0.35f, 0.f, 1.f);
  }
  float Kick() const { return kick_; }
  float ReloadLeft() const { return reloadLeft_; }

  private:
  bool HasAnyAmmo(const WeaponDef& d) const {
    if (d.kind == WeaponDef::Kind::Melee || d.kind == WeaponDef::Kind::Physcannon ||
        d.kind == WeaponDef::Kind::Physgun)
      return true;
    if (d.clip > 0 && clip_[(size_t)cur_] > 0) return true;
    return !d.ammo.empty() && d.ammo != "None" && AmmoOf(d.ammo) > 0;
  }
  int BestWeapon() const {
    int best = -1;
    for (int i : Ordered()) {
      if (i == cur_ || !HasAnyAmmoAt(defs_[(size_t)i], i)) continue;
      if (best < 0) { best = i; continue; }
      const WeaponDef& a = defs_[(size_t)best], &b = defs_[(size_t)i];
      if (b.weight > a.weight ||
          (b.weight == a.weight && (b.bucket < a.bucket ||
                                    (b.bucket == a.bucket && b.pos < a.pos))))
        best = i;
    }
    return best;
  }
  bool HasAnyAmmoAt(const WeaponDef& d, int idx) const {
    if (d.kind == WeaponDef::Kind::Melee || d.kind == WeaponDef::Kind::Physcannon ||
        d.kind == WeaponDef::Kind::Physgun)
      return true;
    if (d.clip > 0 && clip_[(size_t)idx] > 0) return true;
    return !d.ammo.empty() && d.ammo != "None" && AmmoOf(d.ammo) > 0;
  }
  std::vector<int> InBucket(int b) const {
    std::vector<int> out;
    for (int i : Ordered())
      if (defs_[(size_t)i].bucket == b) out.push_back(i);
    return out;
  }
  int AmmoOf(const std::string& a) const {
    if (a.empty() || a == "None") return 0;
    auto it = ammo_.find(a);
    return it == ammo_.end() ? 0 : it->second;
  }

  std::vector<WeaponDef> defs_;
  std::vector<bool> owned_;
  std::vector<int> clip_;
  std::map<std::string, int> ammo_;
  std::vector<std::pair<std::string, float>> sounds_;  // name, due time
  int cur_ = -1, last_ = -1, pending_ = -1;
  bool open_ = false;
  int hl_ = -1;  // the highlighted weapon while the panel is open
  float selInput_ = 0.f;  // the last selection input (the panel's 0.5 s timeout)
  float time_ = 0.f, nextFire_ = 0.f, reloadLeft_ = 0.f, switchLeft_ = 0.f, kick_ = 0.f;
  int pull_ = 0;            // the thrown weapon's drawback: 0 none, 1 primary, 2 secondary
  float pullTime_ = 0.f, redrawLeft_ = 0.f;
  float holdTime_ = 0.f;                                   // m_fFireDuration
  float penalty_ = 0.f, soonest_ = 0.f, lastShot_ = -1.f;  // the pistol's accuracy and refire
  int burst_ = 0;
  float nextSecondary_ = 0.f;  // m_flNextSecondaryAttack
  float orbCharge_ = 0.f;      // CWeaponAR2::m_flDelayedFire
  float primaryCharge_ = 0.f;  // CWeaponCGuard::m_flChargeTime
  int reloadStage_ = 0;        // 0 none, 1 shotgun start, 2 shell, 3 finish
  bool zoomed_ = false;        // CWeaponCrossbow::m_bInZoom
  int zoomLevel_ = 0;          // CWeaponSniperRifle::m_nZoomLevel
  bool raising_ = false;
  bool drawnEvent_ = false, holsterEvent_ = false;
};

// the first-person model: a v_*.mdl posed by its own animations each frame
// (the activity sequences: ACT_VM_DRAW, ACT_VM_PRIMARYATTACK, ACT_VM_RELOAD ...,
// back to ACT_VM_IDLE when a one-shot ends), skinned on the CPU and rebuilt in
// world space in front of the eye (dynamic meshes), drawn after a depth clear.
class ViewModel {
 public:
  using TextureFn = std::function<uint32_t(const std::string&)>;
  ~ViewModel() { Clear(nullptr); }

  void Clear(rhi::IRenderer* rend) {
    for (auto& [k, m] : models_)
      if (m)
        for (Part& p : m->parts)
          if (rend && p.mesh) rend->DestroyMesh(p.mesh);
    models_.clear();
  }

  // the model at a path, loaded on first use; false when the game lacks it
  bool Ready(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& path, const TextureFn& texture) {
    auto it = models_.find(path);
    if (it == models_.end()) it = models_.emplace(path, Load(rend, fs, path, texture)).first;
    return it->second != nullptr;
  }

  // the sequence of an activity starts now (unknown activities keep the current one);
  // returns false when the model has no such sequence
  // hold: the last frame stays when the sequence is over (a drawback held,
  // the empty hand after a throw, a holstered weapon) instead of the idle
  bool Play(const std::string& path, const std::string& activity, double now, bool hold = false) {
    Model* m = Find(path);
    if (!m) return false;
    const int seq = m->sk.FindSequence(activity);
    if (seq < 0) return false;
    m->seq = seq;
    m->start = now;
    m->lastCycle = 0.f;
    m->hold = hold;
    return true;
  }
  // the length of an activity's sequence in seconds (0: none)
  float Duration(const std::string& path, const std::string& activity) {
    Model* m = Find(path);
    if (!m) return 0.f;
    const int seq = m->sk.FindSequence(activity);
    return seq >= 0 ? m->sk.Duration(seq) : 0.f;
  }
  bool Has(const std::string& path, const std::string& activity) {
    Model* m = Find(path);
    return m && m->sk.FindSequence(activity) >= 0;
  }
  // the activity currently posed (to avoid restarting an idle/lowered loop)
  std::string CurrentActivity(const std::string& path) {
    Model* m = Find(path);
    return m && m->seq >= 0 && (size_t)m->seq < m->sk.sequences.size() ? m->sk.sequences[(size_t)m->seq].activity
                                                                      : std::string();
  }

  // the pose of this frame; eye, forward, left and up are the view model's own
  // origin and axes (the eye moved by the bob and the lag)
  // mirrored: a left-handed model (BuiltRightHanded 0) drawn for the right hand
  void Upload(rhi::IRenderer* rend, const std::string& path, double now, const Vec3& eye, const Vec3& fwd,
              const Vec3& leftIn, const Vec3& up, const Vec3 cube[6], bool haveCube, bool mirrored = false) {
    Model* mp = Find(path);
    if (!mp) return;
    mirrored_ = mirrored;
    const Vec3 left = mirrored ? leftIn * -1.f : leftIn;
    Model& m = *mp;
    if (m.seq < 0) {
      m.seq = m.sk.FindSequence("ACT_VM_IDLE");
      m.start = now;
    }
    float frame = 0.f;
    if (m.seq >= 0) {
      const auto& sq = m.sk.sequences[(size_t)m.seq];
      const float dur = m.sk.Duration(m.seq);
      const auto& an = sq.anim >= 0 && (size_t)sq.anim < m.sk.anims.size() ? m.sk.anims[(size_t)sq.anim]
                                                                             : StudioSkeleton::Anim{};
      float t = (float)(now - m.start);
      if (!sq.loop && dur > 0.f && t >= dur) {
        // a one-shot is over: the idle (or its last frame, when held)
        const int idle = m.hold ? -1 : m.sk.FindSequence("ACT_VM_IDLE");
        if (idle >= 0 && idle != m.seq) {
          m.seq = idle;
          m.start = now;
          t = 0.f;
        } else {
          t = dur;
        }
      }
      const auto& cur = m.sk.sequences[(size_t)m.seq];
      const float d2 = m.sk.Duration(m.seq);
      const int an2 = cur.anim;
      const float fps = an2 >= 0 && (size_t)an2 < m.sk.anims.size() ? m.sk.anims[(size_t)an2].fps : an.fps;
      if (cur.loop && d2 > 0.f) t = std::fmod(t, d2);
      frame = t * fps;
      // the sequence's events crossed this frame (muzzle flashes, sounds)
      const float cycle = d2 > 0.f ? std::clamp(t / d2, 0.f, 1.f) : 1.f;
      for (const auto& e : cur.events)
        if ((e.cycle > m.lastCycle || (m.lastCycle == 0.f && e.cycle == 0.f)) && e.cycle <= cycle)
          events_.push_back({e.event, e.options});
      m.lastCycle = cycle >= 1.f && cur.loop ? 0.f : cycle;
    }
    StudioPose(m.sk, m.seq, frame, skin_, &boneWorld_);
    StudioSkin(m.sk, skin_, posed_, posedN_);
    // the muzzle in the world (the attachment "muzzle", else "1")
    Vec3 mz;
    haveMuzzle_ = StudioAttachmentPoint(m.sk, boneWorld_, "muzzle", mz) || StudioAttachmentPoint(m.sk, boneWorld_, "1", mz);
    if (haveMuzzle_) muzzle_ = eye + fwd * mz.x + left * mz.y + up * mz.z;
    auto toColour = [](float v) { return std::min(std::pow(std::max(v, 0.f), 1.f / 2.2f), 2.f); };
    for (size_t i = 0; i < m.parts.size(); i++) {
      const Piece& pc = m.pieces[i];
      Part& part = m.parts[i];
      const size_t n = pc.src.size();
      part.world.resize(n * 10);
      for (size_t k = 0; k < n; k++) {
        const uint32_t vi = pc.src[k];
        const Vec3& p = posed_[vi];
        const Vec3& nn = posedN_[vi];
        const Vec3 wp = eye + fwd * p.x + left * p.y + up * p.z;
        const Vec3 wn = fwd * nn.x + left * nn.y + up * nn.z;
        Vec3 col(0.7f, 0.7f, 0.7f);
        if (haveCube) {
          const Vec3 L = AmbientLight(cube, wn);
          col = Vec3(toColour(L.x), toColour(L.y), toColour(L.z));
        }
        // CBaseViewModel is an overlay, not part of the world's light probe:
        // in a dark room the ambient cube is black and the weapon and the hands
        // disappeared into the scene. Keep a readable view-model light floor.
        col = Vec3(std::max(col.x, 0.55f), std::max(col.y, 0.55f), std::max(col.z, 0.55f));
        float* w = &part.world[k * 10];
        w[0] = wp.x; w[1] = wp.y; w[2] = wp.z; w[3] = pc.uv[k * 2]; w[4] = pc.uv[k * 2 + 1];
        w[5] = col.x; w[6] = col.y; w[7] = col.z; w[8] = 0.f; w[9] = 0.f;
      }
      rend->UpdateDynamicMesh(part.mesh, part.world.data(), part.world.size() * sizeof(float), pc.idx.data(),
                              pc.idx.size());
    }
  }

  void Draw(rhi::IRenderer* rend, const std::string& path, const Mat4& vp) {
    Model* m = Find(path);
    if (!m) return;
    rend->ClearDepth();  // the weapon never goes into the wall
    for (const Part& p : m->parts) {
      rend->SetCullBackFaces(p.cull && !mirrored_);  // a mirror turns the winding over
      rend->DrawLitMesh(p.mesh, p.tex, 0, vp);
    }
  }

  // the animation events of the frames drawn since the last call (event number, options)
  std::vector<std::pair<int, std::string>> TakeEvents() {
    std::vector<std::pair<int, std::string>> out;
    out.swap(events_);
    return out;
  }
  bool Muzzle(Vec3& out) const {
    if (haveMuzzle_) out = muzzle_;
    return haveMuzzle_;
  }

 private:
  struct Piece {
    std::vector<uint32_t> src;  // the model vertex of each piece vertex
    std::vector<float> uv;
    std::vector<uint32_t> idx;
  };
  struct Part {
    uint32_t mesh = 0, tex = 0;
    bool cull = true;
    std::vector<float> world;
  };
  struct Model {
    StudioModel studio;
    StudioSkeleton sk;
    std::vector<Piece> pieces;
    std::vector<Part> parts;
    int seq = -1;
    double start = 0.0;
    float lastCycle = 0.f;
    bool hold = false;
  };

  Model* Find(const std::string& path) {
    auto it = models_.find(path);
    return it == models_.end() || !it->second ? nullptr : it->second.get();
  }

  static std::unique_ptr<Model> Load(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& path,
                                     const TextureFn& texture) {
    auto m = std::make_unique<Model>();
    std::string err;
    if (!LoadStudioModel(fs, path, m->studio, &err, false, &m->sk)) {
      std::printf("[weapons] %s: %s\n", path.c_str(), err.c_str());
      return nullptr;
    }
    const StudioModel& s = m->studio;
    // the winding from the idle pose (the bind pose may fold the arms)
    std::vector<float> skin;
    std::vector<Vec3> pp, pn;
    StudioPose(m->sk, m->sk.FindSequence("ACT_VM_IDLE"), 0.f, skin);
    StudioSkin(m->sk, skin, pp, pn);
    for (const StudioMesh& mesh : s.meshes) {
      Piece pc;
      std::vector<int64_t> remap(s.positions.size(), -1);
      for (uint32_t vi : mesh.indices) {
        if (vi >= s.positions.size()) continue;
        if (remap[vi] < 0) {
          remap[vi] = (int64_t)pc.src.size();
          pc.src.push_back(vi);
          pc.uv.push_back(s.uvs[vi * 2]);
          pc.uv.push_back(s.uvs[vi * 2 + 1]);
        }
        pc.idx.push_back((uint32_t)remap[vi]);
      }
      for (size_t t = 0; t + 2 < pc.idx.size(); t += 3) {
        const uint32_t ia = pc.src[pc.idx[t]], ib = pc.src[pc.idx[t + 1]], ic = pc.src[pc.idx[t + 2]];
        const Vec3 n = pn[ia] + pn[ib] + pn[ic];
        if ((pp[ib] - pp[ia]).Cross(pp[ic] - pp[ia]).Dot(n) > 0.f) std::swap(pc.idx[t + 1], pc.idx[t + 2]);
      }
      if (pc.idx.empty()) continue;
      Part part;
      std::string tried;
      for (const std::string& c : StudioMaterialCandidates(s, mesh.material, 0)) {
        if (!tried.empty()) tried += ", ";
        tried += c;
        if (uint32_t t = texture(c)) { part.tex = t; break; }
      }
      if (!part.tex)
        std::printf("[weapons] %s: mesh %d has no material (tried %s)\n", path.c_str(), mesh.material,
                    tried.c_str());
      part.mesh = rend->CreateDynamicMesh(pc.src.size() * 10 * sizeof(float), pc.idx.size());
      if (!part.mesh) continue;
      m->pieces.push_back(std::move(pc));
      m->parts.push_back(std::move(part));
    }
    std::printf("[weapons] %s: %zu meshes, %zu sequences, %zu bones\n", path.c_str(), m->parts.size(),
                m->sk.sequences.size(), m->sk.bones.size());
    if (std::getenv("XS_VMDIAG")) {
      Vec3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
      for (const Vec3& v : pp) {
        lo = Vec3(std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z));
        hi = Vec3(std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z));
      }
      std::printf("[vm] %s idle %d box (%.1f %.1f %.1f) - (%.1f %.1f %.1f)\n", path.c_str(),
                  m->sk.FindSequence("ACT_VM_IDLE"), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
      for (size_t mi = 0; mi < s.meshes.size(); mi++) {
        const xs::StudioMesh& mesh = s.meshes[mi];
        xs::Vec3 mlo(1e9f, 1e9f, 1e9f), mhi(-1e9f, -1e9f, -1e9f);
        for (uint32_t vi : mesh.indices) {
          if (vi >= pp.size()) continue;
          const xs::Vec3& v = pp[vi];
          mlo = xs::Vec3(std::min(mlo.x, v.x), std::min(mlo.y, v.y), std::min(mlo.z, v.z));
          mhi = xs::Vec3(std::max(mhi.x, v.x), std::max(mhi.y, v.y), std::max(mhi.z, v.z));
        }
        std::printf("[vm]   mesh %zu material %d box (%.1f %.1f %.1f) - (%.1f %.1f %.1f)\n", mi,
                    mesh.material, mlo.x, mlo.y, mlo.z, mhi.x, mhi.y, mhi.z);
      }
      std::vector<float> bw;
      StudioPose(m->sk, m->sk.FindSequence("ACT_VM_IDLE"), 0.f, skin, &bw);
      {
        const int sq = m->sk.FindSequence("ACT_VM_IDLE");
        const int an = sq >= 0 ? m->sk.sequences[(size_t)sq].anim : -1;
        if (an >= 0)
          for (const auto& tr : m->sk.anims[(size_t)an].tracks)
            if (tr.bone == 0)
              std::printf("[vm]   root track raw rot %d (%.3f %.3f %.3f %.3f) raw pos %d (%.2f %.2f %.2f) anim rot %d anim pos %d first pos (%.2f %.2f %.2f) delta %d frames %d\n",
                          tr.rawRot, tr.rawQuat[0], tr.rawQuat[1], tr.rawQuat[2], tr.rawQuat[3], tr.rawPos, tr.rawPos3.x,
                          tr.rawPos3.y, tr.rawPos3.z, tr.animRot, tr.animPos, tr.pos.size() > 2 ? tr.pos[0] : 0.f,
                          tr.pos.size() > 2 ? tr.pos[1] : 0.f, tr.pos.size() > 2 ? tr.pos[2] : 0.f, tr.delta,
                          m->sk.anims[(size_t)an].frames);
        std::printf("[vm]   root rest quat (%.3f %.3f %.3f %.3f) euler (%.3f %.3f %.3f)\n", m->sk.bones[0].quat[0],
                    m->sk.bones[0].quat[1], m->sk.bones[0].quat[2], m->sk.bones[0].quat[3], m->sk.bones[0].euler.x,
                    m->sk.bones[0].euler.y, m->sk.bones[0].euler.z);
      }
      for (size_t b = 0; b < m->sk.bones.size() && b < 6; b++)
        std::printf("[vm]   bone %zu %s parent %d rest (%.1f %.1f %.1f) posed (%.1f %.1f %.1f)\n", b,
                    m->sk.bones[b].name.c_str(), m->sk.bones[b].parent, m->sk.bones[b].pos.x, m->sk.bones[b].pos.y,
                    m->sk.bones[b].pos.z, bw[b * 12 + 3], bw[b * 12 + 7], bw[b * 12 + 11]);
    }
    return m->parts.empty() ? nullptr : std::move(m);
  }

  std::map<std::string, std::unique_ptr<Model>> models_;
  std::vector<float> skin_, boneWorld_;
  std::vector<Vec3> posed_, posedN_;
  std::vector<std::pair<int, std::string>> events_;
  Vec3 muzzle_;
  bool haveMuzzle_ = false;
  bool mirrored_ = false;
};

// the view model's motion (the SDK's HL2 rules): the bob with the walking speed
// (CBaseHLCombatWeapon::CalcViewmodelBob / AddViewmodelBob) and the lag behind a
// turn (CBaseViewModel::CalcViewModelLag, with the pitch shift of
// sv_viewmodel_lag_do_angles). Angles in degrees, ours (pitch up positive).
class ViewModelMotion {
 public:
  struct Out {
    Vec3 offset;            // added to the eye
    float pitch = 0.f, yaw = 0.f, roll = 0.f;  // added to the view angles
  };
  Out Compute(float dt, float speed2D, const Vec3& fwd, const Vec3& right, const Vec3& up, float pitchDeg) {
    Out o;
    if (dt <= 0.f) return last_;
    // the bob
    const float speed = std::clamp(speed2D, -320.f, 320.f);
    bobtime_ += dt * (speed / 320.f);
    auto cycleOf = [&](float period) {
      float c = bobtime_ - std::floor(bobtime_ / period) * period;
      c /= period;
      return c < 0.5f ? 3.14159265f * c / 0.5f : 3.14159265f + 3.14159265f * (c - 0.5f) / 0.5f;
    };
    float vb = speed * 0.005f;
    vb = std::clamp(vb * 0.3f + vb * 0.7f * std::sin(cycleOf(0.45f)), -7.f, 4.f);
    float lb = speed * 0.005f;
    lb = std::clamp(lb * 0.3f + lb * 0.7f * std::sin(cycleOf(0.9f)), -7.f, 4.f);
    o.offset = fwd * (vb * 0.1f) + Vec3(0.f, 0.f, vb * 0.1f) + right * (lb * 0.8f);
    o.roll = vb * 0.5f;
    o.pitch = vb * 0.4f;   // Source subtracts from its pitch (down positive)
    o.yaw = -lb * 0.3f;
    // the lag: the model trails the facing it had
    if (!haveFacing_) { lastFacing_ = fwd; haveFacing_ = true; }
    const Vec3 diff = fwd - lastFacing_;
    float spd = 5.f;
    const float len = diff.Length();
    if (len > 1.5f) spd *= len / 1.5f;
    lastFacing_ = lastFacing_ + diff * (spd * dt);
    const float l2 = lastFacing_.Length();
    if (l2 > 1e-6f) lastFacing_ = lastFacing_ * (1.f / l2);
    o.offset = o.offset - diff * 5.f;
    // the pitch shift (Source pitch is down positive)
    const float sp = -pitchDeg;
    o.offset = o.offset + fwd * (-sp * 0.035f) + right * (-sp * 0.03f) + up * (-sp * 0.02f);
    last_ = o;
    return o;
  }

 private:
  float bobtime_ = 0.f;
  Vec3 lastFacing_;
  bool haveFacing_ = false;
  Out last_;
};

}  // namespace xs::demo
