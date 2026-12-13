// xs_demo: a clean-room text-VCD (choreo scene) parser and playback clock.
// Source's .vcd text form (what the SDK calls "Choreo version 1") is a token
// stream of top-level events and actors/channels with events. This module
// reads type/name/time/param blocks, keeps the actor/channel, and emits due
// events from a scene clock for dialogue/gesture playback. Binary bvcd files
// are rejected (the shipped content has no text scenes in this tree).
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace xs::demo {

struct SceneEvent {
  std::string type;    // speak, expression, gesture, moveto, sequence, ...
  std::string name;
  std::string param;
  std::string param2;
  std::string param3;
  std::string actor;
  std::string channel;
  float start = 0.f;
  float end = 1.f;
  bool fired = false;
};

struct SceneActor {
  std::string name;
  std::vector<std::string> channels;
};

// the actor's live choreo state: the active gesture/expression/sequence and
// the flex/phoneme weights. Source's CBaseFlex applies the scene events to its
// flex controllers; this is the data side of that.
struct ActorState {
  std::string name;
  std::string gesture;
  std::string expression;
  std::string sequence;
  std::string lookAt;
  bool speaking = false;
  std::map<std::string, float> flex;
};

struct Scene {
  std::string mapName;
  int fps = 30;
  std::vector<SceneActor> actors;
  std::vector<SceneEvent> events;
  float duration = 0.f;
};

class SceneTokenizer {
 public:
  explicit SceneTokenizer(const std::string& text) : text_(text) {}
  bool Next(std::string& out) {
    out.clear();
    while (i_ < text_.size()) {
      const char c = text_[i_];
      if (std::isspace((unsigned char)c)) { i_++; continue; }
      if (c == '/' && i_ + 1 < text_.size() && text_[i_ + 1] == '/') {
        while (i_ < text_.size() && text_[i_] != '\n') i_++;
        continue;
      }
      break;
    }
    if (i_ >= text_.size()) return false;
    if (text_[i_] == '{' || text_[i_] == '}') {
      out.push_back(text_[i_++]);
      return true;
    }
    if (text_[i_] == '"') {
      i_++;
      while (i_ < text_.size() && text_[i_] != '"') {
        if (text_[i_] == '\\' && i_ + 1 < text_.size()) i_++;
        out.push_back(text_[i_++]);
      }
      if (i_ < text_.size()) i_++;
      return true;
    }
    while (i_ < text_.size() && !std::isspace((unsigned char)text_[i_]) &&
           text_[i_] != '{' && text_[i_] != '}')
      out.push_back(text_[i_++]);
    return !out.empty();
  }

 private:
  const std::string& text_;
  size_t i_ = 0;
};

inline bool SceneNumber(const std::string& s, float& v) {
  if (s.empty()) return false;
  char* end = nullptr;
  v = (float)std::strtod(s.c_str(), &end);
  return end && *end == 0;
}

// parse a text VCD into Scene. Unknown event parameters are skipped, so newer
// authoring tools do not make the file unusable.
inline bool ParseScene(const std::string& text, Scene& scene) {
  scene = Scene{};
  SceneTokenizer t(text);
  std::vector<std::string> tokens;
  std::string s;
  while (t.Next(s)) tokens.push_back(s);
  size_t i = 0;
  auto next = [&](std::string& out) { if (i >= tokens.size()) return false; out = tokens[i++]; return true; };
  auto skipBlock = [&]() {
    int depth = 1;
    std::string x;
    while (depth > 0 && next(x)) {
      if (x == "{") depth++;
      else if (x == "}") depth--;
    }
  };
  auto parseEvent = [&](const std::string& actor, const std::string& channel) {
    SceneEvent e;
    e.actor = actor;
    e.channel = channel;
    if (!next(e.type) || !next(e.name)) return;
    std::string brace;
    if (!next(brace) || brace != "{") return;
    while (next(s)) {
      if (s == "}") break;
      if (s == "time") {
        std::string a;
        if (!next(a)) break;
        SceneNumber(a, e.start);
        const std::string save = tokens.size() > i ? tokens[i] : std::string();
        if (!save.empty() && save != "}" && save != "param" && SceneNumber(save, e.end)) i++;
        else e.end = e.start + 1.f;
      } else if (s == "param" || s == "param2" || s == "param3") {
        std::string v;
        if (!next(v)) break;
        if (s == "param") e.param = v;
        else if (s == "param2") e.param2 = v;
        else e.param3 = v;
      } else if (s == "tags") {
        std::string b;
        if (next(b) && b == "{") skipBlock();
      } else if (s == "pitch" || s == "yaw" || s == "loopcount" || s == "active" ||
                 s == "distancetotarget") {
        std::string v;
        next(v);
      } else if (s == "ramp") {
        // up to three optional numbers
        for (int k = 0; k < 3; k++) {
          if (i >= tokens.size()) break;
          float v = 0.f;
          if (!SceneNumber(tokens[i], v)) break;
          i++;
        }
      }
    }
    e.end = std::max(e.start + 0.01f, e.end);
    scene.duration = std::max(scene.duration, e.end);
    scene.events.push_back(std::move(e));
  };
  auto parseChannel = [&](const std::string& actor, std::string& channelName) {
    if (!next(channelName)) return;
    std::string b;
    if (!next(b) || b != "{") return;
    while (next(s)) {
      if (s == "}") break;
      if (s == "event") parseEvent(actor, channelName);
      else if (s == "active") { std::string v; next(v); }
      else { std::string v; next(v); }
    }
  };
  auto parseActor = [&]() {
    SceneActor a;
    if (!next(a.name)) return;
    std::string b;
    if (!next(b) || b != "{") return;
    while (next(s)) {
      if (s == "}") break;
      if (s == "channel") {
        std::string cn;
        parseChannel(a.name, cn);
        a.channels.push_back(cn);
      } else if (s == "faceposermodel") {
        std::string v; next(v);
      } else if (s == "active") {
        std::string v; next(v);
      } else {
        std::string v; next(v);
      }
    }
    scene.actors.push_back(std::move(a));
  };
  while (next(s)) {
    if (s == "event") parseEvent("", "");
    else if (s == "actor") parseActor();
    else if (s == "mapname") next(scene.mapName);
    else if (s == "fps") { std::string v; next(v); scene.fps = std::atoi(v.c_str()); }
    else if (s == "snap" || s == "ignorephonemes") { std::string v; next(v); }
    else if (s == "scale") { std::string b; if (next(b) && b == "{") skipBlock(); }
    else { std::string v; next(v); }
  }
  std::sort(scene.events.begin(), scene.events.end(),
            [](const SceneEvent& a, const SceneEvent& b) { return a.start < b.start; });
  return true;
}

// a dialogue line in the per-speaker queue. A speaker has one active line;
// different speakers overlap. A new line interrupts when it is flagged or has
// a higher priority, otherwise it waits behind the active one.
struct DialogueLine {
  std::string speaker;
  std::string sentence;
  float duration = 1.0f;
  int priority = 0;
  bool interrupt = false;
  double start = 0.0;
  double end = 0.0;
  bool active = false;
};

class DialogueQueue {
 public:
  void Enqueue(DialogueLine line, double now) {
    line.start = now;
    line.end = now + std::max(0.05f, line.duration);
    line.active = true;
    auto it = active_.find(line.speaker);
    if (it == active_.end() || !it->second.active) {
      pendingStarts_.push_back(line);
      active_[line.speaker] = std::move(line);
      return;
    }
    if (line.interrupt || line.priority > it->second.priority) {
      pendingStarts_.push_back(line);
      active_[line.speaker] = std::move(line);
    } else {
      pending_[line.speaker].push_back(std::move(line));
    }
  }

  // expire finished lines, then start the next queued line per speaker
  std::vector<DialogueLine> Tick(double now) {
    std::vector<DialogueLine> started = std::move(pendingStarts_);
    pendingStarts_.clear();
    for (auto it = active_.begin(); it != active_.end();) {
      if (now < it->second.end) { ++it; continue; }
      auto q = pending_.find(it->first);
      if (q != pending_.end() && !q->second.empty()) {
        DialogueLine next = std::move(q->second.front());
        q->second.pop_front();
        next.start = now;
        next.end = now + std::max(0.05f, next.duration);
        next.active = true;
        it->second = next;
        started.push_back(next);
        ++it;
      } else {
        if (q != pending_.end()) pending_.erase(q);
        it = active_.erase(it);
      }
    }
    return started;
  }

  void Clear() { active_.clear(); pending_.clear(); pendingStarts_.clear(); }
  bool Speaking(const std::string& speaker) const {
    auto it = active_.find(speaker);
    return it != active_.end() && it->second.active;
  }
  int Queued(const std::string& speaker) const {
    auto it = pending_.find(speaker);
    return it == pending_.end() ? 0 : (int)it->second.size();
  }
  const std::map<std::string, DialogueLine>& Active() const { return active_; }

 private:
  std::map<std::string, DialogueLine> active_;
  std::map<std::string, std::deque<DialogueLine>> pending_;
  std::vector<DialogueLine> pendingStarts_;
};

// Binary VCD ("bvcd", version 4) as written by CChoreoScene::SaveToBinaryBuffer.
// String fields are 16-bit IDs into the game's scene string pool; the caller
// supplies the pool. This mirrors the SDK's field order: header, top events,
// actors/channels/events, scene ramp, ignore-phonemes flag.
class BinaryReader {
 public:
  explicit BinaryReader(const std::vector<uint8_t>& b) : b_(b) {}
  bool ok() const { return ok_; }
  uint8_t u8() { if (p_ + 1 > b_.size()) { ok_ = false; return 0; } return b_[p_++]; }
  uint16_t u16() {
    if (p_ + 2 > b_.size()) { ok_ = false; return 0; }
    const uint16_t v = (uint16_t)(b_[p_] | (b_[p_ + 1] << 8)); p_ += 2; return v;
  }
  uint32_t u32() {
    if (p_ + 4 > b_.size()) { ok_ = false; return 0; }
    const uint32_t v = (uint32_t)b_[p_] | ((uint32_t)b_[p_ + 1] << 8) | ((uint32_t)b_[p_ + 2] << 16) |
                       ((uint32_t)b_[p_ + 3] << 24);
    p_ += 4;
    return v;
  }
  int8_t i8() { return (int8_t)u8(); }
  int16_t i16() { return (int16_t)u16(); }
  float f32() {
    const uint32_t v = u32();
    float f;
    std::memcpy(&f, &v, sizeof f);
    return f;
  }
  bool tag() {
    if (p_ + 4 > b_.size()) { ok_ = false; return false; }
    if (!(b_[p_] == 'b' && b_[p_ + 1] == 'v' && b_[p_ + 2] == 'c' && b_[p_ + 3] == 'd')) return false;
    p_ += 4;
    return true;
  }
  bool skip(size_t n) { if (p_ + n > b_.size()) { ok_ = false; return false; } p_ += n; return true; }

 private:
  const std::vector<uint8_t>& b_;
  size_t p_ = 0;
  bool ok_ = true;
};

inline std::string BinaryString(const std::vector<std::string>& pool, int id) {
  return id >= 0 && (size_t)id < pool.size() ? pool[(size_t)id] : std::string();
}

inline bool ParseSceneBinary(const std::vector<uint8_t>& data, const std::vector<std::string>& pool,
                             Scene& scene, std::string* err = nullptr) {
  scene = Scene{};
  BinaryReader r(data);
  if (!r.tag()) { if (err) *err = "not a bvcd"; return false; }
  if (r.u8() != 4) { if (err) *err = "unsupported bvcd version"; return false; }
  (void)r.u32();  // text-version CRC
  auto readEvent = [&](const std::string& actor, const std::string& channel) -> bool {
    SceneEvent e;
    e.actor = actor;
    e.channel = channel;
    const int type = r.i8();
    static const char* const names[] = {"unspecified", "section", "expression", "lookat", "moveto",
                                        "speak", "gesture", "sequence", "face", "firetrigger",
                                        "flexanimation", "subscene", "loop", "interrupt",
                                        "stoppoint", "permitresponses", "generic"};
    e.type = type >= 0 && type < (int)(sizeof(names) / sizeof(names[0])) ? names[type] : "unspecified";
    e.name = BinaryString(pool, r.i16());
    e.start = r.f32();
    e.end = r.f32();
    e.param = BinaryString(pool, r.i16());
    e.param2 = BinaryString(pool, r.i16());
    e.param3 = BinaryString(pool, r.i16());
    // CCurveData ramp: u8 sample count, then float time + u8 value
    const uint8_t ramp = r.u8();
    for (uint8_t k = 0; k < ramp; k++) { (void)r.f32(); (void)r.u8(); }
    const uint8_t flags = r.u8();
    (void)flags;
    (void)r.f32();  // distance to target
    const uint8_t rel = r.u8();
    for (uint8_t k = 0; k < rel; k++) { (void)r.i16(); (void)r.u8(); }
    const uint8_t timing = r.u8();
    for (uint8_t k = 0; k < timing; k++) { (void)r.i16(); (void)r.u8(); }
    for (int t = 0; t < 2; t++) {  // PLAYBACK, ORIGINAL
      const uint8_t n = r.u8();
      for (uint8_t k = 0; k < n; k++) { (void)r.i16(); (void)r.u16(); }
    }
    if (type == 6) (void)r.f32();  // gesture sequence duration
    if (r.i8() == 1) { (void)r.i16(); (void)r.i16(); }  // relative tag/wav
    const uint8_t tracks = r.u8();
    for (uint8_t t = 0; t < tracks; t++) {
      (void)r.i16();  // flex controller name
      const uint8_t tf = r.u8();
      (void)r.f32(); (void)r.f32();
      const int16_t samples = r.i16();
      for (int s = 0; s < samples; s++) { (void)r.f32(); (void)r.u8(); (void)r.u16(); }
      if (tf & 2) {
        const int16_t combo = r.i16();
        for (int s = 0; s < combo; s++) { (void)r.f32(); (void)r.u8(); (void)r.u16(); }
      }
    }
    if (type == 12) (void)r.i8();  // loop count
    if (type == 5) {  // speak closecaption
      (void)r.i8();
      (void)r.i16();
      (void)r.i8();
    }
    e.end = std::max(e.start + 0.01f, e.end);
    scene.duration = std::max(scene.duration, e.end);
    scene.events.push_back(std::move(e));
    return r.ok();
  };
  const uint8_t topEvents = r.u8();
  for (uint8_t i = 0; i < topEvents; i++)
    if (!readEvent("", "")) { if (err) *err = "truncated top event"; return false; }
  const uint8_t actorCount = r.u8();
  for (uint8_t a = 0; a < actorCount; a++) {
    SceneActor actor;
    actor.name = BinaryString(pool, r.i16());
    const uint8_t channels = r.u8();
    for (uint8_t c = 0; c < channels; c++) {
      const std::string channel = BinaryString(pool, r.i16());
      actor.channels.push_back(channel);
      const uint8_t events = r.u8();
      for (uint8_t e = 0; e < events; e++)
        if (!readEvent(actor.name, channel)) { if (err) *err = "truncated actor event"; return false; }
      (void)r.i8();  // channel active
    }
    (void)r.i8();  // actor active
    scene.actors.push_back(std::move(actor));
  }
  const uint8_t sceneRamp = r.u8();
  for (uint8_t i = 0; i < sceneRamp; i++) { (void)r.f32(); (void)r.u8(); }
  (void)r.u8();  // ignore phonemes
  if (!r.ok()) { if (err) *err = "truncated bvcd"; return false; }
  std::sort(scene.events.begin(), scene.events.end(),
            [](const SceneEvent& a, const SceneEvent& b) { return a.start < b.start; });
  return true;
}

class ScenePlayer {
 public:
  void Start(Scene scene, double now) {
    scene_ = std::move(scene);
    start_ = now;
    running_ = true;
    actorStates_.clear();
    for (const SceneActor& a : scene_.actors) actorStates_.push_back(ActorState{a.name});
    if (actorStates_.empty()) actorStates_.push_back(ActorState{"scene"});
    for (SceneEvent& e : scene_.events) e.fired = false;
  }
  void Stop() { running_ = false; }
  bool Running() const { return running_; }
  const Scene& Current() const { return scene_; }
  const std::vector<ActorState>& Actors() const { return actorStates_; }
  ActorState* Actor(const std::string& name) {
    for (ActorState& a : actorStates_) if (a.name == name) return &a;
    return nullptr;
  }

  // all events whose start time was crossed since the previous tick; the
  // actor flex/gesture state is recomputed from the active event interval
  std::vector<SceneEvent> Tick(double now) {
    std::vector<SceneEvent> out;
    if (!running_) return out;
    const double t = now - start_;
    for (SceneEvent& e : scene_.events) {
      if (!e.fired && t >= e.start) {
        e.fired = true;
        out.push_back(e);
      }
    }
    UpdateActors((float)t);
    if (t > scene_.duration + 0.25) {
      running_ = false;
      for (ActorState& a : actorStates_) { a = ActorState{a.name}; }
    }
    return out;
  }

 private:
  void Apply(ActorState& a, const SceneEvent& e) {
    if (e.type == "speak") {
      a.speaking = true;
    } else if (e.type == "gesture") {
      a.gesture = e.param;
    } else if (e.type == "expression") {
      a.expression = e.param;
      a.flex[e.param] = e.param2.empty() ? 1.f : (float)std::atof(e.param2.c_str());
    } else if (e.type == "phoneme") {
      a.flex["phoneme:" + e.param] = e.param2.empty() ? 1.f : (float)std::atof(e.param2.c_str());
    } else if (e.type == "sequence") {
      a.sequence = e.param;
    } else if (e.type == "lookat") {
      a.lookAt = e.param;
    }
  }
  void UpdateActors(float t) {
    for (ActorState& a : actorStates_) {
      a.gesture.clear();
      a.expression.clear();
      a.sequence.clear();
      a.lookAt.clear();
      a.speaking = false;
      a.flex.clear();
    }
    for (const SceneEvent& e : scene_.events) {
      if (t < e.start || t > e.end) continue;
      if (e.actor.empty()) {
        for (ActorState& a : actorStates_) Apply(a, e);
      } else if (ActorState* a = Actor(e.actor)) {
        Apply(*a, e);
      }
    }
  }

  Scene scene_;
  std::vector<ActorState> actorStates_;
  double start_ = 0.0;
  bool running_ = false;
};

}  // namespace xs::demo
