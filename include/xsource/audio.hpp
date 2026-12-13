// xsource: the sound system. Output through OpenAL (OpenAL Soft, linked
// dynamically); the rules are the Source engine's, checked against its sources
// for reference only and written anew:
//  - sounds by soundscript name (scripts/game_sounds_manifest.txt: "wave" /
//    "rndwave", "volume", "pitch", "soundlevel", "channel") or by file path
//    under sound/ (the leading sound characters * # @ ) ^ < > ! ? are stripped);
//  - WAV files: PCM 8/16 bit and Microsoft ADPCM, mono or stereo; a "cue "
//    chunk makes the sound loop (from the cue point to the end), as in Source;
//  - the gain over distance is Source's (SND_GetGainFromMult): dist_mult from
//    the soundlevel with snd_refdb 60 / snd_refdist 36, 1/relative distance,
//    compressed above 0.5, fading out below snd_gain_min; the base gain is
//    snd_gain and the whole result is clamped through snd_gain_max
//    (engine/sound_shared.cpp facts, code ours);
//  - the entity channels are Source's (SND_StealDynamicChannel): a new sound
//    on a channel other than CHAN_AUTO of the same entity stops the old one;
//    a soundscript's "channel" key is the channel when the caller sets none;
//  - the local player's weapon sounds (a script on CHAN_WEAPON played at the
//    listener) get SND_GAIN_PLAYER_WEAPON_DB 2.0 dB extra;
//  - sounds the listener cannot see lose gain (SND_GetGainObscured): a trace
//    to the source centre, then 4 points on its radius diagonals
//    (dB_To_Radius of the soundlevel), snd_obscured_gain_dB per hidden point
//    beyond the first, faded over 0.25 s, at most 2 sources traced a frame;
//  - the room reverb is the game's DSP presets (scripts/dsp_presets.txt) as
//    the soundscapes set them ("dsp" -> SetRoomType -> dsp_room): an OpenAL
//    EFX reverb approximated from the preset's RVA processor (size, feedback,
//    cutoff), the wet part of a sound is dspmix: the preset's mix range along
//    the distance (dsp_dist_min 0..dsp_dist_max 1440), quiet sounds (below
//    dsp_db_min) drop it by dsp_db_mixdrop, dsp_volume scales it all,
//    dsp_off 1 turns it off; '#' (dry mix) sounds and music bypass it.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/source_fs.hpp"

namespace xs::audio {

// the entity channels (public/soundflags.h)
namespace chan {
constexpr int kAuto = 0, kWeapon = 1, kVoice = 2, kItem = 3, kBody = 4, kStream = 5, kStatic = 6,
              kVoice2 = 7;
// "CHAN_WEAPON" / "chan_weapon" -> the index; -1 for an unknown name
int Parse(const std::string& name);
}  // namespace chan

// the gain variables of Source (engine/sound_shared.cpp, all FCVAR_CHEAT)
struct GainParams {
  float refdb = 60.f;        // snd_refdb
  float refdist = 36.f;      // snd_refdist
  float foliage = 4.f;       // snd_foliage_db_loss (extra dB per 1200 units)
  float gain = 1.f;          // snd_gain: the base gain of every sound
  float gainMax = 1.f;       // snd_gain_max (the compression result is scaled by it)
  float gainMin = 0.01f;     // snd_gain_min (below it the sound fades out to 0)
};

// Source's SND_GetGainFromMult for a soundlevel in dB at a distance in inches.
// The one-argument form is the old helper with snd_gain 1 and stays exact.
float GainForDistance(float soundlevel, float dist);
// with the gain variables (SND_GetGainFromMult(snd_gain, dist_mult, dist))
float GainForDistance(const GainParams& p, float soundlevel, float dist);

// one DSP preset of the game's dsp_presets.txt
struct DspPreset {
  int index = 0;
  float mixMin = 0.f, mixMax = 0.f;  // the preset's mix range (SND_GetDspMix)
  float duration = 0.f, fadeTime = 0.f;
  float dbMin = 0.f, dbMixDrop = 0.f;
  struct Proc {
    std::string type;          // RVA, DFR, DLY, FLT, ... (0 = the pass-through)
    std::vector<float> params; // up to 16
  };
  std::vector<Proc> procs;
};

// the game's scripts/dsp_presets.txt ("{ index ptype mixmin mixmax dur fade
// dbmin mixdrop { type params } ... }" blocks, "//" comments)
bool ParseDspPresets(const std::string& text, std::map<int, DspPreset>& out);

// a decoded sound: interleaved 16-bit PCM
struct Wave {
  int rate = 0;
  int channels = 0;
  std::vector<int16_t> pcm;
  int loopStart = -1;  // sample frame of the loop start, -1: plays once
};

// decodes a WAV file (PCM 8/16, MS ADPCM); false with *err for other formats
bool DecodeWav(const std::vector<uint8_t>& file, Wave& out, std::string* err = nullptr);
// MPEG audio (the game's .mp3 music; Source plays them through its MP3
// decoder): false when built without libmpg123
bool DecodeMp3(const std::vector<uint8_t>& file, Wave& out, std::string* err = nullptr);
// by the content: RIFF WAVE, else MPEG audio
bool DecodeSound(const std::vector<uint8_t>& file, Wave& out, std::string* err = nullptr);

// the sound name as a file: the leading sound characters stripped, '\' -> '/'
std::string StripSoundChars(const std::string& name);

// "SNDLVL_140db", "SNDLVL_NORM", or a number -> the soundlevel in dB
float ParseSoundlevel(const std::string& v);

// Source's gain over distance for a soundlevel in dB (0: everywhere, 1.0)
float GainForDistance(float soundlevel, float dist);

// one soundscript entry
struct SoundScript {
  std::vector<std::string> waves;  // one is picked at random
  float volume = 1.f;              // 0..1 ("VOL_NORM" = 1); a range picks within it
  float volumeMin = 1.f;
  float pitchMin = 100.f, pitchMax = 100.f;  // percent ("PITCH_NORM" = 100)
  float soundlevel = 75.f;         // dB ("SNDLVL_NORM" = 75)
  int channel = chan::kAuto;       // CHAN_AUTO, CHAN_BODY, ... (the "channel" key)
};

// the game's soundscripts (the manifest's precache_file / preload_file lists)
class SoundScripts {
 public:
  bool Load(const source::GameFileSystem& fs, std::string* err = nullptr);
  bool LoadFile(const source::GameFileSystem& fs, const std::string& path);
  const SoundScript* Find(const std::string& name) const;
  size_t Count() const { return scripts_.size(); }

 private:
  std::map<std::string, SoundScript> scripts_;  // by lower-case name
};

class AudioEngine {
 public:
  AudioEngine();
  ~AudioEngine();
  AudioEngine(const AudioEngine&) = delete;
  AudioEngine& operator=(const AudioEngine&) = delete;

  // opens the default OpenAL device; false (and *err) without one
  bool Init(std::string* err = nullptr);
  bool Ok() const;
  void SetFileSystem(const source::GameFileSystem* fs);
  SoundScripts& Scripts() { return scripts_; }

  // the listener (the camera): position, forward, up
  void SetListener(const Vec3& pos, const Vec3& forward, const Vec3& up);
  // volume 0..1 (Source "volume"), mute
  void SetMaster(float volume, bool mute);

  // plays a soundscript name or a sound file; positional unless soundlevel is
  // 0; returns a handle (0 when nothing plays). loop: forces looping; a wave
  // with a cue point loops anyway (unless noLoop). owner is the emitting
  // entity (0 = the world / the local player); channel is a chan:: index: on
  // one other than CHAN_AUTO a new sound replaces the entity's previous one
  uint32_t Emit(const std::string& nameOrFile, const Vec3& pos, float volume = 1.f,
                float soundlevel = -1.f, float pitch = -1.f, bool loop = false, bool noLoop = false,
                bool scriptVolume = true, int owner = 0, int channel = -1, bool music = false,
                bool player = false);
  // channel = -1: the soundscript's own "channel" key (CHAN_*)
  // a non-positional sound (UI, the local player's own sounds)
  uint32_t PlayLocal(const std::string& nameOrFile, float volume = 1.f);
  // a dry-mix music sound ('#' in Source's `play *#ui/gamestartupN.mp3`):
  // full gain * snd_musicvolume, never reverb'd, never obscured
  uint32_t PlayMusic(const std::string& nameOrFile, float volume = 1.f);
  void Stop(uint32_t handle);
  // a playing sound's volume (the soundscape crossfade)
  void SetVolume(uint32_t handle, float volume);
  void StopAll();
  bool Playing(uint32_t handle) const;
  void SetPosition(uint32_t handle, const Vec3& pos);
  // the gains for the listener's place, finished sources freed; once a frame
  // (dt for the 0.25 s obscured-gain fade)
  void Update(float dt = 1.f / 60.f);
  size_t ActiveCount() const;

  // the snd_* gain variables (the demo pushes them once a frame)
  void SetGainParams(const GainParams& p);
  // the room reverb: the preset number is Source's dsp_room (0: no reverb);
  // dspVolume is dsp_volume (0..2), off is dsp_off
  void SetReverbPreset(int preset, const DspPreset* p = nullptr);
  void SetDspVolume(float v);
  void SetDspOff(bool off);
  int CurrentReverbPreset() const;
  // the obscured-gain trace: MASK_BLOCK_AUDIO from the ear to a point; true
  // when something solid is in the way (the demo traces the world brushes)
  using TraceFn = std::function<bool(const Vec3& from, const Vec3& to)>;
  void SetTrace(TraceFn fn);
  // snd_obscured_gain_dB (Source -2.70)
  void SetObscuredGainDb(float db);
  // snd_musicvolume: the music channel's sounds (PlayMusic) scale by it
  void SetMusicVolume(float v);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  const source::GameFileSystem* fs_ = nullptr;
  SoundScripts scripts_;
  TraceFn trace_;
};

}  // namespace xs::audio
