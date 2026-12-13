// xs_demo: the NPC side of the weapon system (behaviour from the SDK's
// CAI_BaseNPC / CBaseCombatCharacter / weapon_* classes, written anew):
//  - an NPC selects an active weapon by range, weight and ammunition;
//  - the per-class WeaponMeleeAttack1Condition / WeaponRangeAttack1Condition
//    gate (range, facing dot, visibility) decides when it may fire;
//  - the active weapon consumes its clip or reserve and reloads when empty;
//  - primary/secondary fire produces a Shot for the game host to trace;
//  - FireSystem fields burn NPCs inside their radius and the extinguisher
//    clears both the field and the NPC's burning state.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "weapons.hpp"

namespace xs::npc {

using demo::AmmoMax;
using demo::WeaponDef;

// CAI_BaseNPC's enemy memory: what the NPC last saw, when, and how strongly it
// still believes it. A squad shares this memory.
struct EnemyMemory {
  int enemyId = -1;
  Vec3 lastSeen;
  double lastSeenAt = -1.0;
  bool visible = false;
  float strength = 0.f;
};

// CAI_Squad roles. The leader coordinates, assault/flank members push, the
// suppress member pins the enemy and cover members hold distinct cover spots.
enum class SquadRole { None = 0, Leader = 1, Assault = 2, Suppress = 3, Flank = 4, Cover = 5 };

// CAI_BaseNPC's schedule ids used by the compact layer here.
enum class Schedule {
  Idle = 0,
  Combat = 1,
  MoveTo = 2,
  MoveAway = 3,
  Reload = 4,
  Chase = 5,
  Attack = 6,
  TakeCover = 7,
  Search = 8,
  Dead = 9,
  Alert = 10,
  Suppress = 11,
  Flank = 12,
  SquadAssault = 13
};
// CAI_BaseNPC task ids. A schedule is a queue of these, each with an optional
// duration; the host completes move/attack tasks or TickTasks expires timers.
enum class Task {
  None = 0,
  GetPath = 1,
  Move = 2,
  FaceEnemy = 3,
  Attack = 4,
  Reload = 5,
  Wait = 6,
  FindCover = 7,
  TakeCover = 8,
  WaitForSquad = 9,
  Suppress = 10,
  Investigate = 11,
  ThrowGrenade = 12
};
struct TaskStep {
  Task task = Task::None;
  float duration = 0.f;  // 0: the host completes it (Move/Attack); >0: timed
};

struct Agent {
  std::string name;
  std::string weapon;
  std::string model;            // character studio model drawn for this agent
  float bodyYaw = 0.f;          // the model's world yaw
  Vec3 feet, eye;
  float health = 100.f, maxHealth = 100.f;
  bool dead = false, burning = false, reportedDead = false;
  int clip = 0, reserve = 0, ammo2 = 0;
  float cooldown = 0.f, secondaryCooldown = 0.f, reloadLeft = 0.f;
  int prop = -1;
  const void* propId = nullptr;
  // the schedule/path layer: a goal and the last selected schedule
  Vec3 goal;
  std::vector<Vec3> path;
  size_t pathIndex = 0;
  Vec3 pathGoal;
  int schedule = 0;
  int lastSchedule = -1;
  int lastTask = -1;
  int task = 0;              // the current task of the schedule queue
  int squad = -1;
  int squadRole = (int)SquadRole::None;
  bool alert = false;
  EnemyMemory enemy;
  // the schedule's task queue (CAI_BaseNPC's m_pSchedule task list)
  std::vector<TaskStep> tasks;
  size_t taskIndex = 0;
  float taskTimer = 0.f;
  int schedulePriority = 0;
  bool scheduleDone = true;
  double scheduleStarted = 0.0;
  Vec3 flankGoal;            // the tactical flank position of a squad member
  bool hasFlank = false;
  // model-side facial/choreo values copied from the scene ActorState
  std::map<std::string, float> flex;
  std::string gesture, expression, sequence;
  bool speaking = false;
  // cover selection (CAI_BaseNPC's cover behavior)
  Vec3 coverGoal;
  bool hasCover = false;
  float coverUntil = 0.f;
  float moveSpeed = 120.f;
  // death -> ragdoll (the posed character meshes become vphysics bodies once)
  bool ragdollSpawned = false;
  int ragdoll = -1;            // index in the physics layer's ragdoll list
};

inline const char* ScheduleName(int s);
inline const char* TaskName(int t);
inline const char* RoleName(int r);

// CAI_BaseNPC schedule interrupts: a higher priority schedule may replace the
// running one before its task queue finishes (reload/cover are urgent).
inline int SchedulePriority(Schedule s) {
  switch (s) {
    case Schedule::Dead: return 100;
    case Schedule::TakeCover: return 80;
    case Schedule::Reload: return 70;
    case Schedule::SquadAssault: return 60;
    case Schedule::MoveAway: return 55;
    case Schedule::Suppress: return 50;
    case Schedule::Flank: return 48;
    case Schedule::Chase: return 45;
    case Schedule::Search: return 35;
    case Schedule::Attack: return 30;
    case Schedule::Combat: return 30;
    case Schedule::MoveTo: return 25;
    case Schedule::Alert: return 15;
    case Schedule::Idle: return 0;
  }
  return 0;
}

// CAI_BaseNPC's schedule task lists: what each schedule runs in order.
inline std::vector<TaskStep> ScheduleTasks(Schedule s) {
  switch (s) {
    case Schedule::Attack:
    case Schedule::Combat:
      return {{Task::FaceEnemy, 0.f}, {Task::Attack, 0.15f}, {Task::Wait, 0.1f}};
    case Schedule::Reload:
      return {{Task::Reload, 0.f}, {Task::Wait, 0.15f}};
    case Schedule::Chase:
    case Schedule::MoveTo:
      return {{Task::GetPath, 0.f}, {Task::Move, 0.f}, {Task::FaceEnemy, 0.f}};
    case Schedule::MoveAway:
      return {{Task::GetPath, 0.f}, {Task::Move, 0.f}};
    case Schedule::TakeCover:
      return {{Task::FindCover, 0.f}, {Task::GetPath, 0.f}, {Task::TakeCover, 0.4f},
              {Task::Wait, 4.f}};
    case Schedule::Search:
      return {{Task::GetPath, 0.f}, {Task::Move, 0.f}, {Task::Investigate, 1.2f},
              {Task::Wait, 0.8f}};
    case Schedule::Alert:
      return {{Task::FaceEnemy, 0.f}, {Task::Wait, 1.f}};
    case Schedule::Suppress:
      return {{Task::FaceEnemy, 0.f}, {Task::Suppress, 0.25f}, {Task::Wait, 0.15f}};
    case Schedule::Flank:
      return {{Task::WaitForSquad, 0.4f}, {Task::GetPath, 0.f}, {Task::Move, 0.f},
              {Task::FaceEnemy, 0.f}, {Task::Attack, 0.15f}};
    case Schedule::SquadAssault:
      return {{Task::WaitForSquad, 0.3f}, {Task::GetPath, 0.f}, {Task::Move, 0.f},
              {Task::FaceEnemy, 0.f}, {Task::Attack, 0.15f}};
    case Schedule::Idle:
    case Schedule::Dead:
      break;
  }
  return {{Task::Wait, 1.f}};
}

// Start a schedule decision (the AI's normal RunAI change). The same schedule
// is not restarted while its task queue is still running.
inline bool SetSchedule(Agent& a, Schedule s, double now) {
  if (a.schedule == (int)s && !a.scheduleDone) return false;
  a.schedule = (int)s;
  a.schedulePriority = SchedulePriority(s);
  a.tasks = ScheduleTasks(s);
  a.taskIndex = 0;
  a.taskTimer = a.tasks.empty() ? 0.f : a.tasks[0].duration;
  a.task = a.tasks.empty() ? (int)Task::None : (int)a.tasks[0].task;
  a.scheduleDone = a.tasks.empty();
  a.scheduleStarted = now;
  return true;
}

// An explicit interrupt (reload, cover, death). Returns false when the running
// schedule has equal or higher priority; the caller keeps the old tasks.
inline bool TryInterrupt(Agent& a, Schedule s, double now, bool force = false) {
  if (!force && !a.scheduleDone && SchedulePriority(s) < a.schedulePriority) return false;
  return SetSchedule(a, s, now);
}

inline bool AdvanceTask(Agent& a) {
  if (a.scheduleDone || a.tasks.empty()) return false;
  if (a.taskIndex + 1 >= a.tasks.size()) {
    a.scheduleDone = true;
    a.task = (int)Task::None;
    a.taskTimer = 0.f;
    return false;
  }
  a.taskIndex++;
  a.task = (int)a.tasks[a.taskIndex].task;
  a.taskTimer = a.tasks[a.taskIndex].duration;
  return true;
}

// The host signals that a non-timed task (Move/Attack/Reload/FindCover) ended.
inline void CompleteTask(Agent& a) { AdvanceTask(a); }

// Expire timed tasks (Wait/Suppress/TakeCover/Investigate).
inline void TickTasks(Agent& a, float dt) {
  if (a.scheduleDone || a.taskTimer <= 0.f) return;
  a.taskTimer -= dt;
  while (a.taskTimer <= 0.f && !a.scheduleDone) {
    const float carry = -a.taskTimer;
    if (!AdvanceTask(a)) break;
    if (a.taskTimer > 0.f) {
      a.taskTimer -= carry;
      break;
    }
  }
}

inline const char* ScheduleName(int s) {
  static const char* const names[] = {"Idle",   "Combat",   "MoveTo",      "MoveAway",
                                      "Reload", "Chase",    "Attack",      "TakeCover",
                                      "Search", "Dead",     "Alert",       "Suppress",
                                      "Flank",  "SquadAssault"};
  return s >= 0 && s < (int)(sizeof(names) / sizeof(names[0])) ? names[s] : "?";
}
inline const char* TaskName(int t) {
  static const char* const names[] = {"None",      "GetPath",   "Move",     "FaceEnemy",
                                      "Attack",    "Reload",    "Wait",     "FindCover",
                                      "TakeCover", "WaitForSquad", "Suppress", "Investigate",
                                      "ThrowGrenade"};
  return t >= 0 && t < (int)(sizeof(names) / sizeof(names[0])) ? names[t] : "?";
}
inline const char* RoleName(int r) {
  static const char* const names[] = {"none", "leader", "assault", "suppress", "flank", "cover"};
  return r >= 0 && r < (int)(sizeof(names) / sizeof(names[0])) ? names[r] : "?";
}

inline float MinRange(const WeaponDef& d);
inline float MaxRange(const WeaponDef& d);

// CAI_BaseNPC::FindCoverSpot (defined after the squad helpers below).
inline bool FindCover(const std::vector<Vec3>& candidates, const Vec3& npc, const Vec3& enemy,
                      const std::function<bool(const Vec3&, const Vec3&)>& blockedLos,
                      const std::function<bool(const Vec3&, const Vec3&)>& pathClear, float maxDist,
                      Vec3& out);

// a squad shares one enemy memory and a leader; members without sight of the
// enemy inherit the leader's/last seen position (CAI_Squad's shared enemy).
struct Squad {
  int id = -1;
  std::vector<int> members;
  int leader = -1;
  EnemyMemory shared;

  void Add(int member) {
    if (std::find(members.begin(), members.end(), member) == members.end()) members.push_back(member);
    if (leader < 0) leader = member;
  }
  void Share(const EnemyMemory& m) {
    shared = m;
  }
  void Apply(Agent& a) const {
    if (!a.enemy.visible && shared.strength > a.enemy.strength) {
      a.enemy = shared;
      a.alert = a.enemy.strength > 0.2f;
    }
  }
  // CAI_Squad role assignment: the first living member leads, then assault,
  // suppress, flank, and the rest hold cover.
  void AssignRoles(std::vector<Agent>& agents) {
    leader = -1;
    int live = 0;
    for (int idx : members) {
      if (idx < 0 || (size_t)idx >= agents.size() || agents[(size_t)idx].dead) continue;
      Agent& a = agents[(size_t)idx];
      a.squadRole = (int)SquadRole::None;
      if (live == 0) {
        leader = idx;
        a.squadRole = (int)SquadRole::Leader;
      } else if (live == 1) {
        a.squadRole = (int)SquadRole::Assault;
      } else if (live == 2) {
        a.squadRole = (int)SquadRole::Suppress;
      } else if (live == 3) {
        a.squadRole = (int)SquadRole::Flank;
      } else {
        a.squadRole = (int)SquadRole::Cover;
      }
      live++;
    }
  }
};

// One tactical plan for a squad: roles, cover assignments and a flank point.
struct SquadTactics {
  int live = 0;
  int leaders = 0, assaults = 0, suppressors = 0, flanks = 0, covers = 0;
  int coverAssigned = 0, flankAssigned = 0;
};

// CAI_Squad coordination: distinct cover points go to suppress/cover members,
// the flank member gets a point off the enemy line, the leader and assault
// members push. Every member gets a schedule/task queue for the order.
inline SquadTactics PlanSquadTactics(std::vector<Agent>& agents, Squad& sq, const Vec3& enemy,
                                     std::vector<Vec3> candidates,
                                     const std::function<bool(const Vec3&, const Vec3&)>& blockedLos,
                                     const std::function<bool(const Vec3&, const Vec3&)>& pathClear,
                                     float maxDist, double now) {
  SquadTactics out;
  sq.AssignRoles(agents);
  Vec3 centre(0, 0, 0);
  for (int idx : sq.members)
    if (idx >= 0 && (size_t)idx < agents.size() && !agents[(size_t)idx].dead) {
      centre = centre + agents[(size_t)idx].feet;
      out.live++;
    }
  if (out.live > 0) centre = centre * (1.f / (float)out.live);
  Vec3 toEnemy = enemy - centre;
  const float enemyLen = toEnemy.Length();
  Vec3 side(1, 0, 0);
  if (enemyLen > 1e-4f) side = Vec3(-toEnemy.y / enemyLen, toEnemy.x / enemyLen, 0.f);

  for (int idx : sq.members) {
    if (idx < 0 || (size_t)idx >= agents.size() || agents[(size_t)idx].dead) continue;
    Agent& a = agents[(size_t)idx];
    a.hasCover = false;
    a.hasFlank = false;
    switch ((SquadRole)a.squadRole) {
      case SquadRole::Leader:
        out.leaders++;
        SetSchedule(a, Schedule::SquadAssault, now);
        break;
      case SquadRole::Assault:
        out.assaults++;
        SetSchedule(a, Schedule::SquadAssault, now);
        break;
      case SquadRole::Suppress:
      case SquadRole::Cover: {
        if ((SquadRole)a.squadRole == SquadRole::Suppress) out.suppressors++;
        else out.covers++;
        Vec3 cover;
        bool foundCover = FindCover(candidates, a.feet, enemy, blockedLos, pathClear, maxDist, cover);
        if (!foundCover)  // a blocked-LOS point without a verified path still works
          foundCover = FindCover(candidates, a.feet, enemy, blockedLos, {}, maxDist * 1.33f, cover);
        if (foundCover) {
          a.coverGoal = cover;
          a.hasCover = true;
          a.coverUntil = (float)now + 5.f;
          a.schedule = (int)Schedule::TakeCover;
          a.schedulePriority = SchedulePriority(Schedule::TakeCover);
          a.tasks = ScheduleTasks(Schedule::TakeCover);
          a.taskIndex = 0;
          a.task = (int)a.tasks[0].task;
          a.taskTimer = a.tasks[0].duration;
          a.scheduleDone = false;
          a.scheduleStarted = now;
          out.coverAssigned++;
          candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                          [&](const Vec3& p) { return (p - cover).Length() < 64.f; }),
                           candidates.end());
        } else {
          SetSchedule(a, (SquadRole)a.squadRole == SquadRole::Suppress ? Schedule::Suppress
                                                                       : Schedule::Attack,
                      now);
        }
        break;
      }
      case SquadRole::Flank: {
        out.flanks++;
        float best = -1e30f, bestNoPath = -1e30f;
        Vec3 bestPoint = a.feet, bestNoPathPoint = a.feet;
        for (const Vec3& p : candidates) {
          const float d = (p - a.feet).Length();
          if (d < 32.f || d > maxDist) continue;
          const float lateral = std::fabs((p - centre).Dot(side));
          const float enemyDist = (p - enemy).Length();
          if (enemyDist < 120.f) continue;
          const float score = lateral * 1.5f - std::fabs(enemyDist - maxDist * 0.5f) * 0.25f -
                              d * 0.08f;
          if (pathClear && !pathClear(a.feet + Vec3(0, 0, 36), p + Vec3(0, 0, 36))) {
            if (score > bestNoPath) {
              bestNoPath = score;
              bestNoPathPoint = p;
            }
            continue;
          }
          if (score > best) {
            best = score;
            bestPoint = p;
          }
        }
        if (best <= -1e29f && bestNoPath > -1e29f) {
          best = bestNoPath;
          bestPoint = bestNoPathPoint;
        }
        if (best > -1e29f) {
          a.flankGoal = bestPoint;
          a.hasFlank = true;
          out.flankAssigned++;
          candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                          [&](const Vec3& p) { return (p - bestPoint).Length() < 64.f; }),
                           candidates.end());
        }
        SetSchedule(a, a.hasFlank ? Schedule::Flank : Schedule::SquadAssault, now);
        break;
      }
      case SquadRole::None:
      default:
        break;
    }
  }
  return out;
}

// CAI_BaseNPC::FindCoverSpot: choose a reachable point whose line to the enemy
// is blocked, preferring points near the NPC and not too far from the enemy.
inline bool FindCover(const std::vector<Vec3>& candidates, const Vec3& npc, const Vec3& enemy,
                      const std::function<bool(const Vec3&, const Vec3&)>& blockedLos,
                      const std::function<bool(const Vec3&, const Vec3&)>& pathClear, float maxDist,
                      Vec3& out) {
  float best = 1e30f;
  bool found = false;
  for (const Vec3& p : candidates) {
    const float d = (p - npc).Length();
    if (d < 16.f || d > maxDist) continue;
    if (!blockedLos(p + Vec3(0, 0, 36), enemy)) continue;
    if (pathClear && !pathClear(npc + Vec3(0, 0, 36), p + Vec3(0, 0, 36))) continue;
    const float score = d + (p - enemy).Length() * 0.15f;
    if (score < best) { best = score; out = p; found = true; }
  }
  return found;
}

struct BrainOutput {
  int schedule = (int)Schedule::Idle;
  int task = (int)Task::Wait;
  bool attack = false;
  bool reload = false;
  bool move = false;
  Vec3 moveTarget;
};

// CAI_BaseNPC::RunAI: enemy memory + schedule/task selection. The caller gives
// the current visibility/distance and uses the output to path/attack/reload.
inline BrainOutput UpdateBrain(Agent& a, const WeaponDef& d, const Vec3& enemyPos, bool visible,
                               bool enemyAlive, float dist, float dt, double now) {
  BrainOutput o;
  if (a.dead) {
    TryInterrupt(a, Schedule::Dead, now, true);
  } else if (a.reloadLeft > 0.f) {
    TryInterrupt(a, Schedule::Reload, now, true);
  } else if (a.hasCover && now < a.coverUntil) {
    TryInterrupt(a, Schedule::TakeCover, now, true);
  } else if (!enemyAlive) {
    a.enemy = EnemyMemory{};
    a.alert = false;
    SetSchedule(a, Schedule::Idle, now);
  } else {
    if (visible) {
      a.enemy.enemyId = 0;
      a.enemy.lastSeen = enemyPos;
      a.enemy.lastSeenAt = now;
      a.enemy.visible = true;
      a.enemy.strength = 1.f;
      a.alert = true;
    } else {
      a.enemy.visible = false;
      const double age = a.enemy.lastSeenAt >= 0.0 ? now - a.enemy.lastSeenAt : 1e9;
      a.enemy.strength = std::max(0.f, 1.f - (float)age / 8.f);
    }
    const float maxR = MaxRange(d), minR = MinRange(d);
    Schedule want = Schedule::Idle;
    if (visible) {
      const SquadRole role = (SquadRole)a.squadRole;
      if (d.clip > 0 && a.clip <= 0 && a.reserve > 0) {
        want = Schedule::Reload;
      } else if (role == SquadRole::Flank && a.hasFlank &&
                 (a.flankGoal - a.feet).Length() > 64.f) {
        want = Schedule::Flank;
      } else if (role == SquadRole::Suppress) {
        want = Schedule::Suppress;
      } else if (dist > maxR * 0.9f) {
        want = Schedule::Chase;
      } else if (dist < minR + 8.f) {
        want = Schedule::MoveAway;
      } else {
        want = Schedule::Attack;
      }
    } else if (a.alert && a.enemy.strength > 0.2f) {
      want = Schedule::Search;
    }
    SetSchedule(a, want, now);
  }
  TickTasks(a, dt);
  // the output is derived from the schedule/task queue that actually runs, so
  // an interrupted (higher priority) schedule wins over this frame's decision
  o.schedule = a.schedule;
  o.task = a.task;
  switch ((Schedule)a.schedule) {
    case Schedule::Reload:
      o.reload = true;
      break;
    case Schedule::TakeCover:
      o.move = true;
      o.moveTarget = a.coverGoal;
      break;
    case Schedule::Chase:
      o.move = true;
      o.moveTarget = enemyPos;
      break;
    case Schedule::MoveTo:
      o.move = true;
      o.moveTarget = enemyPos;
      break;
    case Schedule::MoveAway:
      o.move = true;
      o.moveTarget = a.feet + (a.feet - enemyPos);
      break;
    case Schedule::Search:
      o.move = true;
      o.moveTarget = a.enemy.lastSeen;
      break;
    case Schedule::Flank:
      if (a.hasFlank && (a.flankGoal - a.feet).Length() > 48.f) {
        o.move = true;
        o.moveTarget = a.flankGoal;
      } else {
        o.attack = true;
      }
      break;
    case Schedule::SquadAssault:
      if (dist > MaxRange(d) * 0.9f) {
        o.move = true;
        o.moveTarget = enemyPos;
      } else {
        o.attack = true;
      }
      break;
    case Schedule::Attack:
    case Schedule::Combat:
    case Schedule::Suppress:
      o.attack = true;
      break;
    case Schedule::Alert:
    case Schedule::Idle:
    case Schedule::Dead:
      break;
  }
  return o;
}

inline int ChooseSchedule(const Agent& a, const WeaponDef& d, float dist, bool visible) {
  if (a.reloadLeft > 0.f) return (int)Schedule::Reload;
  if (!visible) return (int)Schedule::MoveTo;
  const float maxR = MaxRange(d);
  const float minR = MinRange(d);
  if (dist > maxR * 0.9f) return (int)Schedule::MoveTo;
  if (dist < minR + 8.f) return (int)Schedule::MoveAway;
  return (int)Schedule::Combat;
}

// a straight-line path step with the wall trace supplied by the host: move the
// feet toward goal and keep the eye 36 units above them.
inline bool MoveTowards(Agent& a, const Vec3& target, float dt, float stopDistance = 0.f) {
  Vec3 delta = target - a.feet;
  const float len = delta.Length();
  if (len <= std::max(1.f, stopDistance)) return false;
  const float step = std::min(len - stopDistance, std::max(0.f, a.moveSpeed) * dt);
  if (step <= 0.f) return false;
  delta = delta * (step / len);
  a.feet = a.feet + delta;
  a.eye = a.feet + Vec3(0.f, 0.f, 36.f);
  a.goal = target;
  return true;
}

struct Shot {
  bool fired = false;
  bool melee = false;
  bool secondary = false;
  std::string cls;
  Vec3 origin, dir;
  float damage = 0.f;
  int pellets = 1;
  int secondaryKind = 0;
};

// the class ranges of CAI_BaseNPC::WeaponRangeAttack1Condition and the
// weapon's m_fMinRange1/m_fMaxRange1. The SDK leaves most at 65/2048; the
// SMG1 uses 0/1400, the AR2 65/2048, the shotgun is short-ranged.
inline float MinRange(const WeaponDef& d) {
  if (d.cls == "weapon_smg1" || d.cls == "weapon_smg2") return 0.f;
  if (d.cls == "weapon_alyxgun" || d.cls == "weapon_annabelle") return 0.f;
  if (d.cls == "weapon_crowbar" || d.cls == "weapon_stunstick") return 0.f;
  if (d.cls == "weapon_shotgun") return 0.f;
  return 65.f;
}

inline float MaxRange(const WeaponDef& d) {
  if (d.kind == WeaponDef::Kind::Melee) return 75.f;  // CROWBAR_RANGE
  if (d.cls == "weapon_smg1" || d.cls == "weapon_smg2") return 1400.f;
  if (d.cls == "weapon_shotgun") return 512.f;
  if (d.cls == "weapon_flaregun" || d.cls == "weapon_molotov" || d.cls == "weapon_brickbat") return 1200.f;
  if (d.cls == "weapon_slam" || d.cls == "weapon_tripwire" || d.cls == "weapon_thumper") return 128.f;
  if (d.kind == WeaponDef::Kind::Thrown) return 1024.f;
  return 2048.f;  // AR2/others' m_fMaxRange1
}

inline float MinDot(const WeaponDef& d) {
  if (d.kind == WeaponDef::Kind::Melee) return 0.70721f;  // CBaseHLBludgeonWeapon
  if (d.kind == WeaponDef::Kind::Thrown) return 0.7f;
  return 0.5f;
}

// CAI_BaseNPC::WeaponRangeAttack1Condition / WeaponMeleeAttack1Condition:
// range and facing, with the target visible and the weapon usable.
inline bool AttackCondition(const WeaponDef& d, float dist, float dot) {
  if (d.kind == WeaponDef::Kind::None || d.kind == WeaponDef::Kind::Physcannon)
    return false;
  return dist >= MinRange(d) && dist <= MaxRange(d) && dot >= MinDot(d);
}

// CBaseCombatCharacter::SwitchToNextBestWeapon / SelectWeightedSequence:
// the best usable weapon for this range wins by weight, then by damage.
inline bool SelectBest(Agent& a, const std::vector<WeaponDef>& defs, float dist) {
  int best = -1;
  float bestScore = -1.f;
  for (size_t i = 0; i < defs.size(); i++) {
    const WeaponDef& d = defs[i];
    if (d.kind == WeaponDef::Kind::None || d.kind == WeaponDef::Kind::Physcannon) continue;
    if (dist < MinRange(d) || dist > MaxRange(d)) continue;
    if (d.kind != WeaponDef::Kind::Melee && d.kind != WeaponDef::Kind::Thrown &&
        d.ammo != "None" && d.ammo != "" && AmmoMax(d.ammo) <= 0)
      continue;
    const float score = (float)d.weight * 1000.f + d.damage + (d.clip > 0 ? 100.f : 0.f);
    if (score > bestScore) { bestScore = score; best = (int)i; }
  }
  if (best < 0) return false;
  const WeaponDef& d = defs[(size_t)best];
  a.weapon = d.cls;
  a.clip = std::max(0, d.clip);
  a.reserve = d.ammo != "None" ? AmmoMax(d.ammo) : 0;
  a.ammo2 = d.ammo2.empty() ? 0 : AmmoMax(d.ammo2);
  a.cooldown = a.secondaryCooldown = 0.f;
  a.reloadLeft = 0.f;
  return true;
}

inline void FillClip(Agent& a, const WeaponDef& d) {
  if (d.clip <= 0) return;
  const int take = std::min(d.clip - a.clip, a.reserve);
  a.clip += take;
  a.reserve -= take;
}

// one ItemPostFrame for an NPC: reload, attack condition, ammo, cooldown and
// the emitted shot. The host traces the shot and applies the damage/effects.
inline Shot Update(Agent& a, const WeaponDef& d, float dt, bool visible, float dist, float dot,
                   const Vec3& origin, const Vec3& aim) {
  Shot s;
  if (a.dead || a.weapon != d.cls) return s;
  a.cooldown = std::max(0.f, a.cooldown - dt);
  a.secondaryCooldown = std::max(0.f, a.secondaryCooldown - dt);
  if (a.reloadLeft > 0.f) {
    a.reloadLeft -= dt;
    if (a.reloadLeft <= 0.f) {
      a.reloadLeft = 0.f;
      FillClip(a, d);
    }
    return s;
  }
  if (d.clip > 0 && a.clip <= 0) {
    if (a.reserve > 0) a.reloadLeft = std::max(0.2f, d.reload);
    return s;
  }
  if (!visible || !AttackCondition(d, dist, dot) || a.cooldown > 0.f) return s;

  // NPC secondary use: the SMG1 grenade and the AR2 orb at medium/long range
  const bool canAlt = d.secondary == WeaponDef::Secondary::SmgGrenade ||
                      d.secondary == WeaponDef::Secondary::Ar2Orb;
  if (canAlt && dist > 300.f && a.ammo2 > 0 && a.secondaryCooldown <= 0.f) {
    a.ammo2--;
    a.secondaryCooldown = std::max(1.f, d.secondaryRate);
    a.cooldown = 0.5f;
    s.fired = true;
    s.secondary = true;
    s.secondaryKind = (int)d.secondary;
    s.cls = d.cls;
    s.origin = origin;
    s.dir = aim;
    s.damage = d.damage;
    return s;
  }

  if (d.clip > 0) {
    if (a.clip <= 0) return s;
    a.clip--;
  } else if (!d.ammo.empty() && d.ammo != "None") {
    if (a.reserve <= 0) return s;
    a.reserve--;
  }
  a.cooldown = std::max(0.05f, d.rate);
  s.fired = true;
  s.melee = d.kind == WeaponDef::Kind::Melee;
  s.cls = d.cls;
  s.origin = origin;
  s.dir = aim;
  s.damage = d.damage;
  s.pellets = std::max(1, d.pellets);
  return s;
}

// CFireSystem: a burning world position with a radius. The weapon jets create
// these; the fire tick damages/ignites the NPCs inside; the extinguisher
// removes the fields and the agents' burning state.
struct FireField {
  Vec3 pos;
  float radius = 32.f, maxRadius = 64.f, life = 5.f;
};

inline void AddFire(std::vector<FireField>& fires, const Vec3& pos, float radius, float maxRadius,
                    float life) {
  fires.push_back(FireField{pos, radius, maxRadius, life});
}

inline int Extinguish(std::vector<FireField>& fires, const Vec3& at, float radius) {
  int n = 0;
  for (size_t i = 0; i < fires.size();) {
    if ((fires[i].pos - at).Length() < radius) {
      fires.erase(fires.begin() + (long)i);
      n++;
    } else {
      i++;
    }
  }
  return n;
}

// CBaseEntity::IsOnFire / CFireSystem's radius damage: 22 HP/s at the centre,
// falling off to zero at the edge. NPCs outside every field stop burning.
inline int DamageAgents(const std::vector<FireField>& fires, float dt, std::vector<Agent>& agents) {
  int burned = 0;
  for (Agent& a : agents) {
    if (a.dead) continue;
    float best = 0.f;
    for (const FireField& f : fires) {
      const float dist = (a.feet - f.pos).Length();
      if (dist < f.radius) best = std::max(best, 22.f * (1.f - dist / f.radius));
    }
    a.burning = best > 0.f;
    if (a.burning) {
      a.health -= best * dt;
      burned++;
      if (a.health <= 0.f) {
        a.health = 0.f;
        a.dead = true;
      }
    }
  }
  return burned;
}

// CBaseAnimating::BecomeRagdoll / CAI_BaseNPC::BecomeRagdoll: the one-shot
// transition from a dead agent to its physics ragdoll. Returns true exactly
// once after death (the caller creates the DollModel and its bodies), false for
// a living agent or a corpse that already has a ragdoll.
inline bool TakeRagdollTransition(Agent& a) {
  if (!a.dead || a.ragdollSpawned) return false;
  a.ragdollSpawned = true;
  return true;
}

}  // namespace xs::npc
