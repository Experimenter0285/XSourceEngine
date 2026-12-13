// NPC weapon-use layer tests: per-class attack conditions, active-weapon
// selection, clip/reserve consumption, reloading, secondary fire, and the
// FireSystem's NPC burning/extinguish propagation.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "npc_weapons.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

using xs::demo::ApplyBehaviour;
using xs::demo::DefaultWeaponDef;
using xs::demo::WeaponDef;
using xs::npc::Agent;
using xs::npc::AttackCondition;
using xs::npc::FireField;
using xs::npc::SelectBest;
using xs::npc::Update;

WeaponDef Def(const char* cls, int clip, const char* ammo, const char* ammo2 = "None") {
  WeaponDef d;
  d.cls = cls;
  d.clip = clip;
  d.ammo = ammo;
  d.ammo2 = ammo2;
  ApplyBehaviour(d);
  return d;
}

WeaponDef Known(const char* cls, int clip = 30, const char* ammo = "SMG1",
                const char* ammo2 = "None") {
  WeaponDef d;
  if (!DefaultWeaponDef(cls, d)) d = Def(cls, clip, ammo, ammo2);
  return d;
}

void TestAttackConditions() {
  const WeaponDef smg = Known("weapon_smg1", 45, "SMG1", "SMG1_Grenade");
  CHECK(AttackCondition(smg, 100.f, 0.9f), "SMG1 in range and facing");
  CHECK(!AttackCondition(smg, 2000.f, 0.9f), "SMG1 beyond m_fMaxRange1 1400");
  CHECK(!AttackCondition(smg, 100.f, 0.2f), "SMG1 not facing the target");

  const WeaponDef ar2 = Known("weapon_ar2", 30, "AR2", "AR2AltFire");
  CHECK(AttackCondition(ar2, 2000.f, 0.9f), "AR2 reaches 2048");
  CHECK(!AttackCondition(ar2, 30.f, 0.9f), "AR2 inside its min range 65");

  const WeaponDef crow = Known("weapon_crowbar", -1, "None");
  CHECK(AttackCondition(crow, 50.f, 0.9f), "crowbar swing at 50 units");
  CHECK(!AttackCondition(crow, 80.f, 0.9f), "crowbar beyond 75 units");
  CHECK(!AttackCondition(crow, 50.f, 0.5f), "crowbar not facing");

  const WeaponDef frag = Known("weapon_frag", -1, "grenade");
  CHECK(AttackCondition(frag, 500.f, 0.8f), "thrown weapon at 500 units");
  CHECK(!AttackCondition(frag, 1200.f, 0.8f), "thrown weapon beyond 1024");

  const WeaponDef puff = Known("weapon_manhack", -1, "Manhack");
  CHECK(!AttackCondition(puff, 100.f, 1.f), "non-combat class never attacks");
}

void TestSelection() {
  const std::vector<WeaponDef> defs = {
      Known("weapon_crowbar", -1, "None"), Known("weapon_pistol", 18, "Pistol"),
      Known("weapon_smg1", 45, "SMG1", "SMG1_Grenade"), Known("weapon_ar2", 30, "AR2", "AR2AltFire")};
  Agent a;
  CHECK(SelectBest(a, defs, 100.f), "select a weapon at 100 units");
  CHECK(a.weapon == "weapon_ar2", "highest weight usable weapon wins");
  CHECK(a.clip == 30 && a.reserve == 60, "selection initializes clip/reserve");
  CHECK(SelectBest(a, defs, 2000.f), "select at 2000 units");
  CHECK(a.weapon == "weapon_ar2", "AR2 only weapon in range at 2000");
}

void TestAmmoAndReload() {
  const WeaponDef smg = Known("weapon_smg1", 45, "SMG1", "SMG1_Grenade");
  Agent a;
  a.weapon = smg.cls;
  a.clip = 45;
  a.reserve = 225;
  a.ammo2 = 3;
  xs::Vec3 eye(0, 0, 64), aim(1, 0, 0);
  xs::npc::Shot s = Update(a, smg, 0.02f, true, 100.f, 0.9f, eye, aim);
  CHECK(s.fired && !s.secondary, "NPC SMG1 fires its primary");
  CHECK(a.clip == 44, "NPC SMG1 consumed a round");
  CHECK(a.cooldown > 0.f, "NPC SMG1 has a fire cooldown");

  a.clip = 0;
  a.reserve = 10;
  a.cooldown = 0.f;
  s = Update(a, smg, 0.02f, true, 100.f, 0.9f, eye, aim);
  CHECK(!s.fired && a.reloadLeft > 0.f, "empty NPC magazine starts a reload");
  for (int i = 0; i < 200 && a.reloadLeft > 0.f; i++) Update(a, smg, 0.02f, false, 100.f, 0.9f, eye, aim);
  CHECK(a.clip == 10 && a.reserve == 0, "NPC reload fills from reserve");

  const WeaponDef rpg = Known("weapon_rpg", -1, "rpg_round");
  Agent b;
  b.weapon = rpg.cls;
  b.reserve = 3;
  s = Update(b, rpg, 0.02f, true, 500.f, 0.9f, eye, aim);
  CHECK(s.fired && b.reserve == 2, "clip-less NPC weapon spends reserve");
}

void TestSecondary() {
  const WeaponDef ar2 = Known("weapon_ar2", 30, "AR2", "AR2AltFire");
  Agent a;
  a.weapon = ar2.cls;
  a.clip = 30;
  a.reserve = 60;
  a.ammo2 = 3;
  xs::Vec3 eye(0, 0, 64), aim(1, 0, 0);
  const xs::npc::Shot s = Update(a, ar2, 0.02f, true, 500.f, 0.9f, eye, aim);
  CHECK(s.fired && s.secondary, "NPC AR2 uses the orb at long range");
  CHECK(s.secondaryKind == (int)WeaponDef::Secondary::Ar2Orb, "secondary kind is the orb");
  CHECK(a.ammo2 == 2, "NPC secondary ammo was consumed");
}

void TestScheduleAndPath() {
  const WeaponDef ar2 = Known("weapon_ar2", 30, "AR2", "AR2AltFire");
  Agent a;
  a.weapon = ar2.cls;
  a.reloadLeft = 0.f;
  CHECK(xs::npc::ChooseSchedule(a, ar2, 100.f, true) == (int)xs::npc::Schedule::Combat,
        "schedule: combat inside the range");
  CHECK(xs::npc::ChooseSchedule(a, ar2, 5000.f, true) == (int)xs::npc::Schedule::MoveTo,
        "schedule: approach beyond max range");
  CHECK(xs::npc::ChooseSchedule(a, ar2, 30.f, true) == (int)xs::npc::Schedule::MoveAway,
        "schedule: back off inside min range");
  CHECK(xs::npc::ChooseSchedule(a, ar2, 100.f, false) == (int)xs::npc::Schedule::MoveTo,
        "schedule: approach when the target is hidden");
  a.reloadLeft = 1.f;
  CHECK(xs::npc::ChooseSchedule(a, ar2, 100.f, true) == (int)xs::npc::Schedule::Reload,
        "schedule: reload has priority");

  a.reloadLeft = 0.f;
  a.feet = xs::Vec3(0, 0, 0);
  a.eye = xs::Vec3(0, 0, 36);
  a.moveSpeed = 100.f;
  const bool moved = xs::npc::MoveTowards(a, xs::Vec3(1000, 0, 0), 1.f);
  CHECK(moved, "path step moves the NPC");
  CHECK(std::fabs(a.feet.x - 100.f) < 0.01f, "path step uses moveSpeed * dt");
  CHECK(std::fabs(a.eye.z - 36.f) < 0.01f && std::fabs(a.eye.x - 100.f) < 0.01f,
        "eye follows the feet");
  CHECK(!xs::npc::MoveTowards(a, xs::Vec3(100, 0, 0), 1.f), "arrived path does not move");
}

void TestEnemyMemoryAndSchedules() {
  const WeaponDef ar2 = Known("weapon_ar2", 30, "AR2", "AR2AltFire");
  Agent a;
  a.weapon = ar2.cls;
  a.clip = 30;
  a.reserve = 60;
  a.feet = xs::Vec3(0, 0, 0);
  xs::Vec3 enemy(100, 0, 0);
  auto b = xs::npc::UpdateBrain(a, ar2, enemy, true, true, 100.f, 0.1f, 10.0);
  CHECK(b.schedule == (int)xs::npc::Schedule::Attack && b.attack, "AI attacks a visible in-range enemy");
  CHECK(a.enemy.strength > 0.99f && a.alert, "AI remembers the visible enemy");
  b = xs::npc::UpdateBrain(a, ar2, enemy, false, true, 100.f, 0.1f, 10.5);
  CHECK(b.schedule == (int)xs::npc::Schedule::Search && b.move,
        "AI searches the last seen position after losing sight");
  CHECK((b.moveTarget - enemy).Length() < 0.01f, "search target is the last seen position");
  b = xs::npc::UpdateBrain(a, ar2, enemy, false, true, 100.f, 0.1f, 20.0);
  CHECK(b.schedule == (int)xs::npc::Schedule::Idle, "enemy memory expires to idle");
  a.clip = 0;
  b = xs::npc::UpdateBrain(a, ar2, enemy, true, true, 100.f, 0.1f, 21.0);
  CHECK(b.schedule == (int)xs::npc::Schedule::Reload && b.reload, "empty clip schedules reload");
  a.dead = true;
  b = xs::npc::UpdateBrain(a, ar2, enemy, true, true, 100.f, 0.1f, 22.0);
  CHECK(b.schedule == (int)xs::npc::Schedule::Dead, "dead NPC has the Dead schedule");
}

void TestSquadMemory() {
  xs::npc::Squad s;
  s.id = 1;
  s.Add(0);
  s.Add(1);
  xs::npc::EnemyMemory m;
  m.lastSeen = xs::Vec3(100, 20, 0);
  m.lastSeenAt = 5.0;
  m.strength = 0.8f;
  s.Share(m);
  Agent hidden;
  hidden.squad = 1;
  s.Apply(hidden);
  CHECK(hidden.enemy.strength > 0.79f && (hidden.enemy.lastSeen - m.lastSeen).Length() < 0.01f,
        "squad shares the enemy memory with a blind member");
  CHECK(s.leader == 0, "first squad member is the leader");
}

void TestCoverSelection() {
  const xs::Vec3 npc(0, 0, 0);
  const xs::Vec3 enemy(500, 0, 0);
  const std::vector<xs::Vec3> candidates = {xs::Vec3(100, 0, 0), xs::Vec3(100, 100, 0),
                                            xs::Vec3(100, -100, 0), xs::Vec3(400, 0, 0)};
  auto blocked = [](const xs::Vec3& a, const xs::Vec3&) {
    // only points off the x axis are hidden by the synthetic wall
    return std::fabs(a.y) > 40.f;
  };
  auto clear = [](const xs::Vec3&, const xs::Vec3&) { return true; };
  xs::Vec3 cover;
  CHECK(xs::npc::FindCover(candidates, npc, enemy, blocked, clear, 300.f, cover),
        "cover point found");
  CHECK(std::fabs(cover.y) > 40.f, "cover point is off the enemy line");
  CHECK((cover - npc).Length() <= 300.f, "cover point within reach");
}

void TestScheduleTaskQueue() {
  const WeaponDef ar2 = Known("weapon_ar2", 30, "AR2", "AR2AltFire");
  Agent a;
  a.weapon = ar2.cls;
  xs::npc::SetSchedule(a, xs::npc::Schedule::Attack, 1.0);
  CHECK(a.schedule == (int)xs::npc::Schedule::Attack, "attack schedule starts");
  CHECK(a.task == (int)xs::npc::Task::FaceEnemy, "attack starts by facing the enemy");
  CHECK(!a.scheduleDone, "the task queue is running");
  xs::npc::CompleteTask(a);
  CHECK(a.task == (int)xs::npc::Task::Attack, "face task completes into attack");
  xs::npc::CompleteTask(a);
  CHECK(a.task == (int)xs::npc::Task::Wait, "attack completes into the wait task");
  xs::npc::TickTasks(a, 0.2f);
  CHECK(a.scheduleDone && a.task == (int)xs::npc::Task::None, "timed wait ends the schedule");

  xs::npc::SetSchedule(a, xs::npc::Schedule::Reload, 2.0);
  CHECK(a.task == (int)xs::npc::Task::Reload, "reload task is first");
  xs::npc::CompleteTask(a);
  CHECK(a.task == (int)xs::npc::Task::Wait, "reload completes into wait");
  xs::npc::TickTasks(a, 0.2f);
  CHECK(a.scheduleDone, "reload schedule finishes");
}

void TestScheduleInterrupts() {
  Agent a;
  xs::npc::SetSchedule(a, xs::npc::Schedule::Attack, 1.0);
  CHECK(xs::npc::TryInterrupt(a, xs::npc::Schedule::MoveTo, 1.1) == false,
        "a lower-priority order cannot interrupt attack");
  CHECK(a.schedule == (int)xs::npc::Schedule::Attack, "attack keeps running");
  CHECK(xs::npc::TryInterrupt(a, xs::npc::Schedule::Search, 1.2),
        "search interrupts attack after losing sight");
  CHECK(a.schedule == (int)xs::npc::Schedule::Search, "search is running");
  CHECK(xs::npc::TryInterrupt(a, xs::npc::Schedule::Reload, 1.3),
        "reload interrupts search");
  CHECK(a.schedule == (int)xs::npc::Schedule::Reload, "reload is running");
  CHECK(!xs::npc::TryInterrupt(a, xs::npc::Schedule::Attack, 1.4),
        "attack cannot interrupt reload");
  CHECK(xs::npc::TryInterrupt(a, xs::npc::Schedule::TakeCover, 1.5),
        "cover interrupts reload");
  CHECK(xs::npc::TryInterrupt(a, xs::npc::Schedule::Dead, 1.6, true),
        "death forcibly interrupts everything");
  CHECK(a.schedule == (int)xs::npc::Schedule::Dead, "dead schedule is running");
}

void TestSquadRolesAndTactics() {
  std::vector<Agent> agents(5);
  for (size_t i = 0; i < agents.size(); i++) {
    agents[i].name = "member" + std::to_string(i);
    agents[i].feet = xs::Vec3((float)i * 30.f, 0, 0);
    agents[i].eye = agents[i].feet + xs::Vec3(0, 0, 36);
  }
  xs::npc::Squad sq;
  sq.id = 7;
  for (int i = 0; i < 5; i++) sq.Add(i);
  sq.AssignRoles(agents);
  CHECK(sq.leader == 0, "first living member is the leader");
  CHECK(agents[0].squadRole == (int)xs::npc::SquadRole::Leader, "leader role");
  CHECK(agents[1].squadRole == (int)xs::npc::SquadRole::Assault, "assault role");
  CHECK(agents[2].squadRole == (int)xs::npc::SquadRole::Suppress, "suppress role");
  CHECK(agents[3].squadRole == (int)xs::npc::SquadRole::Flank, "flank role");
  CHECK(agents[4].squadRole == (int)xs::npc::SquadRole::Cover, "cover role");
  agents[1].dead = true;
  sq.AssignRoles(agents);
  CHECK(agents[2].squadRole == (int)xs::npc::SquadRole::Assault,
        "dead members do not consume a role");

  const xs::Vec3 enemy(500, 0, 0);
  const std::vector<xs::Vec3> candidates = {
      xs::Vec3(120, 100, 0), xs::Vec3(120, -100, 0), xs::Vec3(260, 180, 0),
      xs::Vec3(260, -180, 0), xs::Vec3(700, 0, 0)};
  auto blocked = [](const xs::Vec3& a, const xs::Vec3&) { return std::fabs(a.y) > 40.f; };
  auto clear = [](const xs::Vec3&, const xs::Vec3&) { return true; };
  agents[1].dead = false;
  const xs::npc::SquadTactics plan = xs::npc::PlanSquadTactics(
      agents, sq, enemy, candidates, blocked, clear, 400.f, 10.0);
  CHECK(plan.live == 5, "five living squad members");
  CHECK(plan.leaders == 1 && plan.assaults == 1 && plan.suppressors == 1 && plan.flanks == 1 &&
            plan.covers == 1,
        "one member per tactical role");
  CHECK(plan.coverAssigned == 2, "suppress and cover members get cover points");
  CHECK(plan.flankAssigned == 1, "the flank member gets a flank point");
  CHECK(agents[2].hasCover && agents[4].hasCover, "cover members hold cover");
  CHECK((agents[2].coverGoal - agents[4].coverGoal).Length() > 32.f,
        "cover points are distributed, not shared");
  CHECK(agents[3].hasFlank, "flank member has a flank goal");
  CHECK(std::fabs(agents[3].flankGoal.y) > 40.f, "flank point is off the enemy line");
  CHECK(agents[2].schedule == (int)xs::npc::Schedule::TakeCover &&
            agents[2].task == (int)xs::npc::Task::FindCover,
        "cover order starts with FindCover");
  CHECK(agents[3].schedule == (int)xs::npc::Schedule::Flank &&
            agents[3].task == (int)xs::npc::Task::WaitForSquad,
        "flank order waits for the squad");
}

void TestFirePropagation() {
  Agent a;
  a.name = "dummy";
  a.feet = xs::Vec3(0, 0, 0);
  a.health = 100.f;
  std::vector<Agent> agents{a};
  std::vector<FireField> fires;
  xs::npc::AddFire(fires, xs::Vec3(0, 0, 0), 64.f, 64.f, 5.f);
  const int burned = xs::npc::DamageAgents(fires, 1.f, agents);
  CHECK(burned == 1, "fire burns the NPC in its radius");
  CHECK(agents[0].burning, "NPC is marked burning");
  CHECK(std::fabs(agents[0].health - 78.f) < 0.01f, "22 HP/s at the fire centre");

  const int out = xs::npc::Extinguish(fires, xs::Vec3(0, 0, 0), 45.f);
  CHECK(out == 1 && fires.empty(), "extinguisher removes the fire field");
  xs::npc::DamageAgents(fires, 0.1f, agents);
  CHECK(!agents[0].burning, "NPC stops burning after extinguishing");
}

void TestDeathRagdollTransition() {
  Agent alive;
  CHECK(!xs::npc::TakeRagdollTransition(alive), "a living NPC has no ragdoll");

  Agent a;
  a.name = "victim";
  a.feet = xs::Vec3(0, 0, 0);
  a.health = 10.f;
  std::vector<Agent> agents{a};
  std::vector<FireField> fires;
  xs::npc::AddFire(fires, xs::Vec3(0, 0, 0), 64.f, 64.f, 5.f);
  xs::npc::DamageAgents(fires, 1.f, agents);
  CHECK(agents[0].dead && agents[0].health == 0.f, "fire reduces the NPC to a corpse");
  CHECK(xs::npc::TakeRagdollTransition(agents[0]), "death triggers one ragdoll transition");
  CHECK(agents[0].ragdollSpawned, "the transition is recorded on the agent");
  CHECK(!xs::npc::TakeRagdollTransition(agents[0]), "a corpse becomes a ragdoll only once");
  agents[0].ragdoll = 3;
  CHECK(!xs::npc::TakeRagdollTransition(agents[0]), "an existing ragdoll is not replaced");
}

}  // namespace

int main() {
  TestAttackConditions();
  TestSelection();
  TestAmmoAndReload();
  TestSecondary();
  TestScheduleAndPath();
  TestEnemyMemoryAndSchedules();
  TestSquadMemory();
  TestCoverSelection();
  TestFirePropagation();
  TestDeathRagdollTransition();
  TestScheduleTaskQueue();
  TestScheduleInterrupts();
  TestSquadRolesAndTactics();
  if (g_fail == 0) std::printf("npc weapon tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
