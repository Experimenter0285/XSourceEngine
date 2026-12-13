// xsource: entity inputs, outputs and the event queue (see xsource/entity_io.hpp).
// The rules follow the Source SDK 2013 game/server sources as checked there;
// the code is ours. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/entity_io.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

namespace xs::io {
namespace {

bool EqualsNoCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++)
    if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
  return true;
}

// an input's name, as the class compares it (Source compares them without case)
bool Is(const std::string& input, const char* name) { return EqualsNoCase(input, name); }

std::string ToLower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// NamesMatch: the query is the name, or a prefix when it ends with '*' (the only
// wildcard Source supports); an unnamed entity matches only "*"
bool NameMatches(std::string_view query, const std::string& name) {
  if (name.empty()) return query == "*";
  if (!query.empty() && query.back() == '*') {
    const std::string_view prefix = query.substr(0, query.size() - 1);
    if (prefix.size() > name.size()) return false;
    return EqualsNoCase(prefix, std::string_view(name).substr(0, prefix.size()));
  }
  return EqualsNoCase(query, name);
}

// the fields of an output's text, split at the delimiter; empty fields are kept
// (Source's nexttoken stops at each delimiter, it does not trim)
std::vector<std::string> SplitFields(std::string_view text, char delim, size_t maxFields) {
  std::vector<std::string> out;
  size_t start = 0;
  while (out.size() < maxFields) {
    const size_t p = text.find(delim, start);
    if (p == std::string_view::npos) {
      out.emplace_back(text.substr(start));
      break;
    }
    out.emplace_back(text.substr(start, p - start));
    start = p + 1;
  }
  return out;
}

// the "*N" model of a brush entity ("*12" is brush model 12), 0 when there is none
int BrushModelIndex(const std::string& model) {
  if (model.size() < 2 || model[0] != '*') return 0;
  return std::atoi(model.c_str() + 1);
}

// a rigid transform (Source's VMatrix): a 3x3 rotation and a translation
struct Transform {
  float m[3][3] = {{1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}};
  Vec3 t;
};

// AngleMatrix (the same layout brush_entities.cpp uses: the columns are the
// forward, left and up vectors)
Transform MakeTransform(const Vec3& origin, const Vec3& angles) {
  constexpr float kDegToRad = 3.14159265358979f / 180.f;
  const float sp = std::sin(angles.x * kDegToRad), cp = std::cos(angles.x * kDegToRad);
  const float sy = std::sin(angles.y * kDegToRad), cy = std::cos(angles.y * kDegToRad);
  const float sr = std::sin(angles.z * kDegToRad), cr = std::cos(angles.z * kDegToRad);
  Transform r;
  r.m[0][0] = cp * cy;
  r.m[1][0] = cp * sy;
  r.m[2][0] = -sp;
  r.m[0][1] = sr * sp * cy + cr * -sy;
  r.m[1][1] = sr * sp * sy + cr * cy;
  r.m[2][1] = sr * cp;
  r.m[0][2] = cr * sp * cy + -sr * -sy;
  r.m[1][2] = cr * sp * sy + -sr * cy;
  r.m[2][2] = cr * cp;
  r.t = origin;
  return r;
}

Transform Multiply(const Transform& a, const Transform& b) {
  Transform r;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      float s = 0.f;
      for (int k = 0; k < 3; k++) s += a.m[i][k] * b.m[k][j];
      r.m[i][j] = s;
    }
  r.t = Vec3(a.m[0][0] * b.t.x + a.m[0][1] * b.t.y + a.m[0][2] * b.t.z + a.t.x,
             a.m[1][0] * b.t.x + a.m[1][1] * b.t.y + a.m[1][2] * b.t.z + a.t.y,
             a.m[2][0] * b.t.x + a.m[2][1] * b.t.y + a.m[2][2] * b.t.z + a.t.z);
  return r;
}

// the inverse of a rigid transform: R^T and -R^T t
Transform Inverse(const Transform& a) {
  Transform r;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) r.m[i][j] = a.m[j][i];
  r.t = Vec3(-(r.m[0][0] * a.t.x + r.m[0][1] * a.t.y + r.m[0][2] * a.t.z),
             -(r.m[1][0] * a.t.x + r.m[1][1] * a.t.y + r.m[1][2] * a.t.z),
             -(r.m[2][0] * a.t.x + r.m[2][1] * a.t.y + r.m[2][2] * a.t.z));
  return r;
}

// MatrixToAngles for the AngleMatrix layout (pitch, yaw, roll in degrees)
Vec3 TransformAngles(const Transform& t) {
  constexpr float kRadToDeg = 180.f / 3.14159265358979f;
  Vec3 a;
  const float sp = std::max(-1.f, std::min(1.f, -t.m[2][0]));
  a.x = std::asin(sp) * kRadToDeg;
  a.y = std::atan2(t.m[1][0], t.m[0][0]) * kRadToDeg;
  a.z = std::atan2(t.m[2][1], t.m[2][2]) * kRadToDeg;
  return a;
}

Vec3 ParseVecKey(const std::string& s, const Vec3& def = Vec3()) {
  Vec3 v = def;
  if (!s.empty() && std::sscanf(s.c_str(), "%f %f %f", &v.x, &v.y, &v.z) != 3) return def;
  return v;
}

std::string FormatVec(const Vec3& v) {
  char b[96];
  std::snprintf(b, sizeof b, "%g %g %g", (double)v.x, (double)v.y, (double)v.z);
  return b;
}

// game_text's "color"/"color2" and env_fade's "rendercolor": up to four bytes,
// the missing ones keep the class default (UTIL_StringToIntArray leaves them)
struct ColorBytes {
  unsigned char r = 255, g = 255, b = 255, a = 255;
};

ColorBytes ParseColorKey(const std::string& s, ColorBytes def) {
  int v[4] = {def.r, def.g, def.b, def.a};
  const int n = std::sscanf(s.c_str(), "%d %d %d %d", &v[0], &v[1], &v[2], &v[3]);
  if (n >= 1) def.r = (unsigned char)std::clamp(v[0], 0, 255);
  if (n >= 2) def.g = (unsigned char)std::clamp(v[1], 0, 255);
  if (n >= 3) def.b = (unsigned char)std::clamp(v[2], 0, 255);
  if (n >= 4) def.a = (unsigned char)std::clamp(v[3], 0, 255);
  return def;
}

}  // namespace

// logic_auto, logic_relay, logic_timer and the triggers: the spawnflags and
// constants their SDK sources use
constexpr int kAutoFireOnce = 0x01;           // SF_AUTO_FIREONCE
constexpr int kRelayRemoveOnFire = 0x01;      // SF_REMOVE_ON_FIRE
constexpr int kRelayAllowFastRetrigger = 0x02;  // SF_ALLOW_FAST_RETRIGGER
constexpr int kTimerUpDown = 0x01;            // SF_TIMER_UPDOWN
constexpr float kTimerMinInterval = 0.01f;    // LOGIC_TIMER_MIN_INTERVAL
constexpr int kTriggerAllowClients = 0x01;    // SF_TRIGGER_ALLOW_CLIENTS
constexpr int kTriggerAllowAll = 0x40;        // SF_TRIGGER_ALLOW_ALL
constexpr float kAutoThinkDelay = 0.2f;       // logic_auto runs 0.2 s after the map's start
constexpr float kRelaySpawnDelay = 0.01f;     // logic_relay's OnSpawn
constexpr double kTriggerRemoveDelay = 0.1;   // a spent trigger goes 0.1 s after its last fire
constexpr float kTriggerDefaultWait = 0.2f;   // trigger_multiple: wait 0 becomes 0.2 s
constexpr int kEnvGlobalSet = 0x01;           // SF_GLOBAL_SET (env_global)
constexpr int kMathRemapIgnoreOutOfRange = 0x01;  // SF_MATH_REMAP_IGNORE_OUT_OF_RANGE
constexpr int kMathRemapClampOutput = 0x02;       // SF_MATH_REMAP_CLAMP_OUTPUT_TO_RANGE
constexpr int kMaxFilters = 5;                // MAX_FILTERS (filter_multi)
constexpr int kMaxCases = 16;                 // MAX_LOGIC_CASES
constexpr int kMaxBranchNames = 16;           // MAX_LOGIC_BRANCH_NAMES

float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// "OnCase07" from a case index (0-based)
std::string CaseOutputName(int i) {
  char b[32];
  std::snprintf(b, sizeof(b), "OnCase%02i", i + 1);
  return b;
}

// "Case07" / "Branch07" from a case index (0-based)
std::string NumberedKey(const char* prefix, int i) {
  char b[32];
  std::snprintf(b, sizeof(b), "%s%02i", prefix, i + 1);
  return b;
}

// ------------------------------------------------------------------ Variant --

float Variant::AsFloat() const {
  switch (type) {
    case Type::Float: return f;
    case Type::Int: return (float)i;
    case Type::String: return (float)std::atof(s.c_str());
    case Type::Void: break;
  }
  return 0.f;
}

int Variant::AsInt() const {
  switch (type) {
    case Type::Float: return (int)f;
    case Type::Int: return i;
    case Type::String: return std::atoi(s.c_str());
    case Type::Void: break;
  }
  return 0;
}

// variant_t::Convert(FIELD_BOOLEAN): a number is non-zero; a string goes through
// atoi (Source's conversion of a parameter override)
bool Variant::AsBool() const {
  switch (type) {
    case Type::Float: return f != 0.f;
    case Type::Int: return i != 0;
    case Type::String: return std::atoi(s.c_str()) != 0;
    case Type::Void: break;
  }
  return false;
}

// variant_t::ToString ("%g" for a float, "%i" for an int, "true"/"false" for a bool)
std::string Variant::AsString() const {
  char buf[64];
  switch (type) {
    case Type::Float: {
      std::snprintf(buf, sizeof(buf), "%g", (double)f);
      return buf;
    }
    case Type::Int: {
      std::snprintf(buf, sizeof(buf), "%i", i);
      return buf;
    }
    case Type::String: return s;
    case Type::Void: break;
  }
  return std::string();
}

// ------------------------------------------------------- GlobalStateTable --

GlobalState GlobalStateTable::State(const std::string& name) const {
  const auto it = entries_.find(name);
  return it == entries_.end() ? GlobalState::Off : it->second.state;
}

void GlobalStateTable::Add(const std::string& name, GlobalState state) { entries_[name].state = state; }

void GlobalStateTable::SetState(const std::string& name, GlobalState state) { entries_[name].state = state; }

int GlobalStateTable::Counter(const std::string& name) const {
  const auto it = entries_.find(name);
  return it == entries_.end() ? 0 : it->second.counter;
}

void GlobalStateTable::SetCounter(const std::string& name, int value) { entries_[name].counter = value; }

void GlobalStateTable::AddToCounter(const std::string& name, int value) { entries_[name].counter += value; }

// ------------------------------------------------------------ OutputAction --

OutputAction OutputAction::Parse(std::string_view text, int id) {
  OutputAction a;
  a.id = id;
  const char delim = text.find('\x1b') != std::string_view::npos ? '\x1b' : ',';
  const std::vector<std::string> f = SplitFields(text, delim, 5);
  static const std::string kEmpty;
  auto field = [&](size_t i) -> const std::string& { return i < f.size() ? f[i] : kEmpty; };
  a.target = field(0);
  a.input = field(1).empty() ? std::string("Use") : field(1);
  if (!field(2).empty()) {
    a.param = field(2);
    a.hasParam = true;
  }
  if (!field(3).empty()) a.delay = (float)std::atof(field(3).c_str());
  if (!field(4).empty()) {
    const int n = std::atoi(field(4).c_str());
    a.timesToFire = n == 0 ? kFireAlways : n;
  }
  return a;
}

// ------------------------------------------------------------- OutputList --

void OutputList::Parse(std::string_view text, int id) { AddFront(OutputAction::Parse(text, id)); }

float OutputList::MaxDelay() const {
  float m = 0.f;
  for (const OutputAction& a : actions_) m = std::max(m, a.delay);
  return m;
}

// ------------------------------------------------------------- EventQueue --

void EventQueue::Add(PendingEvent event) {
  // after every event that is due no later than this one (first in, first out)
  const auto pos = std::upper_bound(events_.begin(), events_.end(), event.fireTime,
                                    [](double t, const PendingEvent& e) { return t < e.fireTime; });
  events_.insert(pos, std::move(event));
}

std::vector<PendingEvent> EventQueue::TakeDue(double now) {
  std::vector<PendingEvent> due;
  while (!events_.empty() && events_.front().fireTime <= now) {
    due.push_back(std::move(events_.front()));
    events_.pop_front();
  }
  return due;
}

void EventQueue::CancelByCaller(int caller) {
  events_.erase(std::remove_if(events_.begin(), events_.end(),
                               [&](const PendingEvent& e) { return e.caller == caller; }),
                events_.end());
}

void EventQueue::CancelOn(int target, const std::string& input) {
  events_.erase(std::remove_if(events_.begin(), events_.end(),
                               [&](const PendingEvent& e) {
                                 return e.targetEntity == target && Is(e.input, input.c_str());
                               }),
                events_.end());
}

bool EventQueue::HasPending(int target, const std::string& input) const {
  return std::any_of(events_.begin(), events_.end(), [&](const PendingEvent& e) {
    return e.targetEntity == target && Is(e.input, input.c_str());
  });
}

// ----------------------------------------------------------------- Entity --

Entity::Entity(EntityWorld& world, int id, std::string className)
    : world_(world), id_(id), className_(std::move(className)) {}

void Entity::SetKey(const std::string& key, const std::string& value) {
  if (key == "targetname") {
    name_ = value;
    return;
  }
  // an output: "On" and a capital letter (OnTrigger, OnStartTouch...); an empty
  // output has no action
  if (IsOutputKey(key)) {
    if (!value.empty()) outputs_[key].Parse(value, world_.NewActionId());
    return;
  }
  keys_[key] = value;
}

bool Entity::IsOutputKey(const std::string& key) const {
  return key.size() > 2 && key[0] == 'O' && key[1] == 'n' && std::isupper((unsigned char)key[2]);
}

std::string Entity::Key(const std::string& key, const std::string& def) const {
  const auto it = keys_.find(key);
  return it == keys_.end() ? def : it->second;
}

float Entity::KeyFloat(const std::string& key, float def) const {
  const auto it = keys_.find(key);
  return it == keys_.end() ? def : (float)std::atof(it->second.c_str());
}

int Entity::KeyInt(const std::string& key, int def) const {
  const auto it = keys_.find(key);
  return it == keys_.end() ? def : std::atoi(it->second.c_str());
}

const OutputList* Entity::FindOutput(const std::string& name) const {
  const auto it = outputs_.find(name);
  return it == outputs_.end() ? nullptr : &it->second;
}

void Entity::FireOutput(const std::string& name, const Variant& value, int activator, int caller, float extraDelay) {
  const auto it = outputs_.find(name);
  if (it == outputs_.end()) return;
  std::vector<OutputAction>& actions = it->second.Actions();
  for (size_t i = 0; i < actions.size();) {
    OutputAction& a = actions[i];
    PendingEvent e;
    // a parameter override ignores the output's own extra delay (CBaseEntityOutput::FireOutput)
    e.fireTime = world_.Now() + (a.hasParam ? a.delay : a.delay + extraDelay);
    e.target = a.target;
    e.input = a.input;
    e.value = a.hasParam ? Variant::String(a.param) : value;
    e.activator = activator;
    e.caller = caller;
    e.outputId = a.id;
    if (world_.LogOutputs())
      world_.Log("output: (" + className_ + "," + name_ + ") " + name + " -> (" + a.target + "," + a.input + ")");
    world_.Queue().Add(std::move(e));
    if (a.timesToFire != kFireAlways) {
      a.timesToFire--;
      if (a.timesToFire == 0) {
        actions.erase(actions.begin() + (std::ptrdiff_t)i);
        continue;
      }
    }
    i++;
  }
}

bool Entity::AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int outputId) {
  (void)input;
  (void)activator;
  (void)caller;
  (void)value;
  (void)outputId;
  return false;
}

// CBaseFilter's base answers: a class that is not a filter passes everything;
// a damage filter compares the damage type (the filters override both)
bool Entity::PassesFilter(int caller, int entity) const {
  (void)caller;
  (void)entity;
  return true;
}

bool Entity::PassesDamageFilter(int damageType) const {
  (void)damageType;
  return true;
}

void Entity::MarkRemoved() {
  removed_ = true;
  nextThink_ = kNever;
}

void Entity::SaveFields(xs::datamap::FieldBlock& out) const {
  out.blockName = "Entity";
  // Entity has virtual functions, so field offsets are not a standard-layout
  // guarantee; write the base fields explicitly and keep DataMap for plain
  // field structs.
  out.SetInt("id", id_);
  out.SetString("classname", className_);
  out.SetString("targetname", name_);
  out.SetDouble("nextthink", nextThink_);
  out.SetBool("removed", removed_);
  out.SetBool("template", templateEntity_);
  // The map keys carry targetname, model/origin/angles and the output actions.
  // Encode the ordered key/value list as a length-prefixed raw field so values
  // containing newlines or NULs survive.
  std::vector<uint8_t> keys;
  auto put32 = [&](uint32_t v) {
    for (int i = 0; i < 4; i++) keys.push_back((uint8_t)((v >> (i * 8)) & 0xFF));
  };
  for (const auto& [k, v] : rawKeys_) {
    put32((uint32_t)k.size());
    keys.insert(keys.end(), k.begin(), k.end());
    put32((uint32_t)v.size());
    keys.insert(keys.end(), v.begin(), v.end());
  }
  out.AddRaw("__keys", keys);
}

std::vector<std::pair<std::string, std::string>> Entity::DecodeKeys(
    const xs::datamap::FieldBlock& in) {
  std::vector<std::pair<std::string, std::string>> out;
  const xs::datamap::Field* f = in.Find("__keys");
  if (!f) return out;
  const std::vector<uint8_t>& b = f->data;
  auto get32 = [&](size_t at, uint32_t& v) {
    if (at + 4 > b.size()) return false;
    v = (uint32_t)b[at] | ((uint32_t)b[at + 1] << 8) | ((uint32_t)b[at + 2] << 16) |
        ((uint32_t)b[at + 3] << 24);
    return true;
  };
  size_t at = 0;
  while (at + 4 <= b.size()) {
    uint32_t kl = 0;
    if (!get32(at, kl) || at + 4 + kl > b.size()) break;
    at += 4;
    std::string k(reinterpret_cast<const char*>(b.data() + at), kl);
    at += kl;
    uint32_t vl = 0;
    if (!get32(at, vl) || at + 4 + vl > b.size()) break;
    at += 4;
    std::string v(reinterpret_cast<const char*>(b.data() + at), vl);
    at += vl;
    out.emplace_back(std::move(k), std::move(v));
  }
  return out;
}

bool Entity::RestoreFields(const xs::datamap::FieldBlock& in) {
  keys_.clear();
  rawKeys_.clear();
  outputs_.clear();
  name_.clear();
  id_ = in.Int("id", id_);
  className_ = in.String("classname", className_);
  name_ = in.String("targetname");
  nextThink_ = in.Double("nextthink", nextThink_);
  removed_ = in.Bool("removed");
  templateEntity_ = in.Bool("template");
  for (const auto& [k, v] : DecodeKeys(in)) SetKey(k, v);
  return true;
}

// ------------------------------------------------------------- EntityWorld --

EntityWorld::EntityWorld() = default;

void EntityWorld::Register(const std::string& className, Factory factory) {
  factories_[className] = std::move(factory);
}

bool EntityWorld::HasClass(const std::string& className) const { return factories_.count(className) != 0; }

int EntityWorld::Spawn(const std::string& className,
                       const std::vector<std::pair<std::string, std::string>>& keys) {
  const int id = (int)entities_.size();
  std::unique_ptr<Entity> e;
  const auto it = factories_.find(className);
  if (it != factories_.end()) e = it->second(*this, id, className);
  if (!e) e = std::make_unique<Entity>(*this, id, className);
  for (const auto& [key, value] : keys)
    if (key != "classname") e->SetKey(key, value);
  // the entity joins the list before Spawn: a class may remove itself there
  // (env_global without a globalstate, Source's UTIL_Remove in Spawn)
  for (const auto& [key, value] : keys) {
    if (key == "classname") continue;
    e->rawKeys_.emplace_back(key, value);
  }
  // a point_template's template entity never spawns (Source leaves it out of
  // the spawn list): its class must not create a prop or a body here
  e->templateEntity_ = !e->name_.empty() && templateNames_.count(ToLower(e->name_)) != 0;
  entities_.push_back(std::move(e));
  if (!entities_.back()->templateEntity_) {
    entities_.back()->Spawn();
    if (onSpawn_) onSpawn_(id);
  }
  return id;
}

int EntityWorld::SpawnPlayer() {
  const int id = (int)entities_.size();
  entities_.push_back(std::make_unique<Entity>(*this, id, "player"));
  playerId_ = id;
  return id;
}

void EntityWorld::ActivateAll() {
  for (size_t i = 0; i < entities_.size(); i++)
    if (!entities_[i]->removed_ && !entities_[i]->templateEntity_) entities_[i]->Activate(now_);
}

void EntityWorld::ActivateEntity(int id) {
  Entity* e = Get(id);
  if (e && !e->removed_ && !e->templateEntity_) e->Activate(now_);
}

void EntityWorld::SetTemplateEntityNames(std::set<std::string> names) {
  templateNames_.clear();
  for (const std::string& n : names)
    if (!n.empty()) templateNames_.insert(ToLower(n));
}

bool EntityWorld::IsTemplateEntityName(const std::string& name) const {
  return !name.empty() && templateNames_.count(ToLower(name)) != 0;
}

void EntityWorld::PostSpawnAll() {
  // template entities are still in the list here: a point_template reads their
  // keys and then removes them, so nothing else sees them
  for (size_t i = 0; i < entities_.size(); i++)
    if (!entities_[i]->removed_) entities_[i]->PostSpawn();
}

Entity* EntityWorld::Get(int id) {
  return id >= 0 && (size_t)id < entities_.size() ? entities_[(size_t)id].get() : nullptr;
}

const Entity* EntityWorld::Get(int id) const {
  return id >= 0 && (size_t)id < entities_.size() ? entities_[(size_t)id].get() : nullptr;
}

void EntityWorld::Remove(int id) {
  if (Entity* e = Get(id)) e->MarkRemoved();
}

void EntityWorld::ClearEntities() {
  entities_.clear();
  queue_.Clear();
  playerId_ = kNoEntity;
  templateNames_.clear();
}

void EntityWorld::SaveEntities(std::vector<EntitySaveRecord>& out) const {
  out.clear();
  out.reserve(entities_.size());
  for (const std::unique_ptr<Entity>& e : entities_) {
    if (!e) continue;
    EntitySaveRecord rec;
    rec.classname = e->ClassName();
    e->SaveFields(rec.fields);
    out.push_back(std::move(rec));
  }
}

void EntityWorld::RestoreEntities(const std::vector<EntitySaveRecord>& in) {
  ClearEntities();
  for (const EntitySaveRecord& rec : in) {
    const auto keys = Entity::DecodeKeys(rec.fields);
    const int id = Spawn(rec.classname, keys);
    if (Entity* e = Get(id)) e->RestoreFields(rec.fields);
  }
}

std::vector<int> EntityWorld::FindTargets(const std::string& target, int activator, int caller) const {
  std::vector<int> out;
  if (target.empty()) return out;
  auto live = [&](int id) {
    const Entity* e = Get(id);
    return e != nullptr && !e->removed_;
  };
  if (target[0] == '!') {
    // procedural names: only the ones the game can answer (the player, the activator, the caller)
    int id = kNoEntity;
    if (target == "!activator") id = activator;
    else if (target == "!caller") id = caller;
    else if (target == "!player") id = playerId_;
    if (live(id)) out.push_back(id);
    return out;
  }
  for (const auto& e : entities_)
    if (!e->removed_ && !e->templateEntity_ && NameMatches(target, e->name_)) out.push_back(e->id_);
  if (!out.empty()) return out;
  // no entity has that name: the class name (every entity of that class)
  for (const auto& e : entities_)
    if (!e->removed_ && !e->templateEntity_ && EqualsNoCase(target, e->className_)) out.push_back(e->id_);
  return out;
}

int EntityWorld::FindByName(const std::string& name) const {
  if (name.empty()) return kNoEntity;
  for (const auto& e : entities_)
    if (!e->removed_ && EqualsNoCase(name, e->name_)) return e->id_;
  return kNoEntity;
}

std::vector<int> EntityWorld::FindAllByName(const std::string& name) const {
  std::vector<int> out;
  if (name.empty()) return out;
  for (const auto& e : entities_)
    if (!e->removed_ && EqualsNoCase(name, e->name_)) out.push_back(e->id_);
  return out;
}

bool EntityWorld::PassesFilter(const std::string& filterName, int caller, int entity) const {
  // a trigger without a filtername key or with a name that no entity has passes
  if (filterName.empty()) return true;
  const Entity* filter = Get(FindByName(filterName));
  return filter ? filter->PassesFilter(caller, entity) : true;
}

bool EntityWorld::PassesDamageFilter(const std::string& filterName, int damageType) const {
  if (filterName.empty()) return true;
  const Entity* filter = Get(FindByName(filterName));
  return filter ? filter->PassesDamageFilter(damageType) : true;
}

void EntityWorld::Input(const std::string& target, const std::string& input, const Variant& value, int activator,
                        int caller, int outputId) {
  const std::vector<int> ids = FindTargets(target, activator, caller);
  if (ids.empty()) {
    Log("unhandled input: (" + input + ") -> (" + target + "): target entity not found");
    return;
  }
  for (int id : ids) InputTo(id, input, value, activator, caller, outputId);
}

void EntityWorld::InputTo(int targetEntity, const std::string& input, const Variant& value, int activator, int caller,
                          int outputId) {
  Entity* e = Get(targetEntity);
  if (!e || e->removed_) return;
  if (!e->AcceptInput(input, activator, caller, value, outputId))
    Log("unhandled input: (" + input + ") -> (" + e->className_ + "," + e->name_ + ")");
}

void EntityWorld::QueueInput(const std::string& target, const std::string& input, const Variant& value, float delay,
                             int activator, int caller, int outputId) {
  PendingEvent e;
  e.fireTime = now_ + delay;
  e.target = target;
  e.input = input;
  e.value = value;
  e.activator = activator;
  e.caller = caller;
  e.outputId = outputId;
  queue_.Add(std::move(e));
}

void EntityWorld::QueueInputTo(int targetEntity, const std::string& input, const Variant& value, float delay,
                               int activator, int caller, int outputId) {
  PendingEvent e;
  e.fireTime = now_ + delay;
  e.targetEntity = targetEntity;
  e.input = input;
  e.value = value;
  e.activator = activator;
  e.caller = caller;
  e.outputId = outputId;
  queue_.Add(std::move(e));
}

void EntityWorld::Update(double now) {
  now_ = now;
  // 0. the movers: arrivals of LinearMove / AngularMove (their move-done callbacks)
  for (size_t i = 0; i < entities_.size(); i++)
    if (!entities_[i]->removed_) entities_[i]->Tick(now_);
  // 1. the entities that look at the player (triggers) this update
  for (size_t i = 0; i < entities_.size(); i++)
    if (!entities_[i]->removed_) entities_[i]->TouchCheck(now_);
  // 2. the thinks that are due: one pass, a think sets its next time itself
  for (size_t i = 0; i < entities_.size(); i++) {
    Entity& e = *entities_[i];
    if (!e.removed_ && e.nextThink_ <= now_) {
      e.nextThink_ = kNever;
      e.Think(now_);
    }
  }
  // 3. the queued inputs that are due; an input that queues another one for this
  // same time is served in the same update (Source's ServiceEvents loop)
  for (int round = 0; round < 4096; round++) {
    std::vector<PendingEvent> due = queue_.TakeDue(now_);
    if (due.empty()) return;
    for (const PendingEvent& e : due) Dispatch(e);
  }
  Log("entity I/O: the event queue did not settle at one time; the rest waits for the next update");
}

void EntityWorld::Dispatch(const PendingEvent& e) {
  if (e.targetEntity != kNoEntity)
    InputTo(e.targetEntity, e.input, e.value, e.activator, e.caller, e.outputId);
  else
    Input(e.target, e.input, e.value, e.activator, e.caller, e.outputId);
}

float EntityWorld::RandomFloat(float lo, float hi) {
  if (hi <= lo) return lo;
  std::uniform_real_distribution<float> d(lo, hi);
  return d(rng_);
}

int EntityWorld::RandomInt(int lo, int hi) {
  if (hi <= lo) return lo;
  std::uniform_int_distribution<int> d(lo, hi);
  return d(rng_);
}

// ---------------------------------------------------------- logic entities --

namespace {

// logic_auto: fires its outputs for the way the map was entered, then OnMapSpawn
class LogicAuto : public Entity {
 public:
  using Entity::Entity;

  void Activate(double now) override { SetNextThink(now + kAutoThinkDelay); }

  void Think(double) override {
    switch (world_.GetMapLoad()) {
      case MapLoad::NewGame: FireOutput("OnNewGame", Variant::Void(), kNoEntity, Id()); break;
      case MapLoad::LoadGame: FireOutput("OnLoadGame", Variant::Void(), kNoEntity, Id()); break;
      case MapLoad::Transition: FireOutput("OnMapTransition", Variant::Void(), kNoEntity, Id()); break;
      case MapLoad::Background: FireOutput("OnBackgroundMap", Variant::Void(), kNoEntity, Id()); break;
    }
    FireOutput("OnMapSpawn", Variant::Void(), kNoEntity, Id());
    if (HasSpawnFlag(kAutoFireOnce)) world_.Remove(Id());
  }
};

// logic_relay: Trigger fires OnTrigger; it waits until the outputs have run before it fires again
class LogicRelay : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    disabled_ = KeyInt("StartDisabled") != 0;
    waitForRefire_ = false;
  }

  void Activate(double now) override {
    const OutputList* spawn = FindOutput("OnSpawn");
    if (spawn && !spawn->Empty()) SetNextThink(now + kRelaySpawnDelay);
  }

  void Think(double) override {
    FireOutput("OnSpawn", Variant::Void(), kNoEntity, Id());
    if (HasSpawnFlag(kRelayRemoveOnFire)) world_.Remove(Id());
  }

  bool AcceptInput(const std::string& input, int activator, int, const Variant&, int) override {
    if (Is(input, "Trigger")) {
      if (disabled_ || waitForRefire_) return true;
      FireOutput("OnTrigger", Variant::Void(), activator, Id());
      if (HasSpawnFlag(kRelayRemoveOnFire)) {
        world_.Remove(Id());
      } else if (!HasSpawnFlag(kRelayAllowFastRetrigger)) {
        waitForRefire_ = true;
        const OutputList* trig = FindOutput("OnTrigger");
        const float delay = (trig ? trig->MaxDelay() : 0.f) + 0.001f;
        world_.QueueInputTo(Id(), "EnableRefire", Variant::Void(), delay, Id(), Id());
      }
      return true;
    }
    if (Is(input, "Enable")) disabled_ = false;
    else if (Is(input, "Disable")) disabled_ = true;
    else if (Is(input, "Toggle")) disabled_ = !disabled_;
    else if (Is(input, "EnableRefire")) waitForRefire_ = false;
    else if (Is(input, "CancelPending")) {
      world_.Queue().CancelByCaller(Id());
      waitForRefire_ = false;
    } else
      return false;
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetBool("relay_disabled", disabled_);
    out.SetBool("relay_waitforrefire", waitForRefire_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    disabled_ = in.Bool("relay_disabled");
    waitForRefire_ = in.Bool("relay_waitforrefire");
    return true;
  }

 private:
  bool disabled_ = false;
  bool waitForRefire_ = false;
};

// logic_timer: fires OnTimer every RefireTime seconds (or OnTimerHigh / OnTimerLow
// alternately with the up-down flag); a random interval between two bounds is optional
class LogicTimer : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    refire_ = KeyFloat("RefireTime");
    useRandom_ = KeyInt("UseRandomTime") != 0;
    lower_ = KeyFloat("LowerRandomBound");
    upper_ = KeyFloat("UpperRandomBound");
    disabled_ = KeyInt("StartDisabled") != 0;
    if (!useRandom_ && refire_ < kTimerMinInterval) refire_ = kTimerMinInterval;
    if (!disabled_ && (refire_ > 0 || useRandom_))
      Enable(world_.Now());
    else
      Disable();
  }

  void Think(double now) override { FireTimer(now); }

  bool AcceptInput(const std::string& input, int, int, const Variant& value, int) override {
    const double now = world_.Now();
    if (Is(input, "RefireTime")) {
      float f = value.AsFloat();
      if (f < kTimerMinInterval) f = kTimerMinInterval;
      if (refire_ != f) {
        refire_ = f;
        ResetTimer(now);
      }
    } else if (Is(input, "FireTimer")) {
      FireTimer(now);
    } else if (Is(input, "Enable")) {
      Enable(now);
    } else if (Is(input, "Disable")) {
      Disable();
    } else if (Is(input, "Toggle")) {
      if (disabled_) Enable(now);
      else Disable();
    } else if (Is(input, "AddToTimer")) {
      if (!disabled_) SetNextThink(NextThink() + value.AsFloat());
    } else if (Is(input, "SubtractFromTimer")) {
      if (!disabled_) {
        const float left = (float)(NextThink() - now);
        if (left <= value.AsFloat()) SetNextThink(now);
        else SetNextThink(NextThink() - value.AsFloat());
      }
    } else if (Is(input, "ResetTimer")) {
      if (!disabled_) ResetTimer(now);
    } else if (Is(input, "UseRandomTime")) {
      useRandom_ = value.AsInt() != 0;
    } else if (Is(input, "LowerRandomBound")) {
      lower_ = value.AsFloat();
    } else if (Is(input, "UpperRandomBound")) {
      upper_ = value.AsFloat();
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetFloat("timer_refire", refire_);
    out.SetFloat("timer_lower", lower_);
    out.SetFloat("timer_upper", upper_);
    out.SetBool("timer_random", useRandom_);
    out.SetBool("timer_disabled", disabled_);
    out.SetBool("timer_updown", upDown_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    refire_ = in.Float("timer_refire", refire_);
    lower_ = in.Float("timer_lower", lower_);
    upper_ = in.Float("timer_upper", upper_);
    useRandom_ = in.Bool("timer_random");
    disabled_ = in.Bool("timer_disabled");
    upDown_ = in.Bool("timer_updown");
    return true;
  }

 private:
  void Enable(double now) {
    disabled_ = false;
    ResetTimer(now);
  }
  void Disable() {
    disabled_ = true;
    SetNextThink(kNever);
  }
  void ResetTimer(double now) {
    if (disabled_) return;
    if (useRandom_) refire_ = world_.RandomFloat(lower_, upper_);
    SetNextThink(now + refire_);
  }
  void FireTimer(double now) {
    if (disabled_) return;
    if (HasSpawnFlag(kTimerUpDown)) {
      FireOutput(upDown_ ? "OnTimerHigh" : "OnTimerLow", Variant::Void(), kNoEntity, Id());
      upDown_ = !upDown_;
    } else {
      FireOutput("OnTimer", Variant::Void(), kNoEntity, Id());
    }
    ResetTimer(now);
  }

  float refire_ = 0.f;
  float lower_ = 0.f, upper_ = 0.f;
  bool useRandom_ = false;
  bool disabled_ = false;
  bool upDown_ = false;
};

// trigger_multiple and trigger_once: a volume that fires OnTrigger when the player
// touches it (after OnStartTouch), again after `wait` seconds while the player stays;
// a wait of -1 (trigger_once) or 0 leaves it spent: it is removed 0.1 s after the fire
class TriggerMultiple : public Entity {
 public:
  TriggerMultiple(EntityWorld& world, int id, std::string className, bool once)
      : Entity(world, id, std::move(className)), once_(once) {}

  void Spawn() override {
    disabled_ = KeyInt("StartDisabled") != 0;
    model_ = BrushModelIndex(Key("model"));
    filter_ = Key("filtername");
    if (once_) {
      wait_ = -1.f;
    } else {
      wait_ = KeyFloat("wait");
      if (wait_ == 0.f) wait_ = kTriggerDefaultWait;
    }
  }

  void TouchCheck(double now) override {
    if (spent_) return;
    const int player = world_.PlayerId();
    const bool touched = !disabled_ && model_ > 0 && PassesFilters() && world_.PlayerTouches(model_);
    if (touched && !touching_) {
      touching_ = true;
      FireOutput("OnStartTouch", Variant::Void(), player, Id());
    } else if (!touched && touching_) {
      touching_ = false;
      FireOutput("OnEndTouch", Variant::Void(), player, Id());
    }
    if (touching_) ActivateTrigger(now, player);
  }

  void Think(double) override {
    if (spent_) world_.Remove(Id());
  }

  bool AcceptInput(const std::string& input, int activator, int, const Variant&, int) override {
    if (Is(input, "Enable")) {
      disabled_ = false;
    } else if (Is(input, "Disable")) {
      disabled_ = true;
    } else if (Is(input, "Toggle")) {
      disabled_ = !disabled_;
    } else if (Is(input, "Trigger")) {
      ActivateTrigger(world_.Now(), activator != kNoEntity ? activator : world_.PlayerId());
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetBool("trigger_once", once_);
    out.SetBool("trigger_disabled", disabled_);
    out.SetBool("trigger_touching", touching_);
    out.SetBool("trigger_spent", spent_);
    out.SetFloat("trigger_wait", wait_);
    out.SetDouble("trigger_waituntil", waitUntil_);
    out.SetInt("trigger_model", model_);
    out.SetString("trigger_filter", filter_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    once_ = in.Bool("trigger_once");
    disabled_ = in.Bool("trigger_disabled");
    touching_ = in.Bool("trigger_touching");
    spent_ = in.Bool("trigger_spent");
    wait_ = in.Float("trigger_wait", wait_);
    waitUntil_ = in.Double("trigger_waituntil", waitUntil_);
    model_ = in.Int("trigger_model", model_);
    filter_ = in.String("trigger_filter", filter_);
    return true;
  }

 private:
  // the filters: the player passes when the trigger allows clients or everything,
  // and its filtername filter passes it (CBaseTrigger::PassesTriggerFilters)
  bool PassesFilters() const {
    const int player = world_.PlayerId();
    if (player == kNoEntity) return false;
    if (!HasSpawnFlag(kTriggerAllowClients) && !HasSpawnFlag(kTriggerAllowAll)) return false;
    return world_.PassesFilter(filter_, Id(), player);
  }

  // ActivateMultiTrigger: nothing while waiting; else OnTrigger, then the wait
  // (or a spent trigger)
  void ActivateTrigger(double now, int activator) {
    if (spent_ || now < waitUntil_) return;
    FireOutput("OnTrigger", Variant::Void(), activator, Id());
    if (wait_ > 0.f) {
      waitUntil_ = now + wait_;
    } else {
      spent_ = true;
      SetNextThink(now + kTriggerRemoveDelay);
    }
  }

  bool once_ = false;
  bool disabled_ = false;
  bool touching_ = false;
  bool spent_ = false;
  float wait_ = 0.f;
  double waitUntil_ = 0.0;
  int model_ = 0;
  std::string filter_;
};

// math_counter (CMathCounter): a number with an optional range. OutValue fires on
// every change; OnHitMin / OnHitMax once per crossing (the flag clears when the
// value leaves the bound).
class MathCounter : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    min_ = KeyFloat("min");
    max_ = KeyFloat("max");
    if (min_ > max_) std::swap(min_, max_);
    disabled_ = KeyInt("StartDisabled") != 0;
    // Source reads startvalue with atoi, not atof
    value_ = (float)std::atoi(Key("startvalue", "0").c_str());
    if (min_ != 0.f || max_ != 0.f) value_ = Clamp(value_, min_, max_);
  }

  float Value() const { return value_; }

  // OutValue is an output without the "On" prefix (the exact case matters: the
  // class has no key of that name)
  bool IsOutputKey(const std::string& key) const override {
    return Entity::IsOutputKey(key) || key == "OutValue";
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int) override {
    if (Is(input, "Add")) {
      if (!disabled_) UpdateOutValue(activator, value_ + value.AsFloat());
    } else if (Is(input, "Subtract")) {
      if (!disabled_) UpdateOutValue(activator, value_ - value.AsFloat());
    } else if (Is(input, "Multiply")) {
      if (!disabled_) UpdateOutValue(activator, value_ * value.AsFloat());
    } else if (Is(input, "Divide")) {
      if (!disabled_) {
        const float d = value.AsFloat();
        // a divide by zero keeps the value but still fires OutValue (Source)
        UpdateOutValue(activator, d != 0.f ? value_ / d : value_);
      }
    } else if (Is(input, "SetValue")) {
      if (!disabled_) UpdateOutValue(activator, value.AsFloat());
    } else if (Is(input, "SetValueNoFire")) {
      if (!disabled_) {
        float v = value.AsFloat();
        if (min_ != 0.f || max_ != 0.f) v = Clamp(v, min_, max_);
        value_ = v;
      }
    } else if (Is(input, "SetHitMax")) {
      max_ = value.AsFloat();
      if (max_ < min_) min_ = max_;
      UpdateOutValue(activator, value_);
    } else if (Is(input, "SetHitMin")) {
      min_ = value.AsFloat();
      if (max_ < min_) max_ = min_;
      UpdateOutValue(activator, value_);
    } else if (Is(input, "GetValue")) {
      FireOutput("OnGetValue", Variant::Float(value_), activator, caller);
    } else if (Is(input, "Enable")) {
      disabled_ = false;
    } else if (Is(input, "Disable")) {
      disabled_ = true;
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetFloat("counter_min", min_);
    out.SetFloat("counter_max", max_);
    out.SetFloat("counter_value", value_);
    out.SetBool("counter_hitmin", hitMin_);
    out.SetBool("counter_hitmax", hitMax_);
    out.SetBool("counter_disabled", disabled_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    min_ = in.Float("counter_min", min_);
    max_ = in.Float("counter_max", max_);
    value_ = in.Float("counter_value", value_);
    hitMin_ = in.Bool("counter_hitmin");
    hitMax_ = in.Bool("counter_hitmax");
    disabled_ = in.Bool("counter_disabled");
    return true;
  }

 private:
  void UpdateOutValue(int activator, float v) {
    if (min_ != 0.f || max_ != 0.f) {
      if (v >= max_) {
        if (!hitMax_) {
          hitMax_ = true;
          FireOutput("OnHitMax", Variant::Void(), activator, Id());
        }
      } else {
        hitMax_ = false;
      }
      if (v <= min_) {
        if (!hitMin_) {
          hitMin_ = true;
          FireOutput("OnHitMin", Variant::Void(), activator, Id());
        }
      } else {
        hitMin_ = false;
      }
      v = Clamp(v, min_, max_);
    }
    value_ = v;
    FireOutput("OutValue", Variant::Float(v), activator, Id());
  }

  float min_ = 0.f, max_ = 0.f, value_ = 0.f;
  bool hitMin_ = false, hitMax_ = false, disabled_ = false;
};

// math_remap (CMathRemap): maps the input range [in1,in2] onto [out1,out2]
class MathRemap : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    inMin_ = KeyFloat("in1");
    inMax_ = KeyFloat("in2");
    outMin_ = KeyFloat("out1");
    outMax_ = KeyFloat("out2");
    // avoid a divide by zero and order the input range
    if (inMin_ == inMax_) {
      inMin_ = 0.f;
      inMax_ = 1.f;
    }
    if (inMin_ > inMax_) std::swap(inMin_, inMax_);
    enabled_ = true;
  }

  bool IsOutputKey(const std::string& key) const override {
    return Entity::IsOutputKey(key) || key == "OutValue";
  }

  bool AcceptInput(const std::string& input, int activator, int, const Variant& value, int) override {
    if (Is(input, "Enable")) {
      enabled_ = true;
    } else if (Is(input, "Disable")) {
      enabled_ = false;
    } else if (Is(input, "InValue")) {
      const float v = value.AsFloat();
      const float clamped = Clamp(v, inMin_, inMax_);
      if (clamped == v || !HasSpawnFlag(kMathRemapIgnoreOutOfRange)) {
        float r = outMin_ + ((v - inMin_) * (outMax_ - outMin_)) / (inMax_ - inMin_);
        if (HasSpawnFlag(kMathRemapClampOutput)) r = Clamp(r, std::min(outMin_, outMax_), std::max(outMin_, outMax_));
        if (enabled_) FireOutput("OutValue", Variant::Float(r), activator, Id());
      }
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetFloat("remap_inmin", inMin_);
    out.SetFloat("remap_inmax", inMax_);
    out.SetFloat("remap_outmin", outMin_);
    out.SetFloat("remap_outmax", outMax_);
    out.SetBool("remap_enabled", enabled_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    inMin_ = in.Float("remap_inmin", inMin_);
    inMax_ = in.Float("remap_inmax", inMax_);
    outMin_ = in.Float("remap_outmin", outMin_);
    outMax_ = in.Float("remap_outmax", outMax_);
    enabled_ = in.Bool("remap_enabled", enabled_);
    return true;
  }

 private:
  float inMin_ = 0.f, inMax_ = 1.f, outMin_ = 0.f, outMax_ = 1.f;
  bool enabled_ = true;
};

// logic_compare (CLogicCompare): compares the last value to CompareValue; fires
// OnEqualTo, or OnNotEqualTo plus OnGreaterThan / OnLessThan
class LogicCompare : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    compare_ = KeyFloat("CompareValue");
    value_ = KeyFloat("InitialValue");
  }

  bool AcceptInput(const std::string& input, int activator, int, const Variant& v, int) override {
    if (Is(input, "SetValue")) {
      value_ = v.AsFloat();
    } else if (Is(input, "SetValueCompare")) {
      value_ = v.AsFloat();
      DoCompare(activator);
    } else if (Is(input, "SetCompareValue")) {
      compare_ = v.AsFloat();
    } else if (Is(input, "Compare")) {
      DoCompare(activator);
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetFloat("compare_value", value_);
    out.SetFloat("compare_target", compare_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    value_ = in.Float("compare_value", value_);
    compare_ = in.Float("compare_target", compare_);
    return true;
  }

 private:
  void DoCompare(int activator) {
    if (value_ == compare_) {
      FireOutput("OnEqualTo", Variant::Float(value_), activator, Id());
    } else {
      FireOutput("OnNotEqualTo", Variant::Float(value_), activator, Id());
      FireOutput(value_ > compare_ ? "OnGreaterThan" : "OnLessThan", Variant::Float(value_), activator, Id());
    }
  }

  float value_ = 0.f, compare_ = 0.f;
};

// logic_case (CLogicCase): compares the input as text to Case01..Case16, firing the
// matching OnCaseNN, else OnDefault; PickRandom / PickRandomShuffle fire a random set one
class LogicCase : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    for (int i = 0; i < kMaxCases; i++) cases_[i] = Key(NumberedKey("Case", i));
    lastShuffle_ = -1;
    shuffleCount_ = 0;
  }

  bool AcceptInput(const std::string& input, int activator, int, const Variant& value, int) override {
    if (Is(input, "InValue")) {
      const std::string v = value.AsString();
      for (int i = 0; i < kMaxCases; i++) {
        if (!cases_[i].empty() && EqualsNoCase(cases_[i], v)) {
          FireOutput(CaseOutputName(i), Variant::Void(), activator, Id());
          return true;
        }
      }
      FireOutput("OnDefault", value, activator, Id());
    } else if (Is(input, "PickRandom")) {
      unsigned char map[kMaxCases];
      const int n = BuildCaseMap(map);
      if (n > 0) FireOutput(CaseOutputName(map[world_.RandomInt(0, n - 1)]), Variant::Void(), activator, Id());
    } else if (Is(input, "PickRandomShuffle")) {
      PickRandomShuffle(activator);
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    for (int i = 0; i < kMaxCases; i++)
      out.SetString("case_" + std::to_string(i), cases_[i]);
    out.SetInt("case_shufflecount", shuffleCount_);
    out.SetInt("case_lastshuffle", lastShuffle_);
    for (int i = 0; i < kMaxCases; i++)
      out.SetInt("case_shufflemap_" + std::to_string(i), shuffleMap_[i]);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    for (int i = 0; i < kMaxCases; i++)
      cases_[i] = in.String("case_" + std::to_string(i), cases_[i]);
    shuffleCount_ = in.Int("case_shufflecount", shuffleCount_);
    lastShuffle_ = in.Int("case_lastshuffle", lastShuffle_);
    for (int i = 0; i < kMaxCases; i++)
      shuffleMap_[i] = (unsigned char)in.Int("case_shufflemap_" + std::to_string(i));
    return true;
  }

 private:
  // the cases that have an output set up, packed into map
  int BuildCaseMap(unsigned char* map) const {
    int n = 0;
    for (int i = 0; i < kMaxCases; i++) {
      const OutputList* out = FindOutput(CaseOutputName(i));
      if (out && !out->Empty()) map[n++] = (unsigned char)i;
    }
    return n;
  }

  // never repeat a case within a shuffle batch, nor consecutively across batches
  void PickRandomShuffle(int activator) {
    int avoid = -1;
    int count = shuffleCount_;
    if (count == 0) {
      count = shuffleCount_ = BuildCaseMap(shuffleMap_);
      if (shuffleCount_ > 1 && lastShuffle_ != -1) {
        avoid = lastShuffle_;
        for (int i = 0; i < shuffleCount_; i++) {
          if (shuffleMap_[i] == avoid) {
            const unsigned char swap = shuffleMap_[i];
            shuffleMap_[i] = shuffleMap_[count - 1];
            shuffleMap_[count - 1] = swap;
            count--;
            break;
          }
        }
      }
    }
    if (count <= 0) return;
    const int r = world_.RandomInt(0, count - 1);
    const int c = shuffleMap_[r];
    FireOutput(CaseOutputName(c), Variant::Void(), activator, Id());
    shuffleMap_[r] = shuffleMap_[shuffleCount_ - 1];
    shuffleCount_--;
    lastShuffle_ = c;
  }

  std::string cases_[kMaxCases];
  int shuffleCount_ = 0;
  int lastShuffle_ = -1;
  unsigned char shuffleMap_[kMaxCases] = {};
};

// logic_branch (CLogicBranch): a boolean; SetValue/Toggle change it silently,
// SetValueTest/ToggleTest/Test fire OnTrue or OnFalse
class LogicBranch : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override { value_ = KeyInt("InitialValue") != 0; }

  bool State() const { return value_; }
  void AddListener(int id) {
    if (std::find(listeners_.begin(), listeners_.end(), id) == listeners_.end()) listeners_.push_back(id);
  }

  bool AcceptInput(const std::string& input, int activator, int, const Variant& value, int) override {
    if (Is(input, "SetValue")) {
      UpdateValue(value.AsBool(), activator, false);
    } else if (Is(input, "SetValueTest")) {
      UpdateValue(value.AsBool(), activator, true);
    } else if (Is(input, "Toggle")) {
      UpdateValue(!value_, activator, false);
    } else if (Is(input, "ToggleTest")) {
      UpdateValue(!value_, activator, true);
    } else if (Is(input, "Test")) {
      UpdateValue(value_, activator, true);
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetBool("branch_value", value_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    value_ = in.Bool("branch_value");
    return true;
  }

 private:
  void UpdateValue(bool v, int activator, bool fire) {
    if (value_ != v) {
      value_ = v;
      // the listeners react to a change (0 delay, the branch is both activator and caller)
      for (int l : listeners_)
        world_.QueueInputTo(l, "_OnLogicBranchChanged", Variant::Void(), 0.f, Id(), Id());
    }
    if (fire) FireOutput(value_ ? "OnTrue" : "OnFalse", Variant::Void(), activator, Id());
  }

  bool value_ = false;
  std::vector<int> listeners_;
};

// logic_branch_listener (CLogicBranchList): watches Branch01..Branch16 and fires
// OnAllTrue / OnAllFalse / OnMixed when the result changes
class LogicBranchListener : public Entity {
 public:
  using Entity::Entity;

  void Activate(double) override {
    for (int i = 0; i < kMaxBranchNames; i++) {
      const std::string name = Key(NumberedKey("Branch", i));
      if (name.empty()) continue;
      for (int id : world_.FindTargets(name, kNoEntity, kNoEntity)) {
        auto* branch = dynamic_cast<LogicBranch*>(world_.Get(id));
        if (!branch) continue;
        branch->AddListener(Id());
        branches_.push_back(id);
      }
    }
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant&, int) override {
    if (Is(input, "Test")) {
      lastState_ = NotInit;
      DoTest(activator);
    } else if (Is(input, "_OnLogicBranchChanged")) {
      DoTest(activator);
    } else if (Is(input, "_OnLogicBranchRemoved")) {
      branches_.erase(std::remove(branches_.begin(), branches_.end(), activator), branches_.end());
      DoTest(activator);
    } else {
      return false;
    }
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetInt("listener_laststate", lastState_);
    out.SetInt("listener_count", (int)branches_.size());
    for (size_t i = 0; i < branches_.size(); i++)
      out.SetInt("listener_branch_" + std::to_string(i), branches_[i]);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    lastState_ = in.Int("listener_laststate", lastState_);
    const int n = in.Int("listener_count");
    branches_.clear();
    for (int i = 0; i < n; i++) branches_.push_back(in.Int("listener_branch_" + std::to_string(i)));
    return true;
  }

 private:
  enum State { NotInit = 0, AllTrue, AllFalse, Mixed };

  void DoTest(int activator) {
    bool oneTrue = false, oneFalse = false;
    for (int id : branches_) {
      const auto* b = dynamic_cast<const LogicBranch*>(world_.Get(id));
      if (b && !b->Removed() && b->State())
        oneTrue = true;
      else
        oneFalse = true;
    }
    if (oneTrue && !oneFalse) {
      if (lastState_ != AllTrue) {
        FireOutput("OnAllTrue", Variant::Void(), activator, Id());
        lastState_ = AllTrue;
      }
    } else if (oneFalse && !oneTrue) {
      if (lastState_ != AllFalse) {
        FireOutput("OnAllFalse", Variant::Void(), activator, Id());
        lastState_ = AllFalse;
      }
    } else if (lastState_ != Mixed) {
      FireOutput("OnMixed", Variant::Void(), activator, Id());
      lastState_ = Mixed;
    }
  }

  std::vector<int> branches_;
  int lastState_ = 0;
};

// env_global (CEnvGlobal): the game's global state by name; the table outlives a
// level change (the game keeps it), so a state set on one map is read on the next
class EnvGlobal : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    name_ = Key("globalstate");
    if (name_.empty()) {
      world_.Remove(Id());
      return;
    }
    GlobalStateTable& g = world_.Globals();
    const int counter = KeyInt("counter");
    // SF_GLOBAL_SET: store the initial state now (Source does nothing when the
    // name is already in the table)
    if (HasSpawnFlag(kEnvGlobalSet)) {
      if (!g.InTable(name_)) g.Add(name_, (GlobalState)KeyInt("initialstate"));
      if (counter != 0) g.SetCounter(name_, counter);
    }
  }

  // "Counter" is the class's output; the key "counter" is the initial counter
  bool IsOutputKey(const std::string& key) const override {
    return Entity::IsOutputKey(key) || key == "Counter";
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value, int) override {
    GlobalStateTable& g = world_.Globals();
    if (Is(input, "TurnOn")) {
      AddIfMissing(g);
      g.SetState(name_, GlobalState::On);
    } else if (Is(input, "TurnOff")) {
      AddIfMissing(g);
      g.SetState(name_, GlobalState::Off);
    } else if (Is(input, "Remove")) {
      AddIfMissing(g);
      g.SetState(name_, GlobalState::Dead);
    } else if (Is(input, "Toggle")) {
      const GlobalState s = g.State(name_);
      if (s == GlobalState::On) {
        AddIfMissing(g);
        g.SetState(name_, GlobalState::Off);
      } else if (s == GlobalState::Off) {
        AddIfMissing(g);
        g.SetState(name_, GlobalState::On);
      }
      // a DEAD (or unset) state does not toggle
    } else if (Is(input, "SetCounter")) {
      AddIfMissing(g);
      g.SetCounter(name_, value.AsInt());
    } else if (Is(input, "AddToCounter")) {
      AddIfMissing(g);
      g.AddToCounter(name_, value.AsInt());
    } else if (Is(input, "GetCounter")) {
      AddIfMissing(g);
      FireOutput("Counter", Variant::Int(g.Counter(name_)), activator, caller);
    } else {
      return false;
    }
    return true;
  }

 private:
  void AddIfMissing(GlobalStateTable& g) const {
    if (!g.InTable(name_)) g.Add(name_, GlobalState::On);
  }

  std::string name_;
};

// logic_collision_pair (CLogicCollisionPair): the game disables or enables the
// collisions between two physics objects (by targetname; "world" is the world)
class LogicCollisionPair : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    attach1_ = Key("attach1");
    attach2_ = Key("attach2");
    disabled_ = KeyInt("startdisabled") != 0;
  }

  void Activate(double) override {
    if (disabled_) SetCollisions(false);
  }

  bool AcceptInput(const std::string& input, int, int, const Variant&, int) override {
    if (Is(input, "DisableCollisions")) {
      disabled_ = true;
      SetCollisions(false);
    } else if (Is(input, "EnableCollisions")) {
      disabled_ = false;
      SetCollisions(true);
    } else {
      return false;
    }
    return true;
  }

 private:
  void SetCollisions(bool enable) { world_.SetCollisionPair(attach1_, attach2_, enable); }

  std::string attach1_, attach2_;
  bool disabled_ = false;
};

// ------------------------------------------------------------ point_template --
// CPointTemplate: at the end of the map's spawn it takes the map data of the
// entities its Template01..16 name, fixes up the I/O between those entities
// (target names get a "&0000" marker that every instance replaces with its own
// number) and removes the template entities. ForceSpawn creates one instance at
// the template's origin (OnEntitySpawned). Facts: point_template.cpp,
// TemplateEntities.cpp, mapentities.cpp.
class PointTemplate : public Entity {
 public:
  using Entity::Entity;

  // the marker Source appends to a name that an instance must keep unique
  static constexpr const char* kMarker = "&0000";
  static constexpr int kMaxTemplates = 16;

  void PostSpawn() override {
    templateOrigin_ = ParseVecKey(Key("origin"));
    templateAngles_ = ParseVecKey(Key("angles"));
    allowFixup_ = !HasSpawnFlag(0x0002);  // SF_POINTTEMPLATE_PRESERVE_NAMES
    const bool removeTemplates = !HasSpawnFlag(0x0001);

    for (int i = 0; i < kMaxTemplates; i++) {
      const std::string name = Key(NumberedKey("Template", i));
      if (name.empty()) continue;
      const std::vector<int> ids = world_.FindAllByName(name);
      if (ids.empty()) {
        world_.Log("point_template: no entity named " + name + " (template " + NumberedKey("Template", i) + ")");
        continue;
      }
      for (int id : ids) {
        Entity* e = world_.Get(id);
        if (!e) continue;
        Template tmpl;
        tmpl.className = e->ClassName();
        tmpl.keys = e->RawKeys();
        const Transform entityWorld =
            MakeTransform(ParseVecKey(RawKey(tmpl.keys, "origin")), ParseVecKey(RawKey(tmpl.keys, "angles")));
        tmpl.local = Multiply(Inverse(MakeTransform(templateOrigin_, templateAngles_)), entityWorld);
        templates_.push_back(std::move(tmpl));
        if (removeTemplates) world_.Remove(id);
      }
    }
    if (allowFixup_) FixupNames();
  }

  bool AcceptInput(const std::string& input, int, int, const Variant&, int) override {
    if (!Is(input, "ForceSpawn")) return false;
    if (CreateInstance(templateOrigin_, templateAngles_).empty()) return true;
    FireOutput("OnEntitySpawned", Variant::Void(), Id(), Id());
    return true;
  }

  // CPointTemplate::CreateInstance: one copy of every template at the new
  // origin and angles; the copies are activated after all of them exist
  std::vector<int> CreateInstance(const Vec3& origin, const Vec3& angles) {
    std::vector<int> ids;
    if (templates_.empty()) return ids;
    char fixup[16];
    std::snprintf(fixup, sizeof fixup, "&%04d", world_.NextTemplateInstance() % 10000);
    const Transform newTemplate = MakeTransform(origin, angles);
    ids.reserve(templates_.size());
    for (const Template& tmpl : templates_) {
      std::vector<std::pair<std::string, std::string>> keys = tmpl.keys;
      for (auto& [key, value] : keys) {
        (void)key;
        if (allowFixup_) ReplaceAll(value, kMarker, fixup);
      }
      const Transform world = Multiply(newTemplate, tmpl.local);
      SetRawKey(keys, "origin", FormatVec(world.t));
      SetRawKey(keys, "angles", FormatVec(TransformAngles(world)));
      ids.push_back(world_.Spawn(tmpl.className, keys));
    }
    for (int id : ids) world_.ActivateEntity(id);
    return ids;
  }

  size_t TemplateCount() const { return templates_.size(); }

 private:
  struct Template {
    std::string className;
    std::vector<std::pair<std::string, std::string>> keys;
    Transform local;  // the entity's frame in the template's frame
  };

  static std::string RawKey(const std::vector<std::pair<std::string, std::string>>& keys, const std::string& key) {
    for (const auto& [k, v] : keys)
      if (Is(k, key.c_str())) return v;
    return std::string();
  }

  static void SetRawKey(std::vector<std::pair<std::string, std::string>>& keys, const std::string& key,
                        const std::string& value) {
    for (auto& [k, v] : keys)
      if (Is(k, key.c_str())) {
        v = value;
        return;
      }
    keys.emplace_back(key, value);
  }

  static void ReplaceAll(std::string& text, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    for (size_t p = text.find(from); p != std::string::npos; p = text.find(from, p + to.size()))
      text.replace(p, from.size(), to);
  }

  // Templates_ReconnectIOForGroup: a reference to a name of the group (the whole
  // value, or the target before the first comma/ESC) gets the marker; a name that
  // is referenced anywhere also gets the marker in its own targetname
  void FixupNames() {
    std::set<std::string> group;  // lower-case names
    for (const Template& t : templates_) {
      const std::string n = RawKey(t.keys, "targetname");
      if (!n.empty()) group.insert(ToLower(n));
    }
    if (group.empty()) return;
    std::set<std::string> referenced;
    for (Template& t : templates_) {
      for (auto& [key, value] : t.keys) {
        if (Is(key, "targetname")) continue;
        const size_t esc = value.find('\x1b');
        const size_t comma = value.find(',');
        size_t delim = std::string::npos;
        if (esc != std::string::npos) delim = esc;
        else if (comma != std::string::npos) delim = comma;
        const std::string head = value.substr(0, delim);
        if (!group.count(ToLower(head))) continue;
        value.insert(delim == std::string::npos ? value.size() : delim, kMarker);
        referenced.insert(ToLower(head));
      }
    }
    for (Template& t : templates_)
      for (auto& [key, value] : t.keys)
        if (Is(key, "targetname") && referenced.count(ToLower(value))) value += kMarker;
  }

  std::vector<Template> templates_;
  Vec3 templateOrigin_, templateAngles_;
  bool allowFixup_ = true;
};

// ----------------------------------------------------------- env_entity_maker --
// CEnvEntityMaker: spawns instances of a point_template at its own origin (or at
// a named entity's), optionally pushing the copies, and refusing to spawn while
// its last instance blocks the place or the player looks at it.
class EnvEntityMaker : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    templateName_ = Key("EntityTemplate");
    origin_ = ParseVecKey(Key("origin"));
    angles_ = ParseVecKey(Key("angles"));
    postDirection_ = ParseVecKey(Key("PostSpawnDirection"));
    postVariance_ = KeyFloat("PostSpawnDirectionVariance");
    postSpeed_ = KeyFloat("PostSpawnSpeed");
    postInheritAngles_ = KeyInt("PostSpawnInheritAngles") != 0;
    current_ = kNoEntity;
  }

  void Activate(double now) override {
    if (templateName_.empty()) {
      world_.Log("env_entity_maker: no EntityTemplate key");
      world_.Remove(Id());
      return;
    }
    // Source spawns at Activate with SF_ENTMAKER_AUTOSPAWN; the first think is
    // immediate so the game has its physics world up (it is built after the
    // entity I/O in this engine)
    if (HasSpawnFlag(kMakerAutoSpawn)) SetNextThink(now);
  }

  void Think(double now) override {
    SetNextThink(now + 0.5);  // CheckSpawnThink
    if (current_ != kNoEntity && HasSpawnFlag(kMakerWaitForDestruction)) {
      const Entity* e = world_.Get(current_);
      if (e && !e->Removed()) return;
    }
    if (!HasRoom()) return;
    SpawnEntity(origin_, angles_);
  }

  bool AcceptInput(const std::string& input, int, int, const Variant& value, int) override {
    if (Is(input, "ForceSpawn")) {
      if (!FindTemplate()) return true;
      if (!HasRoom()) {
        FireOutput("OnEntityFailedSpawn", Variant::Void(), Id(), Id());
        return true;
      }
      SpawnEntity(origin_, angles_);
      return true;
    }
    if (Is(input, "ForceSpawnAtEntityOrigin")) {
      const int id = world_.FindByName(value.AsString());
      Entity* e = world_.Get(id);
      if (!e) return true;
      if (!FindTemplate()) return true;
      SpawnEntity(ParseVecKey(e->Key("origin")), ParseVecKey(e->Key("angles")));
      return true;
    }
    return false;
  }

 private:
  static constexpr int kMakerAutoSpawn = 0x0001;            // SF_ENTMAKER_AUTOSPAWN
  static constexpr int kMakerWaitForDestruction = 0x0002;   // SF_ENTMAKER_WAITFORDESTRUCTION
  static constexpr int kMakerIgnoreFacing = 0x0004;         // SF_ENTMAKER_IGNOREFACING
  static constexpr int kMakerCheckForSpace = 0x0008;        // SF_ENTMAKER_CHECK_FOR_SPACE
  static constexpr int kMakerCheckPlayerLooking = 0x0010;   // SF_ENTMAKER_CHECK_PLAYER_LOOKING

  PointTemplate* FindTemplate() const {
    Entity* e = world_.Get(world_.FindByName(templateName_));
    PointTemplate* t = dynamic_cast<PointTemplate*>(e);
    if (!t) world_.Log("env_entity_maker: failed to find template " + templateName_);
    return t;
  }

  // HasRoomToSpawn without physics: the last instance still standing in the
  // maker's place counts as the blocker (Source's trace finds it)
  bool HasRoom() const {
    if (!HasSpawnFlag(kMakerCheckForSpace)) return true;
    if (current_ == kNoEntity) return true;
    const Entity* e = world_.Get(current_);
    return !e || e->Removed();
  }

  void SpawnEntity(const Vec3& origin, const Vec3& angles) {
    PointTemplate* t = FindTemplate();
    if (!t) return;
    const std::vector<int> ids = t->CreateInstance(origin, angles);
    if (ids.empty()) return;
    current_ = ids.front();
    FireOutput("OnEntitySpawned", Variant::Void(), Id(), Id());
    if (postSpeed_ == 0.f) return;
    // the same spray CEnvEntityMaker::SpawnEntity makes: forward with random
    // deviations along the forward, right and up axes
    Vec3 dirAngles = postDirection_;
    if (postInheritAngles_) dirAngles = dirAngles + angles;
    const Transform m = MakeTransform(Vec3(), dirAngles);
    const Vec3 forward(m.m[0][0], m.m[1][0], m.m[2][0]);
    const Vec3 right(m.m[0][1], m.m[1][1], m.m[2][1]);
    const Vec3 up(m.m[0][2], m.m[1][2], m.m[2][2]);
    for (int id : ids) {
      Vec3 v = forward + right * (world_.RandomFloat(-1.f, 1.f) * postVariance_) +
               forward * (world_.RandomFloat(-1.f, 1.f) * postVariance_) +
               up * (world_.RandomFloat(-1.f, 1.f) * postVariance_);
      const float len = v.Length();
      if (len > 1e-4f) v = v * (postSpeed_ / len);
      if (Entity* e = world_.Get(id)) {
        e->ApplyVelocity(v);
        if (e->UserData()) world_.NotifyApplyVelocity(id, e->UserData(), v);
      }
    }
  }

  std::string templateName_;
  Vec3 origin_, angles_;
  Vec3 postDirection_;
  float postVariance_ = 0.f, postSpeed_ = 0.f;
  bool postInheritAngles_ = false;
  int current_ = kNoEntity;
};

// the filters (CBaseFilter): filter_base, filter_activator_name, filter_activator_class,
// filter_activator_team, filter_activator_mass_greater, filter_damage_type, filter_multi.
// "Negated" turns the answer around; TestActivator fires OnPass or OnFail.
class BaseFilter : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override { negated_ = KeyInt("Negated") != 0; }

  bool PassesFilter(int caller, int entity) const override {
    const bool r = PassesFilterImpl(caller, entity);
    return negated_ ? !r : r;
  }

  bool PassesDamageFilter(int damageType) const override {
    const bool r = PassesDamageFilterImpl(damageType);
    return negated_ ? !r : r;
  }

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant&, int) override {
    if (!Is(input, "TestActivator")) return false;
    if (PassesFilter(caller, activator))
      FireOutput("OnPass", Variant::Void(), activator, Id());
    else
      FireOutput("OnFail", Variant::Void(), activator, Id());
    return true;
  }

  void SaveFields(xs::datamap::FieldBlock& out) const override {
    Entity::SaveFields(out);
    out.SetBool("filter_negated", negated_);
  }
  bool RestoreFields(const xs::datamap::FieldBlock& in) override {
    if (!Entity::RestoreFields(in)) return false;
    negated_ = in.Bool("filter_negated");
    return true;
  }

 protected:
  virtual bool PassesFilterImpl(int caller, int entity) const {
    (void)caller;
    (void)entity;
    return true;
  }
  virtual bool PassesDamageFilterImpl(int damageType) const {
    (void)damageType;
    // CBaseFilter::PassesDamageFilterImpl tests the attacker against the entity
    // filter; the world has no attacker here, so a filter without a damage test
    // passes
    return true;
  }

  // the target of the test (an entity the world knows)
  const Entity* Target(int entity) const { return world_.Get(entity); }

 private:
  bool negated_ = false;
};

class FilterName : public BaseFilter {
 public:
  using BaseFilter::BaseFilter;

 protected:
  bool PassesFilterImpl(int, int entity) const override {
    const Entity* e = Target(entity);
    if (!e) return false;
    const std::string name = Key("filtername");
    // GetEntityName for the player is not "!player"
    if (name == "!player") return entity == world_.PlayerId();
    return NameMatches(name, e->Name());
  }
};

class FilterClass : public BaseFilter {
 public:
  using BaseFilter::BaseFilter;

 protected:
  bool PassesFilterImpl(int, int entity) const override {
    const Entity* e = Target(entity);
    return e && EqualsNoCase(Key("filterclass"), e->ClassName());
  }
};

class FilterTeam : public BaseFilter {
 public:
  using BaseFilter::BaseFilter;

 protected:
  bool PassesFilterImpl(int, int entity) const override {
    return Target(entity) && world_.EntityTeam(entity) == KeyInt("filterteam");
  }
};

class FilterMassGreater : public BaseFilter {
 public:
  using BaseFilter::BaseFilter;

 protected:
  bool PassesFilterImpl(int, int entity) const override {
    if (!Target(entity)) return false;
    // no physics object: the filter fails (Source)
    return world_.EntityMass(entity) > KeyFloat("filtermass");
  }
};

class FilterDamageType : public BaseFilter {
 public:
  using BaseFilter::BaseFilter;

 protected:
  // a damage filter compares damage types, it does not test entities
  bool PassesFilterImpl(int, int) const override { return true; }
  bool PassesDamageFilterImpl(int damageType) const override {
    return damageType == KeyInt("damagetype");
  }
};

// filter_multi: FilterType 0 = every filter must pass (AND), 1 = any (OR)
class FilterMultiple : public BaseFilter {
 public:
  using BaseFilter::BaseFilter;

 protected:
  bool PassesFilterImpl(int caller, int entity) const override {
    bool any = false;
    for (int i = 0; i < kMaxFilters; i++) {
      const std::string name = Key(NumberedKey("Filter", i));
      if (name.empty()) continue;
      const int id = world_.FindByName(name);
      if (id == kNoEntity) continue;  // Source keeps only the filters it found
      const Entity* filter = world_.Get(id);
      const bool pass = filter->PassesFilter(caller, entity);
      if (KeyInt("FilterType") == 0 && !pass) return false;  // AND
      if (KeyInt("FilterType") != 0 && pass) any = true;     // OR
    }
    return KeyInt("FilterType") == 0 ? true : any;
  }

  bool PassesDamageFilterImpl(int damageType) const override {
    bool any = false;
    for (int i = 0; i < kMaxFilters; i++) {
      const std::string name = Key(NumberedKey("Filter", i));
      if (name.empty()) continue;
      const int id = world_.FindByName(name);
      if (id == kNoEntity) continue;
      const bool pass = world_.Get(id)->PassesDamageFilter(damageType);
      if (KeyInt("FilterType") == 0 && !pass) return false;
      if (KeyInt("FilterType") != 0 && pass) any = true;
    }
    return KeyInt("FilterType") == 0 ? true : any;
  }
};

// multisource (CMultiSource, SDK logicentities.cpp:1107-1291): collects every
// entity whose "target" is our targetname and fires OnTrigger once each of them
// has used us. A Use toggles that member; the optional globalstate must be ON.
// Facts checked there; the implementation here is ours.
class MultiSource : public Entity {
 public:
  using Entity::Entity;

  void Spawn() override {
    initializing_ = true;
    SetNextThink(world_.Now() + 0.1f);  // CMultiSource::Spawn's Register think
  }

  void Think(double) override { Register(); }

  bool AcceptInput(const std::string&, int activator, int caller, const Variant&, int) override {
    // Source's CMultiSource::Use accepts every USE_TYPE and toggles the member
    // (the CONSIDER comment there notes ON/OFF are not distinguished).
    if (initializing_) return true;
    size_t idx = 0;
    while (idx < members_.size() && members_[idx] != caller) idx++;
    if (idx == members_.size()) {
      world_.Log("MultiSrc: Used by non member " + std::to_string(caller));
      return true;
    }
    triggered_[idx] ^= 1;
    if (IsTriggered())
      FireOutput("OnTrigger", Variant::Void(), activator, Id());
    return true;
  }

 private:
  void Register() {
    const std::string name = ToLower(Name());
    members_.clear();
    triggered_.clear();
    for (size_t i = 0; i < world_.Count(); i++) {
      const Entity* e = world_.Get((int)i);
      if (!e || e->Removed()) continue;
      if (ToLower(e->Key("target")) != name) continue;
      if (members_.size() >= 32) break;  // MS_MAX_TARGETS
      members_.push_back((int)i);
      triggered_.push_back(0);
    }
    initializing_ = false;
  }

  bool IsTriggered() const {
    if (initializing_) return false;
    for (int bit : triggered_)
      if (bit == 0) return false;
    const std::string global = Key("globalstate");
    if (!global.empty() && world_.Globals().State(global) != GlobalState::On)
      return false;
    return true;
  }

  std::vector<int> members_;
  std::vector<int> triggered_;
  bool initializing_ = true;
};

}  // namespace

// logic_choreographed_scene: the map's "Start"/"StartQueued" input asks the
// game's text-VCD player to play the keyfield SceneFile. The full actor/flex
// graph is the scene player's job; this entity supplies the map trigger.
class LogicChoreographedScene : public Entity {
 public:
  using Entity::Entity;

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant& value,
                   int) override {
    if (Is(input, "Start") || Is(input, "StartQueued")) {
      const std::string file = !value.s.empty() ? value.s : Key("SceneFile");
      world_.StartScene(Id(), file);
      FireOutput("OnStart", Variant::Void(), activator, caller);
      return true;
    }
    if (Is(input, "Cancel")) return true;  // the host owns the active scene
    return false;
  }
};

// game_text: the map's title/message entity. Display sends its keyfields to
// the HUD host; the message stays in the map's keys (Source's m_iszMessage).
class GameText : public Entity {
 public:
  using Entity::Entity;

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant&,
                   int) override {
    if (!Is(input, "Display")) return false;
    GameTextParams p;
    p.message = Key("message");
    p.channel = KeyInt("channel", 0);
    p.x = KeyFloat("x", -1.f);
    p.y = KeyFloat("y", -1.f);
    p.effect = KeyInt("effect", 0);
    p.fadein = KeyFloat("fadein", 0.5f);
    p.fadeout = KeyFloat("fadeout", 0.5f);
    p.holdtime = KeyFloat("holdtime", 1.2f);
    p.fxtime = KeyFloat("fxtime", 0.25f);
    const ColorBytes c1 = ParseColorKey(Key("color"), ColorBytes{255, 255, 255, 255});
    const ColorBytes c2 = ParseColorKey(Key("color2"), ColorBytes{255, 255, 255, 255});
    p.r1 = c1.r; p.g1 = c1.g; p.b1 = c1.b; p.a1 = c1.a;
    p.r2 = c2.r; p.g2 = c2.g; p.b2 = c2.b; p.a2 = c2.a;
    world_.ShowGameText(p);
    (void)activator;
    (void)caller;
    return true;
  }
};

// env_fade: Fade starts a screen fade with the entity's colour, duration and
// hold time. The spawnflags are Source's SF_FADE_*: 1 fade in, 2 modulate,
// 4 only the activator, 8 stay at the faded state.
class EnvFade : public Entity {
 public:
  using Entity::Entity;

  bool AcceptInput(const std::string& input, int activator, int caller, const Variant&,
                   int) override {
    if (!Is(input, "Fade")) return false;
    ScreenFadeParams p;
    p.duration = KeyFloat("duration", 2.f);
    p.holdtime = KeyFloat("holdtime", 0.f);
    const ColorBytes c = ParseColorKey(Key("rendercolor"), ColorBytes{0, 0, 0, 255});
    p.r = c.r; p.g = c.g; p.b = c.b;
    p.a = (unsigned char)std::clamp(KeyInt("renderamt", c.a), 0, 255);
    const int flags = SpawnFlags();
    p.fadeIn = (flags & 0x1) != 0;
    p.modulate = (flags & 0x2) != 0;
    p.onlyOne = (flags & 0x4) != 0;
    p.stayOut = (flags & 0x8) != 0;
    world_.StartScreenFade(p);
    FireOutput("OnBeginFade", Variant::Void(), activator, caller);
    return true;
  }
};

void RegisterLogicEntities(EntityWorld& world) {
  world.Register("game_text", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<GameText>(w, id, c);
  });
  world.Register("env_fade", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<EnvFade>(w, id, c);
  });
  world.Register("logic_choreographed_scene",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<LogicChoreographedScene>(w, id, c);
                 });
  world.Register("logic_auto", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<LogicAuto>(w, id, c);
  });
  world.Register("logic_relay", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<LogicRelay>(w, id, c);
  });
  world.Register("logic_timer", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<LogicTimer>(w, id, c);
  });
  world.Register("math_counter", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<MathCounter>(w, id, c);
  });
  world.Register("math_remap", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<MathRemap>(w, id, c);
  });
  world.Register("logic_compare", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<LogicCompare>(w, id, c);
  });
  world.Register("logic_case", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<LogicCase>(w, id, c);
  });
  world.Register("logic_branch", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<LogicBranch>(w, id, c);
  });
  world.Register("logic_branch_listener",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<LogicBranchListener>(w, id, c);
                 });
  world.Register("env_global", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<EnvGlobal>(w, id, c);
  });
  world.Register("multisource", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<MultiSource>(w, id, c);
  });
  world.Register("point_template", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<PointTemplate>(w, id, c);
  });
  world.Register("env_entity_maker", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<EnvEntityMaker>(w, id, c);
  });
  world.Register("logic_collision_pair",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<LogicCollisionPair>(w, id, c);
                 });
  world.Register("filter_base", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<BaseFilter>(w, id, c);
  });
  world.Register("filter_activator_name",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<FilterName>(w, id, c);
                 });
  world.Register("filter_activator_class",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<FilterClass>(w, id, c);
                 });
  world.Register("filter_activator_team",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<FilterTeam>(w, id, c);
                 });
  world.Register("filter_activator_mass_greater",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<FilterMassGreater>(w, id, c);
                 });
  world.Register("filter_damage_type",
                 [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
                   return std::make_unique<FilterDamageType>(w, id, c);
                 });
  world.Register("filter_multi", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<FilterMultiple>(w, id, c);
  });
  world.Register("trigger_multiple", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<TriggerMultiple>(w, id, c, false);
  });
  world.Register("trigger_once", [](EntityWorld& w, int id, const std::string& c) -> std::unique_ptr<Entity> {
    return std::make_unique<TriggerMultiple>(w, id, c, true);
  });
}

}  // namespace xs::io
