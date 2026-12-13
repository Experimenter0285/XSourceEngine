// xs_demo: Source soundscapes. The game's scripts/soundscapes_manifest.txt
// lists the soundscape files; a map's env_soundscape entities pick the one
// that plays. Behaviour reproduced (сверено с c_soundscape.cpp и
// server soundscape.cpp, код свой):
//  - the active env_soundscape: the player within its radius (-1: anywhere)
//    with a clear line from the entity to the ear; a nearer visible one takes
//    over, the current one stays while it is in range and visible;
//  - "playlooping": a looping wave, ambient (no position) or at one of the
//    entity's position0..7 targets; "playrandom": a wave of rndwave every
//    "time" interval, ambient, at a position, or "random" (36 units around the
//    listener); "playsoundscape": a nested soundscape with its volume scale,
//    position offset and positionoverride / ambientpositionoverride;
//  - a change of soundscape crossfades the loops over soundscape_fadetime 3 s
//    (a loop the new one keeps is reused and fades to its new volume).
// "dsp" (the room effect) is read and kept for the DSP stage.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "xsource/audio.hpp"
#include "xsource/collision.hpp"
#include "xsource/entities.hpp"
#include "xsource/keyvalues.hpp"
#include "xsource/source_fs.hpp"
#include "xsource/xworld.hpp"

namespace xs::demo {

class Soundscapes {
 public:
  // the soundscape's dsp keys write the dsp_* cvars (c_soundscape.cpp: the
  // DSP state lives in cvars; the demo reads them per frame and pushes the
  // values to the engine). dsp_room = the "dsp" key, dsp_volume = "dsp_volume";
  // a soundscape without a dsp_volume key reverts it to the default 1.0
  // (the cvar's Revert()).
  void SetCvarWrite(std::function<void(const std::string&, float)> fn) { write_ = std::move(fn); }
  // the soundscape scripts (once per file system)
  void Load(const source::GameFileSystem& fs) {
    if (loaded_) return;
    loaded_ = true;
    std::vector<uint8_t> b;
    if (!fs.ReadFile("scripts/soundscapes_manifest.txt", b)) return;
    std::vector<kv::Node> top;
    if (!kv::Parse(std::string(b.begin(), b.end()), top)) return;
    for (const kv::Node& m : top)
      for (const kv::Node& f : m.children) {
        if (f.isBlock || Lower(f.key) != "file") continue;
        std::vector<uint8_t> fb;
        std::vector<kv::Node> scapes;
        if (!fs.ReadFile(f.value, fb) || !kv::Parse(std::string(fb.begin(), fb.end()), scapes)) continue;
        for (kv::Node& sc : scapes)
          if (sc.isBlock) scapes_[Lower(sc.key)] = sc;
      }
    std::printf("[sound] %zu soundscapes\n", scapes_.size());
  }

  // a new map: its env_soundscape entities with their position targets
  void StartMap(const std::vector<Entity>& ents) {
    StopAll();
    ents_.clear();
    current_ = -1;
    std::map<std::string, Vec3> named;
    for (const Entity& e : ents)
      if (const std::string* n = e.Get("targetname")) named[Lower(*n)] = Origin(e);
    for (const Entity& e : ents) {
      const std::string* cls = e.GetClassname();
      if (!cls || (*cls != "env_soundscape" && *cls != "env_soundscape_triggerable")) continue;
      Ent s;
      s.origin = Origin(e);
      if (const std::string* r = e.Get("radius")) s.radius = (float)std::atof(r->c_str());
      if (const std::string* n = e.Get("soundscape")) s.name = Lower(*n);
      if (const std::string* d = e.Get("StartDisabled")) s.enabled = std::atoi(d->c_str()) == 0;
      // a triggerable one waits for its trigger_soundscape (not yet: it is
      // treated as an ordinary one)
      for (int i = 0; i < 8; i++) {
        const std::string key = "position" + std::to_string(i);
        if (const std::string* t = e.Get(key.c_str())) {
          auto it = named.find(Lower(*t));
          if (it != named.end()) { s.pos[i] = it->second; s.posBits |= 1u << i; }
        }
      }
      ents_.push_back(s);
    }
  }

  // once a frame: the active soundscape for the ear, the crossfade, the
  // random sounds
  void Update(audio::AudioEngine& eng, const XWorld& world, const Vec3& ear, const Vec3& fwd, const Vec3& right,
              float dt, double now, float fadeTime = 3.f) {
    // CEnvSoundscape::UpdateForPlayer over every entity
    int best = current_;
    float bestDist = 0.f;
    bool inRange = false;
    if (current_ >= 0) {
      const Ent& c = ents_[(size_t)current_];
      bestDist = (ear - c.origin).Length();
      inRange = c.enabled && (c.radius == -1.f || c.radius > bestDist) && Visible(world, c.origin, ear);
    }
    for (size_t i = 0; i < ents_.size(); i++) {
      if ((int)i == current_ || !ents_[i].enabled) continue;
      const float d = (ear - ents_[i].origin).Length();
      if ((!inRange || d < bestDist) && (ents_[i].radius == -1.f || ents_[i].radius > d) &&
          Visible(world, ents_[i].origin, ear)) {
        best = (int)i;
        bestDist = d;
        inRange = true;
      }
    }
    if (best != current_ && best >= 0) Switch(eng, best, now);
    // the crossfade of the loops (Approach at 1/fadetime per second)
    const float step = fadeTime > 0.f ? dt / fadeTime : 1.f;
    for (size_t i = 0; i < loops_.size();) {
      Loop& l = loops_[i];
      if (l.cur != l.target) l.cur = l.cur < l.target ? std::min(l.target, l.cur + step) : std::max(l.target, l.cur - step);
      if (l.target == 0.f && l.cur == 0.f) {
        eng.Stop(l.handle);
        loops_.erase(loops_.begin() + (long)i);
        continue;
      }
      eng.SetVolume(l.handle, l.cur);
      i++;
    }
    // UpdateRandomSounds
    for (Random& r : randoms_) {
      if (now < r.next) continue;
      r.next = now + Rand(r.timeMin, r.timeMax);
      if (r.waves.empty()) continue;
      std::uniform_int_distribution<size_t> pick(0, r.waves.size() - 1);
      const std::string& w = r.waves[pick(rng_)];
      const float vol = Rand(r.volMin, r.volMax) * r.master;
      const float pit = Rand(r.pitMin, r.pitMax);
      if (r.ambient) {
        eng.PlayLocal(w, vol);
      } else {
        Vec3 at = r.pos;
        if (r.random) {  // GenerateRandomSoundPosition: 36 units around the ear
          const float a = Rand(-3.14159265f, 3.14159265f);
          at = ear + (right * std::cos(a) + fwd * std::sin(a)) * 36.f;
        }
        eng.Emit(w, at, vol, Rand(r.lvlMin, r.lvlMax), pit, false, true, false);
      }
    }
  }

  void StopAll(audio::AudioEngine* eng = nullptr) {
    if (eng)
      for (Loop& l : loops_) eng->Stop(l.handle);
    loops_.clear();
    randoms_.clear();
  }
  const std::string& CurrentName() const {
    static const std::string none;
    return current_ >= 0 ? ents_[(size_t)current_].name : none;
  }
  int Dsp() const { return dsp_; }

 private:
  struct Ent {
    Vec3 origin;
    float radius = 128.f;
    std::string name;
    bool enabled = true;
    Vec3 pos[8];
    uint32_t posBits = 0;
  };
  struct Loop {
    std::string wave;
    bool ambient = true;
    Vec3 pos;
    uint32_t handle = 0;
    float cur = 0.f, target = 0.f;
    bool keep = false;
  };
  struct Random {
    std::vector<std::string> waves;
    float timeMin = 10.f, timeMax = 10.f, volMin = 1.f, volMax = 1.f, pitMin = 100.f, pitMax = 100.f;
    float lvlMin = 75.f, lvlMax = 75.f, master = 1.f;
    bool ambient = true, random = false;
    Vec3 pos;
    double next = 0.0;
  };
  struct Params {
    float master = 1.f;
    int start = 0, posOverride = -1, ambOverride = -1, depth = 0;
    bool allowDsp = true;
  };

  static std::string Lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
  }
  static Vec3 Origin(const Entity& e) {
    Vec3 v;
    if (const std::string* o = e.Get("origin")) std::sscanf(o->c_str(), "%f %f %f", &v.x, &v.y, &v.z);
    return v;
  }
  static void Interval(const std::string& s, float& lo, float& hi) {
    lo = hi = (float)std::atof(s.c_str());
    const size_t c = s.find(',');
    if (c != std::string::npos) hi = (float)std::atof(s.c_str() + c + 1);
  }
  float Rand(float a, float b) {
    if (b < a) std::swap(a, b);
    if (b - a < 1e-6f) return a;
    return std::uniform_real_distribution<float>(a, b)(rng_);
  }
  static bool Visible(const XWorld& world, const Vec3& a, const Vec3& b) {
    // MASK_SOLID_BRUSHONLY: the brushes, not the player clips
    const collision::TraceResult t =
        collision::TraceBoxBrushes(world, Vec3(0, 0, 0), Vec3(0, 0, 0), a, b, collision::kContentsSolidSource);
    return !t.startSolid && (!t.hit || t.fraction >= 1.f);
  }
  void Write(const std::string& name, float v) { if (write_) write_(name, v); }

  void Switch(audio::AudioEngine& eng, int idx, double now) {
    current_ = idx;
    wroteDspVolume_ = false;
    for (Loop& l : loops_) l.keep = false;
    randoms_.clear();
    const Ent& e = ents_[(size_t)idx];
    Params p;
    Start(eng, e, e.name, p, now);
    // no dsp_volume key in this soundscape's tree: back to the default (Revert)
    if (!wroteDspVolume_) Write("dsp_volume", 1.f);
    // the loops the new soundscape did not claim fade out
    for (Loop& l : loops_)
      if (!l.keep) l.target = 0.f;
    if (std::getenv("XS_SOUNDDIAG"))
      std::printf("[sound] soundscape %s (%zu loops, %zu random)\n", e.name.c_str(), loops_.size(), randoms_.size());
  }

  void Start(audio::AudioEngine& eng, const Ent& e, const std::string& name, const Params& p, double now) {
    auto it = scapes_.find(Lower(name));
    if (it == scapes_.end() || p.depth > 8) return;
    for (const kv::Node& k : it->second.children) {
      const std::string key = Lower(k.key);
      if (key == "dsp" && !k.isBlock && p.allowDsp) {
        dsp_ = std::atoi(k.value.c_str());
        Write("dsp_room", (float)dsp_);
      } else if (key == "dsp_volume" && !k.isBlock && p.allowDsp) {
        wroteDspVolume_ = true;
        Write("dsp_volume", (float)std::atof(k.value.c_str()));
      } else if (key == "playlooping" && k.isBlock) PlayLooping(eng, e, k, p);
      else if (key == "playrandom" && k.isBlock) PlayRandom(e, k, p, now);
      else if (key == "playsoundscape" && k.isBlock) {
        Params sub = p;
        sub.allowDsp = false;
        sub.depth++;
        std::string subName;
        for (const kv::Node& q : k.children) {
          const std::string qk = Lower(q.key);
          float lo, hi;
          if (qk == "volume") { Interval(q.value, lo, hi); sub.master = p.master * Rand(lo, hi); }
          else if (qk == "position") sub.start = p.start + std::atoi(q.value.c_str());
          else if (qk == "positionoverride" && p.posOverride < 0)
            sub.posOverride = sub.ambOverride = p.start + std::atoi(q.value.c_str());
          else if (qk == "ambientpositionoverride" && p.ambOverride < 0)
            sub.ambOverride = p.start + std::atoi(q.value.c_str());
          else if (qk == "name") subName = q.value;
        }
        if (!subName.empty()) Start(eng, e, subName, sub, now);
      }
    }
  }

  void PlayLooping(audio::AudioEngine& eng, const Ent& e, const kv::Node& n, const Params& p) {
    float vol = 0.f, pitch = 100.f, lvl = 75.f;
    int posIdx = -1;
    std::string wave;
    for (const kv::Node& k : n.children) {
      const std::string key = Lower(k.key);
      float lo, hi;
      if (key == "volume") { Interval(k.value, lo, hi); vol = p.master * Rand(lo, hi); }
      else if (key == "pitch") { Interval(k.value, lo, hi); pitch = Rand(lo, hi); }
      else if (key == "wave") wave = k.value;
      else if (key == "position") posIdx = p.start + std::atoi(k.value.c_str());
      else if (key == "soundlevel") {
        if (Lower(k.value).rfind("sndlvl_", 0) == 0) lvl = audio::ParseSoundlevel(k.value);
        else { Interval(k.value, lo, hi); lvl = Rand(lo, hi); }
      } else if (key == "attenuation") {
        Interval(k.value, lo, hi);
        const float a = Rand(lo, hi);
        lvl = a > 0.f ? 50.f + 20.f / a : 0.f;
      }
    }
    if (posIdx < 0) posIdx = p.ambOverride;
    else if (p.posOverride >= 0) posIdx = p.posOverride;
    if (vol == 0.f || wave.empty()) return;
    const bool ambient = posIdx < 0;
    if (!ambient && (posIdx > 7 || !(e.posBits & (1u << posIdx)))) return;  // the position is missing
    const Vec3 at = ambient ? Vec3() : e.pos[posIdx];
    // a running loop of the same wave and place is reused (fades to its new volume)
    for (Loop& l : loops_)
      if (!l.keep && l.wave == Lower(wave) && l.ambient == ambient && (ambient || (l.pos - at).Length() < 1.f)) {
        l.keep = true;
        l.target = vol;
        return;
      }
    Loop l;
    l.wave = Lower(wave);
    l.ambient = ambient;
    l.pos = at;
    l.target = vol;
    l.cur = 0.f;
    l.keep = true;
    l.handle = ambient ? eng.Emit(wave, at, 0.f, 0.f, pitch, true, false, false)
                       : eng.Emit(wave, at, 0.f, lvl, pitch, true, false, false);
    if (l.handle) loops_.push_back(l);
  }

  void PlayRandom(const Ent& e, const kv::Node& n, const Params& p, double now) {
    Random r;
    r.master = p.master;
    int posIdx = -1;
    for (const kv::Node& k : n.children) {
      const std::string key = Lower(k.key);
      if (key == "time") Interval(k.value, r.timeMin, r.timeMax);
      else if (key == "volume") Interval(k.value, r.volMin, r.volMax);
      else if (key == "pitch") Interval(k.value, r.pitMin, r.pitMax);
      else if (key == "soundlevel") {
        if (Lower(k.value).rfind("sndlvl_", 0) == 0) r.lvlMin = r.lvlMax = audio::ParseSoundlevel(k.value);
        else Interval(k.value, r.lvlMin, r.lvlMax);
      } else if (key == "attenuation") {
        float lo, hi;
        Interval(k.value, lo, hi);
        r.lvlMin = lo > 0.f ? 50.f + 20.f / lo : 0.f;
        r.lvlMax = hi > 0.f ? 50.f + 20.f / hi : 0.f;
      } else if (key == "wave" && !k.isBlock) r.waves.push_back(k.value);
      else if (key == "rndwave" && k.isBlock)
        for (const kv::Node& w : k.children)
          if (!w.isBlock) r.waves.push_back(w.value);
      else if (key == "position") {
        if (Lower(k.value) == "random") r.random = true;
        else posIdx = p.start + std::atoi(k.value.c_str());
      }
    }
    if (posIdx < 0) posIdx = p.ambOverride;
    else if (p.posOverride >= 0) { posIdx = p.posOverride; r.random = false; }
    if (r.waves.empty()) return;
    if (posIdx < 0 && !r.random) {
      r.ambient = true;
    } else {
      r.ambient = false;
      if (!r.random) {
        if (posIdx > 7 || !(e.posBits & (1u << posIdx))) return;
        r.pos = e.pos[posIdx];
      }
    }
    r.next = now + Rand(r.timeMin, r.timeMax);
    randoms_.push_back(r);
  }

  bool loaded_ = false;
  std::map<std::string, kv::Node> scapes_;
  std::vector<Ent> ents_;
  int current_ = -1;
  int dsp_ = 0;
  bool wroteDspVolume_ = false;
  std::function<void(const std::string&, float)> write_;
  std::vector<Loop> loops_;
  std::vector<Random> randoms_;
  std::mt19937 rng_{12345u};
};

}  // namespace xs::demo
