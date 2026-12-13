// Tests for the entity I/O (xsource/entity_io.hpp): the output text, the order of
// the actions, the event queue, the names, and the logic entities (logic_auto,
// logic_relay, logic_timer, trigger_multiple, trigger_once, point_template,
// env_entity_maker).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "xsource/entity_io.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}

using xs::io::Entity;
using xs::io::EntityWorld;
using xs::io::Variant;
using KV = std::vector<std::pair<std::string, std::string>>;

// a plain class that counts the inputs it gets ("Hit") and remembers the last activator
class Sink : public Entity {
 public:
  using Entity::Entity;
  int hits = 0;
  int lastActivator = xs::io::kNoEntity;
  std::string lastValue;
  bool AcceptInput(const std::string& input, int activator, int, const Variant& value, int) override {
    if (input != "Hit") return false;
    hits++;
    lastActivator = activator;
    lastValue = value.AsString();
    return true;
  }
};

void RegisterSink(EntityWorld& w) {
  w.Register("sink", [](EntityWorld& world, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<Sink>(world, id, c);
  });
}

Sink* SinkOf(EntityWorld& w, int id) { return dynamic_cast<Sink*>(w.Get(id)); }

class VelocitySink : public Sink {
 public:
  using Sink::Sink;
  int velocityCalls = 0;
  xs::Vec3 velocity;
  void ApplyVelocity(const xs::Vec3& v) override {
    velocity = v;
    velocityCalls++;
  }
};

void RegisterVelocitySink(EntityWorld& w) {
  w.Register("velocity_sink", [](EntityWorld& world, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<VelocitySink>(world, id, c);
  });
}

VelocitySink* VelocitySinkOf(EntityWorld& w, int id) {
  return dynamic_cast<VelocitySink*>(w.Get(id));
}

bool Near(float a, float b, float epsilon = 0.001f) { return std::fabs(a - b) <= epsilon; }

}  // namespace

int main() {
  using namespace xs::io;

  // ---- the output text ("target,input,param,delay,times")
  {
    OutputAction a = OutputAction::Parse("door,Open,,1.5,2", 7);
    Check(a.target == "door" && a.input == "Open", "parse: target and input");
    Check(!a.hasParam && a.delay == 1.5f && a.timesToFire == 2 && a.id == 7, "parse: delay, times, id");
    OutputAction d = OutputAction::Parse("door", 1);
    Check(d.input == "Use" && d.timesToFire == kFireAlways && d.delay == 0.f, "parse: default input Use, always");
    OutputAction p = OutputAction::Parse("light,SetPattern,a,b,c,0,0", 2);
    Check(p.param == "a" && p.timesToFire == kFireAlways, "parse: extra fields are ignored");
    OutputAction e = OutputAction::Parse(std::string("snd\x1b" "PlaySound\x1b" "a, b\x1b" "0.5\x1b" "-1"), 3);
    Check(e.target == "snd" && e.input == "PlaySound" && e.param == "a, b", "parse: ESC delimiter keeps commas");
    Check(e.delay == 0.5f && e.timesToFire == kFireAlways, "parse: ESC delimiter, times -1 is always");
    OutputAction z = OutputAction::Parse("x,Y,,0,0", 4);
    Check(z.timesToFire == kFireAlways, "parse: times 0 means always");
    OutputAction t = OutputAction::Parse("x,Y,,0,3", 4);
    Check(t.timesToFire == 3, "parse: times N");
  }

  // ---- the order of an output's actions: the newest line first
  {
    OutputList list;
    list.Parse("first,A", 1);
    list.Parse("second,B", 2);
    Check(list.Actions().size() == 2 && list.Actions()[0].target == "second", "list: the last parsed action runs first");
    list.Parse("third,C,,0.25", 3);
    Check(list.MaxDelay() == 0.25f, "list: MaxDelay is the longest delay");
  }

  // ---- the queue: due order, equal times first in first out
  {
    EventQueue q;
    PendingEvent a; a.fireTime = 2.0; a.target = "a"; q.Add(a);
    PendingEvent b; b.fireTime = 1.0; b.target = "b"; q.Add(b);
    PendingEvent c; c.fireTime = 1.0; c.target = "c"; q.Add(c);
    auto due = q.TakeDue(1.0);
    Check(due.size() == 2 && due[0].target == "b" && due[1].target == "c", "queue: equal times keep their order");
    Check(q.Size() == 1 && q.TakeDue(1.5).empty() && q.TakeDue(2.0).size() == 1, "queue: later events wait");
  }

  // ---- names: exact, prefix with '*', procedural, class fallback
  {
    EntityWorld w;
    RegisterSink(w);
    w.SetNow(0);
    const int a = w.Spawn("sink", KV{{"targetname", "door_1"}});
    const int b = w.Spawn("sink", KV{{"targetname", "DOOR_2"}});
    const int c = w.Spawn("sink", KV{});
    w.ActivateAll();
    Check(w.FindTargets("door_1", kNoEntity, kNoEntity) == std::vector<int>{a}, "names: exact name");
    Check(w.FindTargets("Door_2", kNoEntity, kNoEntity) == std::vector<int>{b}, "names: case-insensitive");
    Check(w.FindTargets("door*", kNoEntity, kNoEntity).size() == 2, "names: trailing * is a prefix");
    Check(w.FindTargets("sink", kNoEntity, kNoEntity).size() == 3, "names: falls back to the class name");
    Check(w.FindTargets("*", kNoEntity, kNoEntity).size() == 3, "names: * matches every entity");
    Check(w.FindTargets("!activator", c, kNoEntity) == std::vector<int>{c}, "names: !activator");
    Check(w.FindTargets("!caller", kNoEntity, a) == std::vector<int>{a}, "names: !caller");
    Check(w.FindTargets("!player", kNoEntity, kNoEntity).empty(), "names: !player is empty without a player");
    const int p = w.SpawnPlayer();
    Check(w.FindTargets("!player", kNoEntity, kNoEntity) == std::vector<int>{p}, "names: !player finds the player");
    w.Remove(b);
    Check(w.FindTargets("door*", kNoEntity, kNoEntity) == std::vector<int>{a}, "names: removed entities do not match");
  }

  // ---- outputs: delays, the parameter override, the counting, the ESC delimiter
  {
    EntityWorld w;
    RegisterSink(w);
    w.SetNow(0);
    const int target = w.Spawn("sink", KV{{"targetname", "t"}});
    const int src = w.Spawn("sink", KV{{"targetname", "src"}, {"OnTrigger", "t,Hit,,0.5"}});
    w.ActivateAll();
    Entity* s = w.Get(src);
    s->FireOutput("OnTrigger", Variant::Void(), kNoEntity, src, 0.f);
    Check(w.Queue().Size() == 1 && SinkOf(w, target)->hits == 0, "output: queued, not fired at once");
    w.Update(0.4);
    Check(SinkOf(w, target)->hits == 0, "output: not before its delay");
    w.Update(0.5);
    Check(SinkOf(w, target)->hits == 1, "output: fires at its delay");
  }
  {
    EntityWorld w;
    RegisterSink(w);
    w.SetNow(0);
    const int target = w.Spawn("sink", KV{{"targetname", "t"}});
    const int src = w.Spawn("sink", KV{{"targetname", "src"}, {"OnTrigger", "t,Hit,,0,2"}});
    w.ActivateAll();
    Entity* s = w.Get(src);
    for (int i = 0; i < 3; i++) {
      s->FireOutput("OnTrigger", Variant::Void(), kNoEntity, src, 0.f);
      w.Update(0.01 * (i + 1));
    }
    Check(SinkOf(w, target)->hits == 2, "output: times 2 fires twice, then the action is gone");
    Check(s->FindOutput("OnTrigger")->Empty(), "output: the spent action leaves its list");
  }
  {
    EntityWorld w;
    RegisterSink(w);
    w.SetNow(0);
    const int target = w.Spawn("sink", KV{{"targetname", "t"}});
    const int src = w.Spawn("sink", KV{{"targetname", "src"}});
    w.ActivateAll();
    // a parameter override ignores the output's extra delay (Source's FireOutput)
    w.Get(src)->Output("OnX").Parse("t,Hit,param,0", 1);
    w.Get(src)->FireOutput("OnX", Variant::Void(), kNoEntity, src, 5.0f);
    w.Update(0.1);
    Check(SinkOf(w, target)->hits == 1, "output: a parameter override ignores the extra delay");
    Check(w.Queue().Size() == 0, "output: queue is empty after the fire");
  }

  // ---- the relay: waits until its outputs ran, EnableRefire, the fast retrigger flag, remove on fire
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int relay = w.Spawn("logic_relay", KV{{"targetname", "r"}, {"OnTrigger", "s,Hit,,0.5"}});
    w.ActivateAll();
    w.Input("r", "Trigger", Variant::Void(), kNoEntity, kNoEntity);
    w.Input("r", "Trigger", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    w.Update(0.5);
    Check(SinkOf(w, sink)->hits == 1, "relay: the second trigger is ignored while it waits");
    w.Update(0.6);
    w.Input("r", "Trigger", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(1.2);
    Check(SinkOf(w, sink)->hits == 2, "relay: it fires again after the refire delay");
    (void)relay;
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_relay", KV{{"targetname", "r"}, {"spawnflags", "2"}, {"OnTrigger", "s,Hit"}});
    w.ActivateAll();
    w.Input("r", "Trigger", Variant::Void(), kNoEntity, kNoEntity);
    w.Input("r", "Trigger", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->hits == 2, "relay: spawnflags 2 allows a fast retrigger");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int relay = w.Spawn("logic_relay", KV{{"targetname", "r"}, {"spawnflags", "1"}, {"OnTrigger", "s,Hit"}});
    w.ActivateAll();
    w.Input("r", "Trigger", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->hits == 1 && w.Get(relay)->Removed(), "relay: spawnflags 1 removes it on fire");
  }

  // ---- multisource: every entity targeting it must toggle it once
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int a = w.Spawn("sink", KV{{"target", "master"}});
    const int b = w.Spawn("sink", KV{{"target", "master"}});
    const int master = w.Spawn("multisource", KV{{"targetname", "master"},
                                                 {"OnTrigger", "s,Hit"}});
    w.ActivateAll();
    w.Update(0.2);  // the Register think (Source: 0.1 s after spawn)
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, a);
    w.Update(0.3);
    Check(SinkOf(w, sink)->hits == 0, "multisource: one member is not enough");
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, b);
    w.Update(0.4);
    Check(SinkOf(w, sink)->hits == 1, "multisource: all members fire OnTrigger");
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, b);
    w.Update(0.5);
    Check(SinkOf(w, sink)->hits == 1, "multisource: toggling one member off does not re-fire");
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, b);
    w.Update(0.6);
    Check(SinkOf(w, sink)->hits == 2, "multisource: fires again when all are on");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int a = w.Spawn("sink", KV{{"target", "master"}});
    const int master = w.Spawn("multisource", KV{{"targetname", "master"},
                                                 {"globalstate", "gs"},
                                                 {"OnTrigger", "s,Hit"}});
    w.Globals().Add("gs", GlobalState::Off);
    w.ActivateAll();
    w.Update(0.2);
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, a);
    w.Update(0.3);
    Check(SinkOf(w, sink)->hits == 0, "multisource: a missing global ON state blocks the output");
    w.Globals().SetState("gs", GlobalState::On);
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, a);  // off
    w.InputTo(master, "Use", Variant::Void(), kNoEntity, a);  // on
    w.Update(0.4);
    Check(SinkOf(w, sink)->hits == 1, "multisource: the global ON state lets it fire");
  }

  // ---- the timer: RefireTime, the minimum, disable/enable, up-down
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_timer", KV{{"targetname", "tm"}, {"RefireTime", "1"}, {"OnTimer", "s,Hit"}});
    w.ActivateAll();
    w.Update(0.5);
    Check(SinkOf(w, sink)->hits == 0, "timer: nothing before RefireTime");
    w.Update(1.0);
    w.Update(2.0);
    Check(SinkOf(w, sink)->hits == 2, "timer: OnTimer every RefireTime");
    w.Input("tm", "Disable", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(5.0);
    Check(SinkOf(w, sink)->hits == 2, "timer: Disable stops it");
    w.Input("tm", "Enable", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(5.5);
    w.Update(6.0);
    Check(SinkOf(w, sink)->hits == 3, "timer: Enable starts a new interval");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_timer", KV{{"targetname", "tm"}, {"RefireTime", "0"}, {"OnTimer", "s,Hit"}});
    w.ActivateAll();
    // Source clamps the refire to 0.01 before it checks it, so the timer runs (one think per update)
    w.Update(10.0);
    Check(SinkOf(w, sink)->hits == 1, "timer: RefireTime 0 is clamped to 0.01 and runs");
    w.Update(10.02);
    Check(SinkOf(w, sink)->hits == 2, "timer: the clamped interval repeats");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_timer", KV{{"targetname", "tm"}, {"RefireTime", "0.5"}, {"spawnflags", "1"},
                              {"OnTimerHigh", "s,Hit,high"}, {"OnTimerLow", "s,Hit,low"}});
    w.ActivateAll();
    w.Update(0.5);
    w.Update(1.0);
    w.Update(1.5);
    Check(SinkOf(w, sink)->hits == 3, "timer: up-down fires high, low, high");
  }

  // ---- logic_auto: OnNewGame then OnMapSpawn, 0.2 s after the start; fire once
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    w.SetMapLoad(MapLoad::NewGame);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int autoEnt = w.Spawn("logic_auto", KV{{"OnNewGame", "s,Hit"}, {"OnMapSpawn", "s,Hit"}, {"spawnflags", "1"}});
    w.ActivateAll();
    w.Update(0.1);
    Check(SinkOf(w, sink)->hits == 0, "logic_auto: not before 0.2 s");
    w.Update(0.25);
    w.Update(0.3);
    Check(SinkOf(w, sink)->hits == 2, "logic_auto: OnNewGame and OnMapSpawn");
    Check(w.Get(autoEnt)->Removed(), "logic_auto: spawnflags 1 removes it");
  }

  // ---- triggers: OnStartTouch, OnTrigger with the wait, OnEndTouch; trigger_once is spent
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    bool touching = false;
    w.SetPlayerTouch([&](int model) { return model == 3 && touching; });
    w.SpawnPlayer();
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("trigger_multiple", KV{{"targetname", "trig"}, {"model", "*3"}, {"spawnflags", "1"}, {"wait", "1"},
                                   {"OnStartTouch", "s,Hit,start"}, {"OnTrigger", "s,Hit,fire"},
                                   {"OnEndTouch", "s,Hit,end"}});
    w.ActivateAll();
    w.Update(0.0);
    touching = true;
    w.Update(0.1);
    Check(SinkOf(w, sink)->hits == 2, "trigger: OnStartTouch and OnTrigger on entry");
    w.Update(0.5);
    Check(SinkOf(w, sink)->hits == 2, "trigger: nothing while the wait lasts");
    w.Update(1.2);
    Check(SinkOf(w, sink)->hits == 3, "trigger: OnTrigger again after the wait while the player stays");
    touching = false;
    w.Update(1.3);
    Check(SinkOf(w, sink)->hits == 4, "trigger: OnEndTouch when the player leaves");
    Check(SinkOf(w, sink)->lastActivator == w.PlayerId(), "trigger: the activator is the player");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    bool touching = true;
    w.SetPlayerTouch([&](int model) { return model == 2 && touching; });
    w.SpawnPlayer();
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int once = w.Spawn("trigger_once", KV{{"targetname", "o"}, {"model", "*2"}, {"spawnflags", "1"},
                                                {"OnTrigger", "s,Hit"}});
    w.ActivateAll();
    w.Update(0.0);
    w.Update(1.0);
    w.Update(2.0);
    Check(SinkOf(w, sink)->hits == 1, "trigger_once: fires once while the player stays");
    Check(w.Get(once)->Removed(), "trigger_once: removed after its fire");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    w.SetPlayerTouch([](int) { return true; });
    w.SpawnPlayer();
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("trigger_multiple", KV{{"targetname", "trig"}, {"model", "*4"}, {"spawnflags", "0"},
                                   {"OnTrigger", "s,Hit"}});
    w.ActivateAll();
    w.Update(0.0);
    w.Update(1.0);
    Check(SinkOf(w, sink)->hits == 0, "trigger: the filter (spawnflags without clients) blocks the player");
  }

  // ---- a chain: auto -> relay -> sink, all in one update at the same time
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    w.SetMapLoad(MapLoad::NewGame);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_relay", KV{{"targetname", "r"}, {"OnTrigger", "s,Hit"}});
    w.Spawn("logic_auto", KV{{"OnMapSpawn", "r,Trigger"}});
    w.ActivateAll();
    w.Update(0.25);
    Check(SinkOf(w, sink)->hits == 1, "chain: logic_auto -> relay -> sink");
  }

  // ---- math_counter: OutValue on every change, OnHitMin / OnHitMax once, the clamp
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int counter = w.Spawn("math_counter", KV{{"targetname", "c"}, {"startvalue", "5"}, {"min", "0"},
                                                    {"max", "10"}, {"OnHitMax", "s,Hit,max"},
                                                    {"OnHitMin", "s,Hit,min"}, {"OutValue", "s,Hit"},
                                                    {"OnGetValue", "s,Hit"}});
    w.ActivateAll();
    w.Input("c", "Add", Variant::Float(3), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->hits == 1 && SinkOf(w, sink)->lastValue == "8", "counter: Add 3 gives OutValue 8");
    w.Input("c", "SetValue", Variant::Float(12), kNoEntity, kNoEntity);
    w.Update(0.1);
    Check(SinkOf(w, sink)->lastValue == "10", "counter: the value clamps to max");
    Check(SinkOf(w, sink)->hits == 3, "counter: SetValue above max fires OutValue and OnHitMax once");
    w.Input("c", "Add", Variant::Float(1), kNoEntity, kNoEntity);
    w.Update(0.2);
    Check(SinkOf(w, sink)->hits == 4, "counter: OnHitMax does not fire again while at max");
    w.Input("c", "SetValue", Variant::Float(-5), kNoEntity, kNoEntity);
    w.Update(0.3);
    Check(SinkOf(w, sink)->hits == 6 && SinkOf(w, sink)->lastValue == "0", "counter: below min fires OnHitMin and clamps");
    w.Input("c", "SetValueNoFire", Variant::Float(42), kNoEntity, kNoEntity);
    w.Update(0.4);
    Check(SinkOf(w, sink)->hits == 6, "counter: SetValueNoFire is silent");
    w.Input("c", "GetValue", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.5);
    Check(SinkOf(w, sink)->lastValue == "10", "counter: GetValue reads the clamped 10");
    w.Input("c", "Disable", Variant::Void(), kNoEntity, kNoEntity);
    const int before = SinkOf(w, sink)->hits;
    w.Input("c", "Add", Variant::Float(5), kNoEntity, kNoEntity);
    w.Update(0.6);
    Check(SinkOf(w, sink)->hits == before, "counter: Disable ignores Add");
    (void)counter;
  }

  // ---- math_remap: the range map, the out-of-range and clamp flags
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int sinkI = w.Spawn("sink", KV{{"targetname", "si"}});
    const int sinkC = w.Spawn("sink", KV{{"targetname", "sc"}});
    w.Spawn("math_remap", KV{{"targetname", "r"}, {"in1", "0"}, {"in2", "10"}, {"out1", "0"}, {"out2", "100"},
                             {"OutValue", "s,Hit"}});
    w.Spawn("math_remap", KV{{"targetname", "ri"}, {"in1", "0"}, {"in2", "10"}, {"out1", "0"}, {"out2", "100"},
                             {"spawnflags", "1"}, {"OutValue", "si,Hit"}});
    w.Spawn("math_remap", KV{{"targetname", "rc"}, {"in1", "0"}, {"in2", "10"}, {"out1", "0"}, {"out2", "100"},
                             {"spawnflags", "2"}, {"OutValue", "sc,Hit"}});
    w.ActivateAll();
    w.Input("r", "InValue", Variant::Float(5), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->lastValue == "50", "remap: 5 of 0..10 maps to 50 of 0..100");
    w.Input("r", "InValue", Variant::Float(20), kNoEntity, kNoEntity);
    w.Update(0.1);
    Check(SinkOf(w, sink)->lastValue == "200", "remap: without a flag an outside value extrapolates");
    w.Input("ri", "InValue", Variant::Float(20), kNoEntity, kNoEntity);
    w.Update(0.2);
    Check(SinkOf(w, sinkI)->hits == 0, "remap: spawnflags 1 ignores a value outside the input range");
    w.Input("rc", "InValue", Variant::Float(20), kNoEntity, kNoEntity);
    w.Update(0.3);
    Check(SinkOf(w, sinkC)->lastValue == "100", "remap: spawnflags 2 clamps the output");
    w.Input("rc", "Disable", Variant::Void(), kNoEntity, kNoEntity);
    w.Input("rc", "InValue", Variant::Float(5), kNoEntity, kNoEntity);
    w.Update(0.4);
    Check(SinkOf(w, sinkC)->hits == 1, "remap: Disable stops OutValue");
    (void)sinkI;
  }

  // ---- logic_compare: OnEqualTo, OnNotEqualTo with OnLessThan / OnGreaterThan
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_compare", KV{{"targetname", "cmp"}, {"CompareValue", "5"}, {"OnEqualTo", "s,Hit,eq"},
                                {"OnNotEqualTo", "s,Hit,ne"}, {"OnLessThan", "s,Hit,lt"},
                                {"OnGreaterThan", "s,Hit,gt"}});
    w.ActivateAll();
    w.Input("cmp", "SetValueCompare", Variant::Float(5), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->hits == 1 && SinkOf(w, sink)->lastValue == "eq", "compare: equal fires OnEqualTo only");
    w.Input("cmp", "SetValueCompare", Variant::Float(3), kNoEntity, kNoEntity);
    w.Update(0.1);
    Check(SinkOf(w, sink)->hits == 3 && SinkOf(w, sink)->lastValue == "lt", "compare: less fires OnNotEqualTo and OnLessThan");
    w.Input("cmp", "SetCompareValue", Variant::Float(1), kNoEntity, kNoEntity);
    w.Input("cmp", "Compare", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.2);
    Check(SinkOf(w, sink)->lastValue == "gt", "compare: Compare re-tests the last value");
    w.Input("cmp", "SetValue", Variant::Float(9), kNoEntity, kNoEntity);
    w.Update(0.3);
    Check(SinkOf(w, sink)->hits == 5, "compare: SetValue only stores the value");
  }

  // ---- logic_case: text cases, OnDefault, PickRandom / PickRandomShuffle
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_case", KV{{"targetname", "lc"}, {"Case01", "a"}, {"Case02", "b"}, {"Case03", "2.5"},
                             {"OnCase01", "s,Hit,c1"}, {"OnCase02", "s,Hit,c2"}, {"OnDefault", "s,Hit,def"}});
    w.ActivateAll();
    w.Input("lc", "InValue", Variant::String("B"), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->lastValue == "c2", "case: the input compares without case");
    w.Input("lc", "InValue", Variant::String("c"), kNoEntity, kNoEntity);
    w.Update(0.1);
    Check(SinkOf(w, sink)->lastValue == "def", "case: no match fires OnDefault");
    w.Input("lc", "InValue", Variant::Float(2.5f), kNoEntity, kNoEntity);
    w.Update(0.2);
    Check(SinkOf(w, sink)->lastValue == "def", "case: Case03 has no output, so it is not fired");
    // PickRandom picks among the cases that have outputs (OnCase01, OnCase02)
    int c1 = 0, c2 = 0;
    for (int i = 0; i < 40; i++) {
      w.Input("lc", "PickRandom", Variant::Void(), kNoEntity, kNoEntity);
      w.Update(0.3 + i * 0.01);
      if (SinkOf(w, sink)->lastValue == "c1") c1++;
      if (SinkOf(w, sink)->lastValue == "c2") c2++;
    }
    Check(c1 > 0 && c2 > 0, "case: PickRandom reaches every case with an output");
    // shuffle never repeats the previous case
    std::string prev;
    bool repeat = false;
    for (int i = 0; i < 60; i++) {
      w.Input("lc", "PickRandomShuffle", Variant::Void(), kNoEntity, kNoEntity);
      w.Update(1.0 + i * 0.01);
      if (SinkOf(w, sink)->lastValue == prev) repeat = true;
      prev = SinkOf(w, sink)->lastValue;
    }
    Check(!repeat, "case: PickRandomShuffle never repeats the case it just fired");
  }

  // ---- logic_branch and logic_branch_listener
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("logic_branch", KV{{"targetname", "b1"}, {"InitialValue", "1"}});
    w.Spawn("logic_branch", KV{{"targetname", "b2"}, {"InitialValue", "1"}});
    w.Spawn("logic_branch", KV{{"targetname", "b3"}, {"InitialValue", "1"}, {"OnTrue", "s,Hit,true"},
                               {"OnFalse", "s,Hit,false"}});
    w.Spawn("logic_branch_listener", KV{{"targetname", "l"}, {"Branch01", "b1"}, {"Branch02", "b2"},
                                        {"OnAllTrue", "s,Hit,all_true"}, {"OnAllFalse", "s,Hit,all_false"},
                                        {"OnMixed", "s,Hit,mixed"}});
    w.ActivateAll();
    w.Input("b3", "Test", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->lastValue == "true", "branch: Test fires OnTrue for a true value");
    w.Input("b3", "SetValueTest", Variant::Int(0), kNoEntity, kNoEntity);
    w.Update(0.1);
    Check(SinkOf(w, sink)->lastValue == "false", "branch: SetValueTest fires OnFalse");
    w.Input("b1", "SetValueTest", Variant::Int(0), kNoEntity, kNoEntity);
    w.Update(0.2);
    Check(SinkOf(w, sink)->lastValue == "mixed", "branch_listener: one false of two is OnMixed");
    w.Input("b2", "ToggleTest", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.3);
    Check(SinkOf(w, sink)->lastValue == "all_false", "branch_listener: both false is OnAllFalse");
    w.Input("b1", "SetValueTest", Variant::Int(1), kNoEntity, kNoEntity);
    w.Input("b2", "SetValueTest", Variant::Int(1), kNoEntity, kNoEntity);
    w.Update(0.4);
    Check(SinkOf(w, sink)->lastValue == "all_true", "branch_listener: both true is OnAllTrue");
  }

  // ---- env_global: the state and counter table (the game keeps it across maps)
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    GlobalStateTable globals;
    w.SetGlobals(&globals);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.Spawn("env_global", KV{{"targetname", "g"}, {"globalstate", "story_done"}, {"spawnflags", "1"},
                             {"initialstate", "1"}, {"counter", "7"}, {"Counter", "s,Hit"}});
    w.ActivateAll();
    Check(globals.InTable("story_done") && globals.State("story_done") == GlobalState::On,
          "env_global: spawnflags 1 stores the initial state");
    Check(globals.Counter("story_done") == 7, "env_global: the counter key is stored");
    w.Input("g", "GetCounter", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(SinkOf(w, sink)->lastValue == "7", "env_global: GetCounter fires the Counter output");
    w.Input("g", "SetCounter", Variant::Int(3), kNoEntity, kNoEntity);
    w.Input("g", "AddToCounter", Variant::Int(2), kNoEntity, kNoEntity);
    Check(globals.Counter("story_done") == 5, "env_global: SetCounter and AddToCounter");
    w.Input("g", "TurnOff", Variant::Void(), kNoEntity, kNoEntity);
    Check(globals.State("story_done") == GlobalState::Off, "env_global: TurnOff");
    w.Input("g", "Toggle", Variant::Void(), kNoEntity, kNoEntity);
    Check(globals.State("story_done") == GlobalState::On, "env_global: Toggle from off is on");
    w.Input("g", "Remove", Variant::Void(), kNoEntity, kNoEntity);
    Check(globals.State("story_done") == GlobalState::Dead, "env_global: Remove is DEAD");
    w.Input("g", "Toggle", Variant::Void(), kNoEntity, kNoEntity);
    Check(globals.State("story_done") == GlobalState::Dead, "env_global: a DEAD state does not toggle");
    // a second world with the same table sees the state (a level change)
    EntityWorld w2;
    RegisterLogicEntities(w2);
    w2.SetGlobals(&globals);
    w2.SetNow(0);
    w2.Spawn("env_global", KV{{"targetname", "g"}, {"globalstate", "story_done"}});
    w2.ActivateAll();
    Check(w2.Globals().State("story_done") == GlobalState::Dead, "env_global: the table survives a level change");
    // an env_global without a globalstate removes itself (Source's UTIL_Remove in Spawn)
    const int empty = w2.Spawn("env_global", KV{{"targetname", "emptier"}});
    Check(w2.Get(empty)->Removed(), "env_global: no globalstate removes the entity");
  }

  // ---- the filters and the trigger's filtername
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0);
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    const int player = w.SpawnPlayer();
    const int actor = w.Spawn("sink", KV{{"targetname", "actor"}});
    w.SetEntityMass([actor](int id) { return id == actor ? 50.f : 0.f; });
    w.Spawn("filter_activator_name", KV{{"targetname", "fname"}, {"filtername", "!player"},
                                        {"OnPass", "s,Hit,pass"}, {"OnFail", "s,Hit,fail"}});
    w.Spawn("filter_activator_name", KV{{"targetname", "fneg"}, {"filtername", "!player"}, {"Negated", "1"},
                                        {"OnPass", "s,Hit,npass"}, {"OnFail", "s,Hit,nfail"}});
    w.Spawn("filter_activator_class", KV{{"targetname", "fclass"}, {"filterclass", "sink"},
                                         {"OnPass", "s,Hit,cpass"}, {"OnFail", "s,Hit,cfail"}});
    w.Spawn("filter_activator_mass_greater", KV{{"targetname", "fmass"}, {"filtermass", "10"},
                                                {"OnPass", "s,Hit,mpass"}, {"OnFail", "s,Hit,mfail"}});
    w.Spawn("filter_multi", KV{{"targetname", "fand"}, {"FilterType", "0"}, {"Filter01", "fclass"},
                               {"Filter02", "fname"}, {"OnPass", "s,Hit,andpass"}, {"OnFail", "s,Hit,andfail"}});
    w.Spawn("filter_damage_type", KV{{"targetname", "fdmg"}, {"damagetype", "32"}});
    w.ActivateAll();
    w.Input("fname", "TestActivator", Variant::Void(), player, player);
    w.Update(0.0);
    Check(SinkOf(w, sink)->lastValue == "pass", "filter_name: !player passes the player");
    Check(w.PassesFilter("fname", kNoEntity, player) && !w.PassesFilter("fname", kNoEntity, actor),
          "filter_name: the world's PassesFilter");
    w.Input("fneg", "TestActivator", Variant::Void(), player, player);
    w.Update(0.1);
    Check(SinkOf(w, sink)->lastValue == "nfail", "filter: Negated turns the answer around");
    w.Input("fclass", "TestActivator", Variant::Void(), actor, player);
    w.Update(0.2);
    Check(SinkOf(w, sink)->lastValue == "cpass", "filter_class: a sink passes a sink filter");
    w.Input("fmass", "TestActivator", Variant::Void(), actor, player);
    w.Update(0.3);
    Check(SinkOf(w, sink)->lastValue == "mpass", "filter_mass_greater: 50 kg passes a 10 kg filter");
    Check(!w.PassesFilter("fmass", kNoEntity, player), "filter_mass_greater: no physics object fails");
    w.Input("fand", "TestActivator", Variant::Void(), actor, player);
    w.Update(0.4);
    Check(SinkOf(w, sink)->lastValue == "andfail", "filter_multi: AND fails when one filter fails");
    Check(w.PassesDamageFilter("fdmg", 32), "filter_damage_type: the type matches");
    Check(!w.PassesDamageFilter("fdmg", 64), "filter_damage_type: another type fails");
    Check(w.PassesFilter("missing", kNoEntity, player), "filter: a missing filter passes");

    // the trigger's filtername gates the touch
    bool touching = true;
    w.SetPlayerTouch([&](int model) { return model == 5 && touching; });
    w.Spawn("trigger_multiple", KV{{"targetname", "gate"}, {"model", "*5"}, {"spawnflags", "1"},
                                   {"filtername", "fname"}, {"OnTrigger", "s,Hit,gate"}});
    w.Spawn("trigger_multiple", KV{{"targetname", "blocked"}, {"model", "*5"}, {"spawnflags", "1"},
                                   {"filtername", "fclass"}, {"OnTrigger", "s,Hit,blocked"}});
    w.ActivateAll();
    w.Update(1.0);
    Check(SinkOf(w, sink)->lastValue == "gate", "trigger: the filtername filter that passes lets it fire");
    w.Update(2.0);
    Check(SinkOf(w, sink)->lastValue == "gate", "trigger: the failing filter keeps it from firing");
  }

  // ---- point_template: remove source entities, preserve local transforms, fix up I/O names
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0.0);
    const int source = w.Spawn("logic_relay", KV{{"targetname", "crate"},
                                                  {"origin", "10 0 0"},
                                                  {"angles", "0 0 0"},
                                                  {"OnTrigger", "recipient,Hit"}});
    w.Spawn("sink", KV{{"targetname", "recipient"}});
    const int templateId = w.Spawn("point_template", KV{{"targetname", "crate_template"},
                                                        {"origin", "10 0 0"},
                                                        {"angles", "0 0 0"},
                                                        {"Template01", "crate"},
                                                        {"Template02", "recipient"}});
    w.PostSpawnAll();
    Check(w.Get(source)->Removed(), "point_template: source entity is removed after capture");
    Check(!w.Get(templateId)->Removed(), "point_template: template controller remains live");
    w.ActivateAll();
    const size_t beforeSpawn = w.Count();
    w.Input("crate_template", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    const int relayCopy = (int)beforeSpawn;
    const int sinkCopy = relayCopy + 1;
    Check(w.Count() == beforeSpawn + 2, "point_template: ForceSpawn creates one copy of each entity");
    Check(w.Get(relayCopy) && w.Get(relayCopy)->Name() == "crate" &&
              w.Get(sinkCopy) && w.Get(sinkCopy)->Name() == "recipient&0001",
          "point_template: referenced cloned targetname receives unique instance suffix");
    if (w.Count() == beforeSpawn + 2) {
      const Entity* copy = w.Get(relayCopy);
      Check(copy && copy->Key("origin") == "10 0 0", "point_template: copy keeps the template origin");
      Check(copy && Near(std::stof(copy->Key("angles")), 0.f), "point_template: copy keeps the template angles");
      w.Input(copy->Name(), "Trigger", Variant::Void(), kNoEntity, templateId);
      w.Update(0.0);
      Check(SinkOf(w, sinkCopy) && SinkOf(w, sinkCopy)->hits == 1,
            "point_template: cloned output reconnects to the cloned target");
    }
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0.0);
    RegisterVelocitySink(w);
    const int source = w.Spawn("velocity_sink", KV{{"targetname", "payload"}, {"origin", "2 0 0"}});
    const int payloadTemplate = w.Spawn("point_template", KV{{"targetname", "payload_template"},
                                                        {"origin", "0 0 0"},
                                                        {"angles", "0 0 0"},
                                                        {"Template01", "payload"}});
    const int maker = w.Spawn("env_entity_maker", KV{{"targetname", "rotating_maker"},
                                                       {"EntityTemplate", "payload_template"},
                                                       {"origin", "100 100 0"},
                                                       {"angles", "0 90 0"}});
    w.PostSpawnAll();
    w.ActivateAll();
    const size_t beforeSpawn = w.Count();
    w.Input("rotating_maker", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    Check(w.Count() == beforeSpawn + 1, "point_template: transformed instance is created");
    const Entity* copy = w.Get((int)beforeSpawn);
    Check(copy && copy->Key("origin") == "100 102 0",
          "point_template: maker rotation transforms the template-local offset");
    (void)source;
    (void)payloadTemplate;
    (void)maker;
  }

  // ---- env_entity_maker: spawn, output, wait-for-destruction and post-spawn velocity
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    RegisterVelocitySink(w);
    w.SetNow(0.0);
    const int source = w.Spawn("velocity_sink", KV{{"targetname", "shot"}, {"origin", "0 0 0"}});
    const int templateId = w.Spawn("point_template", KV{{"targetname", "shot_template"},
                                                        {"Template01", "shot"}});
    const int maker = w.Spawn("env_entity_maker", KV{{"targetname", "maker"},
                                                       {"EntityTemplate", "shot_template"},
                                                       {"origin", "5 6 7"},
                                                       {"angles", "0 0 0"},
                                                       {"PostSpawnDirection", "0 0 1"},
                                                       {"PostSpawnDirectionVariance", "0"},
                                                       {"PostSpawnSpeed", "120"},
                                                       {"OnEntitySpawned", "sink,Hit,spawned"}});
    const int sink = w.Spawn("sink", KV{{"targetname", "sink"}});
    const int anchor = w.Spawn("sink", KV{{"targetname", "anchor"}, {"origin", "20 30 40"}});
    w.PostSpawnAll();
    w.ActivateAll();
    const size_t beforeSpawn = w.Count();
    w.Input("maker", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    w.Update(0.0);
    const int copyId = (int)beforeSpawn;
    Check(w.Count() == beforeSpawn + 1, "env_entity_maker: ForceSpawn creates the template instance");
    Check(SinkOf(w, sink)->lastValue == "spawned", "env_entity_maker: OnEntitySpawned fires");
    if (w.Count() == beforeSpawn + 1) {
      const Entity* copy = w.Get(copyId);
      Check(copy && copy->Key("origin") == "5 6 7", "env_entity_maker: instance uses maker origin");
      Check(VelocitySinkOf(w, copyId) && VelocitySinkOf(w, copyId)->velocityCalls == 1 &&
                Near(VelocitySinkOf(w, copyId)->velocity.Length(), 120.f),
            "env_entity_maker: post-spawn velocity reaches the spawned entity");
    }
    const size_t beforeAtOrigin = w.Count();
    w.Input("maker", "ForceSpawnAtEntityOrigin", Variant::String("anchor"), kNoEntity, kNoEntity);
    Check(w.Count() == beforeAtOrigin + 1 && w.Get((int)beforeAtOrigin)->Key("origin") == "20 30 40",
          "env_entity_maker: ForceSpawnAtEntityOrigin uses the named entity pose");
    (void)source;
    (void)templateId;
    (void)maker;
    (void)anchor;
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0.0);
    w.Spawn("sink", KV{{"targetname", "payload"}});
    w.Spawn("point_template", KV{{"targetname", "tpl"}, {"Template01", "payload"}});
    w.Spawn("env_entity_maker", KV{{"targetname", "maker"},
                                      {"EntityTemplate", "tpl"},
                                      {"spawnflags", "2"}});
    w.PostSpawnAll();
    w.ActivateAll();
    const size_t beforeSpawn = w.Count();
    w.Input("maker", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    w.Input("maker", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    Check(w.Count() == beforeSpawn + 2, "env_entity_maker: ForceSpawn is not blocked without a space check");
  }
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    w.SetNow(0.0);
    w.Spawn("sink", KV{{"targetname", "payload"}});
    w.Spawn("point_template", KV{{"targetname", "tpl"}, {"Template01", "payload"}});
    w.Spawn("env_entity_maker", KV{{"targetname", "maker"},
                                      {"EntityTemplate", "tpl"},
                                      {"spawnflags", "10"}});
    w.PostSpawnAll();
    w.ActivateAll();
    const size_t beforeSpawn = w.Count();
    w.Input("maker", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    w.Input("maker", "ForceSpawn", Variant::Void(), kNoEntity, kNoEntity);
    Check(w.Count() == beforeSpawn + 1,
          "env_entity_maker: wait-for-destruction blocks a second live instance");
  }

  // ---- unhandled inputs are logged, not fatal
  {
    EntityWorld w;
    RegisterSink(w);
    w.SetNow(0);
    std::string last;
    w.SetLog([&](const std::string& line) { last = line; });
    w.Spawn("sink", KV{{"targetname", "s"}});
    w.ActivateAll();
    w.Input("s", "Explode", Variant::Void(), kNoEntity, kNoEntity);
    Check(last.find("unhandled input") != std::string::npos, "log: an input the class does not take is logged");
    w.Input("nobody", "Hit", Variant::Void(), kNoEntity, kNoEntity);
    Check(last.find("target entity not found") != std::string::npos, "log: a missing target is logged");
  }

  // ---- game_text: Display hands the keyfields to the HUD host
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    GameTextParams got;
    int displays = 0;
    w.SetGameTextHost([&](const GameTextParams& p) { got = p; displays++; });
    w.SetNow(0);
    w.Spawn("game_text", KV{{"targetname", "title"},
                            {"message", "Hello\nWorld"},
                            {"channel", "2"},
                            {"x", "0.25"},
                            {"y", "0.75"},
                            {"effect", "1"},
                            {"fadein", "0.3"},
                            {"fadeout", "0.4"},
                            {"holdtime", "5"},
                            {"fxtime", "0.6"},
                            {"color", "10 20 30 40"},
                            {"color2", "1 2 3 4"}});
    w.ActivateAll();
    w.Input("title", "Display", Variant::Void(), kNoEntity, kNoEntity);
    Check(displays == 1 && got.message == "Hello\nWorld", "game_text: Display uses the message key");
    Check(got.channel == 2 && Near(got.x, 0.25f) && Near(got.y, 0.75f),
          "game_text: channel and x/y are read");
    Check(got.effect == 1 && Near(got.fadein, 0.3f) && Near(got.fadeout, 0.4f) &&
              Near(got.holdtime, 5.f) && Near(got.fxtime, 0.6f),
          "game_text: effect and the fade timing are read");
    Check(got.r1 == 10 && got.g1 == 20 && got.b1 == 30 && got.a1 == 40 &&
              got.r2 == 1 && got.g2 == 2 && got.b2 == 3 && got.a2 == 4,
          "game_text: color and color2 are read");
  }

  // ---- env_fade: Fade passes the colour, timing and spawnflags, and fires OnBeginFade
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    RegisterSink(w);
    ScreenFadeParams got;
    int fades = 0;
    w.SetScreenFadeHost([&](const ScreenFadeParams& p) { got = p; fades++; });
    w.SetNow(0);
    w.Spawn("env_fade", KV{{"targetname", "fade"},
                           {"duration", "1.5"},
                           {"holdtime", "0.25"},
                           {"rendercolor", "10 20 30"},
                           {"renderamt", "128"},
                           {"spawnflags", "1"},
                           {"OnBeginFade", "s,Hit"}});
    const int sink = w.Spawn("sink", KV{{"targetname", "s"}});
    w.PostSpawnAll();
    w.ActivateAll();
    w.Input("fade", "Fade", Variant::Void(), kNoEntity, kNoEntity);
    Check(fades == 1, "env_fade: Fade reaches the screen host");
    Check(Near(got.duration, 1.5f) && Near(got.holdtime, 0.25f) && got.r == 10 && got.g == 20 &&
              got.b == 30 && got.a == 128,
          "env_fade: duration, holdtime and rendercolor are read");
    Check(got.fadeIn && !got.modulate && !got.onlyOne && !got.stayOut,
          "env_fade: spawnflags select SF_FADE_IN");
    w.Update(0.0);
    Check(SinkOf(w, sink)->hits == 1, "env_fade: OnBeginFade fires");
  }

  // ---- logic_choreographed_scene Start input reaches the scene host
  {
    EntityWorld w;
    RegisterLogicEntities(w);
    std::string requested;
    w.SetSceneHost([&](int, const std::string& file) { requested = file; });
    w.SetNow(0);
    w.Spawn("logic_choreographed_scene", KV{{"targetname", "cine"}, {"SceneFile", "intro_scene"}});
    w.ActivateAll();
    w.Input("cine", "Start", Variant::Void(), kNoEntity, kNoEntity);
    Check(requested == "intro_scene", "logic_choreographed_scene: Start asks for SceneFile");
    requested.clear();
    w.Input("cine", "StartQueued", Variant::String("other_scene"), kNoEntity, kNoEntity);
    Check(requested == "other_scene", "logic_choreographed_scene: input value overrides SceneFile");
  }

  std::printf("%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
