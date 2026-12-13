// xsource: entity inputs and outputs and the event queue (the Source I/O).
// Behaviour checked against the Source SDK 2013 game/server sources (cbase.cpp:
// CEventAction, CBaseEntityOutput::FireOutput, CEventQueue; baseentity.cpp:
// FireNamedOutput; entitylist.cpp and baseentity.cpp: target names; logicrelay.cpp,
// logicauto.cpp, logicentities.cpp (CTimerEntity, CMathCounter, CMathRemap,
// CLogicCompare, CLogicCase, CLogicBranch, CLogicBranchList, CEnvGlobal,
// CLogicCollisionPair), filters.cpp (CBaseFilter and the filters), triggers.cpp
// (CTriggerMultiple, CTriggerOnce, CBaseTrigger::PassesTriggerFilters),
// globalstate.h (the global state table)). The code is ours.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsource/datamap.hpp"
#include "xsource/math.hpp"

namespace xs::io {

// EVENT_FIRE_ALWAYS: an output action that never runs out
inline constexpr int kFireAlways = -1;
// no entity (an activator or caller that is not there)
inline constexpr int kNoEntity = -1;
// the time an entity never thinks again
inline constexpr double kNever = 1e300;

// the value an input or an output carries (Source's variant_t, the types the
// logic entities use)
struct Variant {
  enum class Type { Void, Int, Float, String };
  Type type = Type::Void;
  int i = 0;
  float f = 0.f;
  std::string s;

  static Variant Void() { return {}; }
  static Variant Int(int v) { return {Type::Int, v, (float)v, {}}; }
  static Variant Float(float v) { return {Type::Float, (int)v, v, {}}; }
  static Variant String(std::string v) { return {Type::String, 0, 0.f, std::move(v)}; }
  // numbers read like atof/atoi (a string holds its digits; a void is 0)
  float AsFloat() const;
  int AsInt() const;
  // a boolean input (variant_t::Bool after Convert(FIELD_BOOLEAN)): a number is
  // non-zero, a string is "true"/"1"/a non-zero number
  bool AsBool() const;
  // variant_t::ToString: a float in %g, an int in %i, a bool "true"/"false"
  std::string AsString() const;
};

// one "target,input,param,delay,times" action of an output (CEventAction)
struct OutputAction {
  std::string target;   // a name, a class name or a "!" name
  std::string input;    // the input to fire ("Use" when the text leaves it out)
  std::string param;    // the parameter; used when hasParam, else the output's value goes
  bool hasParam = false;
  float delay = 0.f;    // seconds after the output fires
  int timesToFire = kFireAlways;  // count down to 0, then the action is dropped
  int id = 0;           // stamp of this action (the queued event remembers it)

  // the fields are separated by a comma, or by ESC (0x1b) when the text has one
  // (so a parameter can hold commas). Fields are not trimmed (as in Source).
  static OutputAction Parse(std::string_view text, int id);
};

// the actions of one output. Source adds a new action at the head of the list,
// so the actions run in the reverse order of their lines in the map.
class OutputList {
 public:
  // ParseEventAction: a new action at the head
  void Parse(std::string_view text, int id);
  void AddFront(OutputAction action) { actions_.insert(actions_.begin(), std::move(action)); }
  // the actions in firing order (head first)
  std::vector<OutputAction>& Actions() { return actions_; }
  const std::vector<OutputAction>& Actions() const { return actions_; }
  // GetMaxDelay: the longest delay of the actions (0 when empty)
  float MaxDelay() const;
  bool Empty() const { return actions_.empty(); }

 private:
  std::vector<OutputAction> actions_;
};

// one input waiting in the queue
struct PendingEvent {
  double fireTime = 0.0;
  std::string target;        // a name, a class name or a "!" name ("" when targetEntity is set)
  int targetEntity = kNoEntity;
  std::string input;
  Variant value;
  int activator = kNoEntity;
  int caller = kNoEntity;
  int outputId = 0;
};

// the input queue (CEventQueue): sorted by fire time; an event with the same
// time as another waits behind it (first in, first out)
class EventQueue {
 public:
  void Add(PendingEvent event);
  // the events due at or before now, in order; they leave the queue
  std::vector<PendingEvent> TakeDue(double now);
  // drop the events this entity caused (CancelEvents(caller))
  void CancelByCaller(int caller);
  // drop the events aimed at an entity's input (CancelEventOn)
  void CancelOn(int target, const std::string& input);
  bool HasPending(int target, const std::string& input) const;
  size_t Size() const { return events_.size(); }
  void Clear() { events_.clear(); }

 private:
  std::deque<PendingEvent> events_;
};

class EntityWorld;

// the game's global state (CGlobalState in the engine): a named flag with
// ON/OFF/DEAD and a counter. env_global reads and writes it; the game keeps the
// table across a level change (Source saves it in the save file).
enum class GlobalState { Off, On, Dead };

class GlobalStateTable {
 public:
  bool InTable(const std::string& name) const { return entries_.count(name) != 0; }
  GlobalState State(const std::string& name) const;
  void Add(const std::string& name, GlobalState state);
  void SetState(const std::string& name, GlobalState state);
  int Counter(const std::string& name) const;
  void SetCounter(const std::string& name, int value);
  void AddToCounter(const std::string& name, int value);
  size_t Size() const { return entries_.size(); }
  void Clear() { entries_.clear(); }

 private:
  struct Entry {
    GlobalState state = GlobalState::Off;
    int counter = 0;
  };
  std::map<std::string, Entry> entries_;
};

// an entity of the map. The names and keys come from the map text; the class
// decides which inputs it accepts and which outputs it fires.
class Entity {
 public:
  Entity(EntityWorld& world, int id, std::string className);
  virtual ~Entity() = default;
  Entity(const Entity&) = delete;
  Entity& operator=(const Entity&) = delete;

  int Id() const { return id_; }
  const std::string& ClassName() const { return className_; }
  // the targetname key ("" when the entity has none)
  const std::string& Name() const { return name_; }
  bool Removed() const { return removed_; }
  // a template entity (point_template's TemplateNN): Source never spawns it and
  // removes it after the template data is taken. The game marks the names before
  // spawning them, so a class's Spawn (and its physics prop) never runs.
  bool IsTemplateEntity() const { return templateEntity_; }

  // the map's keys of this entity as they came from the map (classname left out),
  // in map order: point_template stores them and spawns copies
  const std::vector<std::pair<std::string, std::string>>& RawKeys() const { return rawKeys_; }

  // keys: the map's key values (outputs are kept apart, see SetOutput)
  void SetKey(const std::string& key, const std::string& value);
  // whether a key of the map is an output of this class. Source finds the outputs
  // in the class's datadesc: most are "On" + a capital letter, a few classes name
  // theirs otherwise (math_counter's OutValue, env_global's Counter)
  virtual bool IsOutputKey(const std::string& key) const;
  std::string Key(const std::string& key, const std::string& def = std::string()) const;
  float KeyFloat(const std::string& key, float def = 0.f) const;
  int KeyInt(const std::string& key, int def = 0) const;
  bool HasKey(const std::string& key) const { return keys_.count(key) != 0; }
  // the spawnflags bits (0 when the map leaves them out)
  int SpawnFlags() const { return KeyInt("spawnflags", 0); }
  bool HasSpawnFlag(int bit) const { return (SpawnFlags() & bit) != 0; }

  // an output by name; made on first use
  OutputList& Output(const std::string& name) { return outputs_[name]; }
  const OutputList* FindOutput(const std::string& name) const;
  // FireNamedOutput/FireOutput: the actions of the output go to the queue, each
  // with its delay plus extraDelay. A caller and activator may be kNoEntity.
  void FireOutput(const std::string& name, const Variant& value, int activator, int caller, float extraDelay = 0.f);

  // AcceptInput: the class handles the input and returns true; false when the class
  // has no such input (the caller logs it as unhandled)
  virtual bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value,
                           int outputId);

  // CBaseFilter::PassesFilter / PassesDamageFilter: every entity except a filter
  // (%filter_*%) passes; the filters test caller and entity
  virtual bool PassesFilter(int caller, int entity) const;
  virtual bool PassesDamageFilter(int damageType) const;

  // Spawn: the keys are set; read the keyfields here (Source's Spawn)
  virtual void Spawn() {}
  // Activate: once all entities of the map exist (the next step after spawning)
  virtual void Activate(double now) { (void)now; }
  // Think: when the entity's think time has come (SetNextThink)
  virtual void Think(double now) { (void)now; }
  // Push: a velocity an entity maker gives a freshly spawned entity (Source's
  // AddVelocity/SetAbsVelocity); the game's physics props move, others ignore it
  virtual void ApplyVelocity(const Vec3& velocity) { (void)velocity; }
  // TouchCheck: once per update, for the entities that need to look at the player
  virtual void TouchCheck(double now) { (void)now; }
  // Tick: once per update before the thinks (the movers' arrival, MOVETYPE_PUSH)
  virtual void Tick(double now) { (void)now; }

  double NextThink() const { return nextThink_; }
  void SetNextThink(double t) { nextThink_ = t; }

 // user data (opaque pointer): the game can store a prop index + 1 or similar
  void SetUserData(void* p) { userData_ = p; }
  void* UserData() const { return userData_; }
  // PostSpawn: runs after all entities are spawned (point_template uses it to
  // build its template data); the default does nothing
  virtual void PostSpawn() {}

  // Datamap save/restore: base entity fields plus the map keys (and therefore
  // its outputs, which SetKey rebuilds). Derived classes may append fields.
  virtual void SaveFields(xs::datamap::FieldBlock& out) const;
  virtual bool RestoreFields(const xs::datamap::FieldBlock& in);
  static std::vector<std::pair<std::string, std::string>> DecodeKeys(
      const xs::datamap::FieldBlock& in);

 protected:
  // handle a removal: the entity stops thinking and receives nothing (UTIL_Remove)
  void MarkRemoved();
  EntityWorld& world_;

 private:
  friend class EntityWorld;
  int id_;
  std::string className_;
  std::string name_;
  std::map<std::string, std::string> keys_;
  std::map<std::string, OutputList> outputs_;
  std::vector<std::pair<std::string, std::string>> rawKeys_;
  double nextThink_ = kNever;
  bool removed_ = false;
  bool templateEntity_ = false;
  void* userData_ = nullptr;
};

// one entity's datamap block for the save container
struct EntitySaveRecord {
  std::string classname;
  xs::datamap::FieldBlock fields;
};

// how the map was entered (logic_auto's OnNewGame, OnLoadGame, OnMapTransition, OnBackgroundMap)
enum class MapLoad { NewGame, LoadGame, Transition, Background };

// game_text's hudtextparms_t: the message and the channel's position, colours
// and fade timing. Source gives the text a x/y fraction of the screen (-1
// centres it) and fades it in, holds it, fades it out.
struct GameTextParams {
  std::string message;
  int channel = 0;
  float x = -1.f;
  float y = -1.f;
  int effect = 0;
  float fadein = 0.5f;
  float fadeout = 0.5f;
  float holdtime = 1.2f;
  float fxtime = 0.25f;
  unsigned char r1 = 255, g1 = 255, b1 = 255, a1 = 255;
  unsigned char r2 = 255, g2 = 255, b2 = 255, a2 = 255;
};

// env_fade's UTIL_ScreenFade arguments. FFADE_OUT (the default) fades from
// clear to the colour; FFADE_IN starts at the colour and fades to clear.
struct ScreenFadeParams {
  float duration = 2.f;
  float holdtime = 0.f;
  unsigned char r = 0, g = 0, b = 0, a = 255;
  bool fadeIn = false;
  bool modulate = false;
  bool onlyOne = false;
  bool stayOut = false;
};

class EntityWorld {
 public:
  using Factory = std::function<std::unique_ptr<Entity>(EntityWorld&, int id, const std::string& className)>;

  EntityWorld();
  // a class the map may use (logic entities register here; other classes are
  // plain entities that take no input)
  void Register(const std::string& className, Factory factory);
  bool HasClass(const std::string& className) const;

  // spawn one entity of a map block. Outputs are the keys that start with "On" and a capital
  // letter (OnTrigger, OnStartTouch...). Returns the entity id.
  int Spawn(const std::string& className, const std::vector<std::pair<std::string, std::string>>& keys);
  // the reserved entity of the player, found by "!player" and "!activator" (set by the game)
  int SpawnPlayer();
  // the names of the entities a point_template will turn into templates: they
  // are created (so the template can read their keys) but never spawned or
  // activated, and point_template removes them after taking the data. The game
  // calls this before the Spawn loop, as Source's map parser does.
  void SetTemplateEntityNames(std::set<std::string> names);
  bool IsTemplateEntityName(const std::string& name) const;
  // after every entity is spawned: each entity's PostSpawn runs (point_template
  // builds its templates and removes the template entities), then Activate each
  // in id order
  void PostSpawnAll();
  void ActivateAll();
  // Activate one entity already in the world (a template instance spawned later)
  void ActivateEntity(int id);

  Entity* Get(int id);
  const Entity* Get(int id) const;
  // every entity the map spawned (plain or with logic), in spawn order
  size_t Count() const { return entities_.size(); }
  void Remove(int id);
  // datamap save/restore for the whole world (the container adapter maps this
  // to ETABLE + entity data blocks)
  void SaveEntities(std::vector<EntitySaveRecord>& out) const;
  void RestoreEntities(const std::vector<EntitySaveRecord>& in);
  // remove every entity and pending input, but keep the class registry and
  // callbacks (a save restore rebuilds the world from its records)
  void ClearEntities();

  // the targets of an input name: "!activator", "!caller", "!player" (by the
  // activator/caller ids), an exact name (case-insensitive), a name with a trailing "*"
  // (a prefix), else every entity of that class name. Removed entities never match.
  std::vector<int> FindTargets(const std::string& target, int activator, int caller) const;
  // the first live entity whose targetname is exactly this name (Source's
  // FindEntityByName; a filter is looked up by its name)
  int FindByName(const std::string& name) const;
  // every entity whose targetname is exactly this name (Source's
  // FindEntityByName(NULL, name) loop): a point_template's templates
  std::vector<int> FindAllByName(const std::string& name) const;

  // a filter entity by name (CBaseTrigger's filtername, CBaseFilter::TestActivator):
  // a missing filter passes. `caller` is the entity that filters (the trigger), `entity`
  // the one being tested.
  bool PassesFilter(const std::string& filterName, int caller, int entity) const;
  bool PassesDamageFilter(const std::string& filterName, int damageType) const;

  // the game's answers for the filters: an entity's physics mass and its team
  void SetEntityMass(std::function<float(int)> mass) { entityMass_ = std::move(mass); }
  float EntityMass(int entity) const { return entityMass_ ? entityMass_(entity) : 0.f; }
  void SetEntityTeam(std::function<int(int)> team) { entityTeam_ = std::move(team); }
  int EntityTeam(int entity) const { return entityTeam_ ? entityTeam_(entity) : 0; }
  // logic_choreographed_scene: the game's scene player handles Start(scene name)
  void SetSceneHost(std::function<void(int, const std::string&)> fn) { sceneHost_ = std::move(fn); }
  void StartScene(int entity, const std::string& file) const {
    if (sceneHost_) sceneHost_(entity, file);
  }

  // game_text / env_fade: the host draws the message and the screen fade
  void SetGameTextHost(std::function<void(const GameTextParams&)> fn) { gameTextHost_ = std::move(fn); }
  void ShowGameText(const GameTextParams& p) const {
    if (gameTextHost_) gameTextHost_(p);
  }
  void SetScreenFadeHost(std::function<void(const ScreenFadeParams&)> fn) { screenFadeHost_ = std::move(fn); }
  void StartScreenFade(const ScreenFadeParams& p) const {
    if (screenFadeHost_) screenFadeHost_(p);
  }

  // logic_collision_pair: let the game enable/disable the collisions of two physics
  // objects named by the entity
  void SetCollisionPairHost(std::function<void(const std::string&, const std::string&, bool)> fn) {
    collisionPair_ = std::move(fn);
  }
  void SetCollisionPair(const std::string& a, const std::string& b, bool enable) const {
    if (collisionPair_) collisionPair_(a, b, enable);
  }

  // the game's global state (env_global); the world keeps its own when the game
  // sets none
  void SetGlobals(GlobalStateTable* globals) { globals_ = globals; }
  GlobalStateTable& Globals() { return globals_ ? *globals_ : ownGlobals_; }
  const GlobalStateTable& Globals() const { return globals_ ? *globals_ : ownGlobals_; }

  // Route: an input for a target (by name or the entity id). Unhandled inputs go to the log.
  void Input(const std::string& target, const std::string& input, const Variant& value, int activator, int caller,
             int outputId = 0);
  void InputTo(int targetEntity, const std::string& input, const Variant& value, int activator, int caller,
               int outputId = 0);

  // queue an input for later (AddEvent); the delay counts from now
  void QueueInput(const std::string& target, const std::string& input, const Variant& value, float delay,
                  int activator, int caller, int outputId = 0);
  void QueueInputTo(int targetEntity, const std::string& input, const Variant& value, float delay, int activator,
                    int caller, int outputId = 0);
  EventQueue& Queue() { return queue_; }

  // the new action stamp of an output (CEventAction::s_iNextIDStamp)
  int NewActionId() { return ++nextActionId_; }

  // Update: the game time advances to now. Order: Activate is done before this; then the
  // entities' touch checks, their due thinks, and the queued inputs that are due.
  void Update(double now);
  double Now() const { return now_; }
  // the time of the map's start: call it before Spawn (timers read the time when they spawn)
  void SetNow(double now) { now_ = now; }

  // the load of this map: logic_auto reads it
  void SetMapLoad(MapLoad load) { load_ = load; }
  MapLoad GetMapLoad() const { return load_; }

  // the game's answers: does the player touch a brush model (a trigger volume)?
  // The model is the index of the "*N" model key of the trigger.
  void SetPlayerTouch(std::function<bool(int model)> touches) { playerTouch_ = std::move(touches); }
  bool PlayerTouches(int model) const { return playerTouch_ ? playerTouch_(model) : false; }
  void SetPlayer(int id) { playerId_ = id; }
  int PlayerId() const { return playerId_; }

  // the log of unhandled inputs and fired outputs (console or test)
  void SetLog(std::function<void(const std::string&)> log) { log_ = std::move(log); }
  void Log(const std::string& line) const {
    if (log_) log_(line);
  }
  void SetLogOutputs(bool on) { logOutputs_ = on; }
  bool LogOutputs() const { return logOutputs_; }

  // a random number in [lo, hi] (the timers' random refire); the seed is fixed for tests
  float RandomFloat(float lo, float hi);
  int RandomInt(int lo, int hi);
  void SeedRandom(uint32_t seed) { rng_.seed(seed); }

  // the unique number of a template instance (Templates_StartUniqueInstance);
  // point_template puts it into the "&NNNN" of the fixed-up names
  int NextTemplateInstance() { return ++templateInstance_; }

  // callbacks used by the game bridge when map entities create or push bodies
  void SetSpawnCallback(std::function<void(int id)> cb) { onSpawn_ = std::move(cb); }
  void SetApplyVelocityCallback(std::function<void(int id, const void* bodyId, const Vec3& v)> cb) {
    onApplyVelocity_ = std::move(cb);
  }
  void NotifyApplyVelocity(int id, const void* bodyId, const Vec3& v) {
    if (onApplyVelocity_) onApplyVelocity_(id, bodyId, v);
  }

 private:
  friend class Entity;
  void Dispatch(const PendingEvent& e);

  std::vector<std::unique_ptr<Entity>> entities_;
  std::map<std::string, Factory> factories_;
  EventQueue queue_;
  double now_ = 0.0;
  MapLoad load_ = MapLoad::NewGame;
  int nextActionId_ = 0;
  int playerId_ = kNoEntity;
  std::function<bool(int)> playerTouch_;
  std::function<float(int)> entityMass_;
  std::function<int(int)> entityTeam_;
  std::function<void(const std::string&, const std::string&, bool)> collisionPair_;
  std::function<void(int, const std::string&)> sceneHost_;
  std::function<void(const GameTextParams&)> gameTextHost_;
  std::function<void(const ScreenFadeParams&)> screenFadeHost_;
  GlobalStateTable ownGlobals_;
  GlobalStateTable* globals_ = nullptr;
  std::function<void(const std::string&)> log_;
  bool logOutputs_ = false;
  std::set<std::string> templateNames_;
  int templateInstance_ = 0;
  std::mt19937 rng_{0x58534945u};
  // called when a new entity is spawned (after Spawn, before Activate)
  std::function<void(int id)> onSpawn_;
  // called when ApplyVelocity is invoked on a newly spawned entity
  std::function<void(int id, const void* bodyId, const Vec3& v)> onApplyVelocity_;

};

// registers logic classes used by map I/O. Other classes remain plain entities.
void RegisterLogicEntities(EntityWorld& world);

}  // namespace xs::io
