// xs_demo: the game side of the sound system (Source rules, written anew from
// the SDK's behaviour, no code taken):
//  - ambient_generic: "message" (a soundscript or a wave), "health" volume
//    0..10, "radius" -> soundlevel 40 + 20*log10(radius/36) (ComputeSoundlevel),
//    spawnflags 1 everywhere, 16 start silent, 32 not looping; every entity
//    emits on its own owner index, so CHAN_STATIC scripts never steal each
//    other, and the script's "channel" key picks the channel;
//  - footsteps (CBasePlayer::UpdateStepSound): the surface under the feet ->
//    its material's $surfaceprop -> surfaceproperties' stepleft / stepright,
//    left and right in turn; at 90 u/s walking (60 ducked), running from 220
//    (80 ducked); the next step after 400 ms walking / 300 ms running, +100 ms
//    ducked; volume 0.2 walking / 0.5 running; they play on CHAN_BODY of the
//    local player, so a step replaces the previous one;
//  - the obscured-gain traces (SND_GetGainObscured) trace MASK_BLOCK_AUDIO
//    (CONTENTS_SOLID|MOVEABLE|WINDOW) against the world's brushes.
// Without OpenAL (XS_HAVE_OPENAL unset) everything here is a no-op.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "xsource/collision.hpp"
#include "xsource/entities.hpp"
#include "xsource/keyvalues.hpp"
#include "xsource/source_fs.hpp"
#include "xsource/xworld.hpp"
#ifdef XS_HAVE_OPENAL
#include "xsource/audio.hpp"
#include "soundscapes.hpp"
#endif

namespace xs::demo {

inline std::string SndLower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// surfaceproperties: the step sounds per surface, "base" inherited
class SurfaceSounds {
 public:
  struct Steps {
    std::string left = "Default.StepLeft", right = "Default.StepRight";
    std::string bullet = "Default.BulletImpact";
  };

  void Load(const source::GameFileSystem& fs) {
    surfaces_.clear();
    std::vector<uint8_t> b;
    std::vector<std::string> files;
    if (fs.ReadFile("scripts/surfaceproperties_manifest.txt", b)) {
      std::vector<kv::Node> top;
      if (kv::Parse(std::string(b.begin(), b.end()), top))
        for (const kv::Node& m : top)
          for (const kv::Node& f : m.children)
            if (!f.isBlock && SndLower(f.key) == "file") files.push_back(f.value);
    }
    if (files.empty()) files.push_back("scripts/surfaceproperties.txt");
    for (const std::string& path : files) {
      if (!fs.ReadFile(path, b)) continue;
      std::vector<kv::Node> top;
      if (!kv::Parse(std::string(b.begin(), b.end()), top)) continue;
      for (const kv::Node& s : top) {
        if (!s.isBlock) continue;
        Steps st = surfaces_.count("default") ? surfaces_["default"] : Steps{};
        for (const kv::Node& k : s.children)
          if (SndLower(k.key) == "base") {
            auto it = surfaces_.find(SndLower(k.value));
            if (it != surfaces_.end()) st = it->second;
          }
        for (const kv::Node& k : s.children) {
          const std::string key = SndLower(k.key);
          if (key == "stepleft") st.left = k.value;
          else if (key == "stepright") st.right = k.value;
          else if (key == "bulletimpact") st.bullet = k.value;
        }
        surfaces_[SndLower(s.key)] = st;
      }
    }
  }

  const Steps& For(const std::string& surfaceprop) const {
    auto it = surfaces_.find(SndLower(surfaceprop));
    if (it != surfaces_.end()) return it->second;
    static const Steps def;
    auto d = surfaces_.find("default");
    return d != surfaces_.end() ? d->second : def;
  }

  size_t Count() const { return surfaces_.size(); }

 private:
  std::map<std::string, Steps> surfaces_;
};

// a material's $surfaceprop (a patch material reads its include)
inline std::string MaterialSurfaceProp(const source::GameFileSystem& fs, std::string name, int depth = 0) {
  name = SndLower(name);
  for (char& c : name)
    if (c == '\\') c = '/';
  if (name.rfind("materials/", 0) != 0) name = "materials/" + name;
  if (name.size() < 4 || name.compare(name.size() - 4, 4, ".vmt") != 0) name += ".vmt";
  std::vector<uint8_t> b;
  if (depth > 3 || !fs.ReadFile(name, b)) return {};
  std::vector<kv::Node> top;
  if (!kv::Parse(std::string(b.begin(), b.end()), top) || top.empty()) return {};
  const kv::Node& root = top[0];
  std::string include;
  std::string found;
  auto scan = [&](const kv::Node& n, auto&& self) -> void {
    for (const kv::Node& k : n.children) {
      const std::string key = SndLower(k.key);
      if (k.isBlock) {
        if (key == "insert" || key == "replace") self(k, self);
        continue;
      }
      if (key == "$surfaceprop" && found.empty()) found = k.value;
      if (key == "include") include = k.value;
    }
  };
  scan(root, scan);
  if (found.empty() && SndLower(root.key) == "patch" && !include.empty())
    return MaterialSurfaceProp(fs, include, depth + 1);
  return found;
}

class GameSound {
 public:
#ifdef XS_HAVE_OPENAL
  bool Init(std::string* err) { return ok_ = engine_.Init(err); }
  bool Ok() const { return ok_; }

  // the game's files: soundscripts and surfaces load once per file system
  void SetFiles(const source::GameFileSystem* fs) {
    fs_ = fs;
    engine_.SetFileSystem(fs);
    if (!fs || loaded_) return;
    loaded_ = true;
    std::string err;
    engine_.Scripts().Load(*fs, &err);
    surfaces_.Load(*fs);
    scapes_.Load(*fs);
    std::printf("[sound] OpenAL: %zu soundscripts, %zu surfaces%s\n", engine_.Scripts().Count(),
                surfaces_.Count(), err.empty() ? "" : (" (" + err + ")").c_str());
  }

  // a new map: everything stops, the ambient_generics start
  void StartMap(const XWorld& world, const std::vector<Entity>& ents) {
    if (!ok_) return;
    world_ = &world;
    // SND_GetGainObscured's MASK_BLOCK_AUDIO trace: the world's brushes
    constexpr uint32_t kMaskBlockAudio = 0x1u | 0x2u | 0x8u;  // SOLID|MOVEABLE|WINDOW
    engine_.SetTrace([this](const Vec3& from, const Vec3& to) {
      if (!world_) return false;
      const collision::TraceResult tr = collision::TraceBoxBrushes(*world_, Vec3(0, 0, 0), Vec3(0, 0, 0), from, to,
                                                                   kMaskBlockAudio, false, true);
      return tr.startSolid || tr.hit;
    });
    scapes_.StopAll(&engine_);
    engine_.StopAll();
    scapes_.StartMap(ents);
    surfaceOfTex_.clear();
    surfaceOfTex_.resize(world.texinfos.size());
    surfaceKnown_.assign(world.texinfos.size(), 0);
    int started = 0;
    for (size_t i = 0; i < ents.size(); i++) {
      const Entity& e = ents[i];
      const std::string* cls = e.Get("classname");
      if (!cls || *cls != "ambient_generic") continue;
      const std::string* msg = e.Get("message");
      if (!msg || msg->empty()) continue;
      const int flags = e.Get("spawnflags") ? std::atoi(e.Get("spawnflags")->c_str()) : 0;
      if (flags & 16) continue;  // starts silent: waits for its PlaySound input
      Vec3 pos;
      if (const std::string* o = e.Get("origin")) std::sscanf(o->c_str(), "%f %f %f", &pos.x, &pos.y, &pos.z);
      const float health = e.Get("health") ? (float)std::atof(e.Get("health")->c_str()) : 10.f;
      const float radius = e.Get("radius") ? (float)std::atof(e.Get("radius")->c_str()) : 1250.f;
      const float lvl = (flags & 1) || radius <= 0.f ? 0.f : 40.f + 20.f * std::log10(radius / 36.f);
      const float pitch = e.Get("pitch") ? (float)std::atof(e.Get("pitch")->c_str()) : 100.f;
      // a soundscript keeps its own level unless the entity sets a radius
      const bool script = engine_.Scripts().Find(*msg) != nullptr;
      // its own owner index: two CHAN_STATIC ambient_generics never replace
      // each other; channel -1 lets the script's "channel" key decide
      if (engine_.Emit(*msg, pos, std::clamp(health / 10.f, 0.f, 1.f), script && !e.Get("radius") ? -1.f : lvl,
                       script ? -1.f : pitch, false, (flags & 32) != 0, true, (int)(i + 1),
                       script ? -1 : audio::chan::kStatic))
        started++;
    }
    if (started) std::printf("[sound] %d ambient_generic sounds\n", started);
  }

  void Frame(const Vec3& eye, const Vec3& fwd, const Vec3& up, float volume, bool mute) {
    if (!ok_) return;
    engine_.SetListener(eye, fwd, up);
    engine_.SetMaster(volume, mute);
    engine_.Update();
  }

  // the soundscape system, once a frame at the listener's ear
  void Soundscape(const XWorld& world, const Vec3& ear, const Vec3& fwd, const Vec3& up, float dt, double now,
                  float fadeTime) {
    if (!ok_) return;
    Vec3 right = fwd.Cross(up);
    const float l = right.Length();
    if (l > 1e-5f) right = right * (1.f / l);
    scapes_.Update(engine_, world, ear, fwd, right, dt, now, fadeTime);
  }

  // UpdateStepSound, once a frame for the walking player
  void Footsteps(const XWorld& world, const Vec3& feet, const Vec3& vel, bool onGround, bool ducked, float dt) {
    if (!ok_ || !fs_) return;
    if (stepTime_ > 0.f) stepTime_ = std::max(0.f, stepTime_ - 1000.f * dt);
    if (stepTime_ > 0.f) return;
    const float speed = vel.Length();
    const float ground = std::sqrt(vel.x * vel.x + vel.y * vel.y);
    const float velwalk = ducked ? 60.f : 90.f, velrun = ducked ? 80.f : 220.f;
    if (speed < velwalk || !onGround || ground <= 0.0001f) return;
    const bool walking = speed < velrun;
    stepTime_ = (walking ? 400.f : 300.f) + (ducked ? 100.f : 0.f);
    const float vol = walking ? 0.2f : 0.5f;
    const SurfaceSounds::Steps& st = surfaces_.For(SurfaceUnder(world, feet));
    // PlayStepSound: the volume is fvol alone, the script gives the level and
    // pitch; CHAN_BODY of the local player (owner 0) replaces the last step
    const uint32_t h = engine_.Emit(stepLeft_ ? st.left : st.right, feet, vol, -1.f, -1.f, false, false, false, 0,
                                    audio::chan::kBody, false, true);
    if (std::getenv("XS_SOUNDDIAG"))
      std::printf("[sound] step %s (%s) -> %u\n", (stepLeft_ ? st.left : st.right).c_str(),
                  SurfaceUnder(world, feet).c_str(), h);
    stepLeft_ = !stepLeft_;
  }

  // a game sound at a point (a soundscript keeps its level and pitch)
  void Emit(const std::string& name, const Vec3& pos, float volume, bool scriptVolume = true) {
    if (ok_) engine_.Emit(name, pos, volume, -1.f, -1.f, false, false, scriptVolume);
  }
  // a bullet hitting a surface (its surfaceproperties' bulletimpact sound)
  void BulletImpact(const std::string& surfaceprop, const Vec3& pos) {
    if (ok_) engine_.Emit(surfaces_.For(surfaceprop).bullet, pos, 1.f);
  }
  // the surfaceprop of the world surface under a trace's texinfo ("default" when unknown)
  std::string SurfaceOfTexinfo(const XWorld& world, int ti) {
    if (!fs_ || ti < 0 || (size_t)ti >= world.texinfos.size()) return "default";
    if (surfaceKnown_.size() != world.texinfos.size()) {
      surfaceKnown_.assign(world.texinfos.size(), 0);
      surfaceOfTex_.assign(world.texinfos.size(), std::string());
    }
    if (!surfaceKnown_[(size_t)ti]) {
      surfaceKnown_[(size_t)ti] = 1;
      surfaceOfTex_[(size_t)ti] = MaterialSurfaceProp(*fs_, world.texinfos[(size_t)ti].textureName);
    }
    return surfaceOfTex_[(size_t)ti].empty() ? "default" : surfaceOfTex_[(size_t)ti];
  }
  // the console's "play": a soundscript or a file under sound/
  bool PlayLocal(const std::string& name) { return ok_ && engine_.PlayLocal(name) != 0; }
  // the menu's music (Source's `play *#ui/gamestartupN.mp3`): full gain, dry
  uint32_t PlayMusic(const std::string& name) { return ok_ ? engine_.PlayMusic(name) : 0; }
  void StopMusic(uint32_t handle) { if (ok_ && handle) engine_.Stop(handle); }
  // the soundscape's dsp keys write these cvars (see soundscapes.hpp); the
  // demo reads them per frame and pushes the values into the engine
  void SetSoundscapeCvarWrite(std::function<void(const std::string&, float)> fn) {
    scapes_.SetCvarWrite(std::move(fn));
  }
  // the demo pushes the snd_* / dsp_* cvars into the engine once a frame
  audio::AudioEngine& Engine() { return engine_; }
  void StopAll() { if (ok_) engine_.StopAll(); }
  size_t Active() const { return ok_ ? engine_.ActiveCount() : 0; }

 private:
  std::string SurfaceUnder(const XWorld& world, const Vec3& feet) {
    const collision::TraceResult tr = collision::TraceBoxBrushes(world, Vec3(-2, -2, 0), Vec3(2, 2, 2), feet + Vec3(0, 0, 2),
                                                      feet - Vec3(0, 0, 18));
    const int ti = tr.texinfo;
    if (!tr.hit || ti < 0 || (size_t)ti >= world.texinfos.size()) return "default";
    if (!surfaceKnown_[(size_t)ti]) {
      surfaceKnown_[(size_t)ti] = 1;
      surfaceOfTex_[(size_t)ti] = MaterialSurfaceProp(*fs_, world.texinfos[(size_t)ti].textureName);
    }
    return surfaceOfTex_[(size_t)ti].empty() ? "default" : surfaceOfTex_[(size_t)ti];
  }

  audio::AudioEngine engine_;
  SurfaceSounds surfaces_;
  Soundscapes scapes_;
  const source::GameFileSystem* fs_ = nullptr;
  const XWorld* world_ = nullptr;  // the map's brushes for the obscured-gain trace
  bool ok_ = false, loaded_ = false, stepLeft_ = false;
  float stepTime_ = 0.f;
  std::vector<std::string> surfaceOfTex_;
  std::vector<char> surfaceKnown_;
#else
  bool Init(std::string* err) { if (err) *err = "built without OpenAL"; return false; }
  bool Ok() const { return false; }
  void SetFiles(const source::GameFileSystem*) {}
  void StartMap(const XWorld&, const std::vector<Entity>&) {}
  void Frame(const Vec3&, const Vec3&, const Vec3&, float, bool) {}
  void Soundscape(const XWorld&, const Vec3&, const Vec3&, const Vec3&, float, double, float) {}
  void Footsteps(const XWorld&, const Vec3&, const Vec3&, bool, bool, float) {}
  void Emit(const std::string&, const Vec3&, float, bool = true) {}
  void BulletImpact(const std::string&, const Vec3&) {}
  std::string SurfaceOfTexinfo(const XWorld&, int) { return "default"; }
  bool PlayLocal(const std::string&) { return false; }
  uint32_t PlayMusic(const std::string&) { return 0; }
  void StopMusic(uint32_t) {}
  void SetSoundscapeCvarWrite(std::function<void(const std::string&, float)>) {}
  void StopAll() {}
  size_t Active() const { return 0; }
#endif
};

}  // namespace xs::demo
