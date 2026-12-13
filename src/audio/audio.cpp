// xsource: the sound system on OpenAL, see audio.hpp.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include "xsource/audio.hpp"

#ifdef XS_HAVE_MPG123
#include <mpg123.h>
#endif
#include <AL/al.h>
#include <AL/alc.h>
#define AL_ALEXT_PROTOTYPES  // this OpenAL Soft keeps the EFX functions behind it
#include <AL/efx.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#include "xsource/keyvalues.hpp"


namespace xs::audio {

namespace {

uint32_t U32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t U16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
int16_t S16(const uint8_t* p) { return (int16_t)U16(p); }

bool Fail(std::string* err, const std::string& m) {
  if (err) *err = m;
  return false;
}

std::string Lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// Microsoft ADPCM: the standard adaptation table and coefficient pairs
const int kAdaptTable[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};

bool DecodeMsAdpcm(const uint8_t* data, size_t size, int channels, int blockAlign, int samplesPerBlock,
                   const std::vector<std::pair<int, int>>& coefs, std::vector<int16_t>& out) {
  if (channels < 1 || channels > 2 || blockAlign <= 7 * channels || coefs.empty()) return false;
  for (size_t off = 0; off + (size_t)blockAlign <= size; off += (size_t)blockAlign) {
    const uint8_t* b = data + off;
    int pred[2] = {0, 0}, delta[2] = {0, 0}, s1[2] = {0, 0}, s2[2] = {0, 0};
    int c1[2] = {0, 0}, c2[2] = {0, 0};
    size_t p = 0;
    for (int c = 0; c < channels; c++) pred[c] = std::min<int>(b[p++], (int)coefs.size() - 1);
    for (int c = 0; c < channels; c++) { delta[c] = S16(b + p); p += 2; }
    for (int c = 0; c < channels; c++) { s1[c] = S16(b + p); p += 2; }
    for (int c = 0; c < channels; c++) { s2[c] = S16(b + p); p += 2; }
    for (int c = 0; c < channels; c++) { c1[c] = coefs[(size_t)pred[c]].first; c2[c] = coefs[(size_t)pred[c]].second; }
    // the header's two samples come out first, the older one first
    for (int c = 0; c < channels; c++) out.push_back((int16_t)s2[c]);
    for (int c = 0; c < channels; c++) out.push_back((int16_t)s1[c]);
    int produced = 2;
    int ch = 0;
    while (p < (size_t)blockAlign && produced < samplesPerBlock) {
      const uint8_t byte = b[p++];
      for (int half = 0; half < 2; half++) {
        int nib = half == 0 ? (byte >> 4) : (byte & 15);
        const int signedNib = nib >= 8 ? nib - 16 : nib;
        int predSample = (s1[ch] * c1[ch] + s2[ch] * c2[ch]) / 256 + signedNib * delta[ch];
        predSample = std::clamp(predSample, -32768, 32767);
        s2[ch] = s1[ch];
        s1[ch] = predSample;
        delta[ch] = std::max(16, kAdaptTable[nib] * delta[ch] / 256);
        out.push_back((int16_t)predSample);
        if (channels == 2) ch ^= 1;
        if (ch == 0) produced++;
      }
    }
  }
  return true;
}

}  // namespace

bool DecodeWav(const std::vector<uint8_t>& f, Wave& out, std::string* err) {
  out = Wave{};
  if (f.size() < 12 || std::memcmp(f.data(), "RIFF", 4) != 0 || std::memcmp(f.data() + 8, "WAVE", 4) != 0)
    return Fail(err, "not a RIFF WAVE file");
  int format = 0, channels = 0, rate = 0, bits = 0, blockAlign = 0, samplesPerBlock = 0;
  std::vector<std::pair<int, int>> coefs;
  const uint8_t* data = nullptr;
  size_t dataSize = 0;
  bool haveCue = false;
  uint32_t cuePos = 0;
  for (size_t p = 12; p + 8 <= f.size();) {
    const uint8_t* ck = f.data() + p;
    const uint32_t len = U32(ck + 4);
    const size_t body = p + 8;
    if (body + len > f.size()) break;
    if (std::memcmp(ck, "fmt ", 4) == 0 && len >= 16) {
      format = U16(ck + 8);
      channels = U16(ck + 10);
      rate = (int)U32(ck + 12);
      blockAlign = U16(ck + 20);
      bits = U16(ck + 22);
      if (format == 2 && len >= 22) {  // MS ADPCM extension
        samplesPerBlock = U16(ck + 26);
        const int n = U16(ck + 28);
        for (int i = 0; i < n && 30 + i * 4 + 4 <= (int)len + 8; i++)
          coefs.push_back({S16(ck + 30 + i * 4), S16(ck + 32 + i * 4)});
      }
    } else if (std::memcmp(ck, "data", 4) == 0) {
      data = f.data() + body;
      dataSize = len;
    } else if (std::memcmp(ck, "cue ", 4) == 0 && len >= 4 && U32(ck + 8) > 0 && len >= 4 + 24) {
      haveCue = true;
      cuePos = U32(ck + 8 + 4 + 20);  // the first cue point's sample offset
    }
    p = body + len + (len & 1);
  }
  if (!data || channels < 1 || channels > 2 || rate <= 0) return Fail(err, "WAV without fmt/data");
  out.rate = rate;
  out.channels = channels;
  if (format == 1 && bits == 16) {
    out.pcm.resize(dataSize / 2);
    for (size_t i = 0; i < out.pcm.size(); i++) out.pcm[i] = S16(data + i * 2);
  } else if (format == 1 && bits == 8) {
    out.pcm.resize(dataSize);
    for (size_t i = 0; i < dataSize; i++) out.pcm[i] = (int16_t)(((int)data[i] - 128) << 8);
  } else if (format == 2) {
    if (!DecodeMsAdpcm(data, dataSize, channels, blockAlign, samplesPerBlock, coefs, out.pcm))
      return Fail(err, "bad MS ADPCM data");
  } else {
    return Fail(err, "unsupported WAV format " + std::to_string(format) + "/" + std::to_string(bits));
  }
  if (haveCue) out.loopStart = (int)std::min<uint32_t>(cuePos, (uint32_t)(out.pcm.size() / (size_t)channels));
  return true;
}

bool DecodeMp3(const std::vector<uint8_t>& f, Wave& out, std::string* err) {
  out = Wave{};
#ifdef XS_HAVE_MPG123
  static const bool inited = mpg123_init() == MPG123_OK;
  if (!inited) return Fail(err, "mpg123 init failed");
  int e = 0;
  mpg123_handle* h = mpg123_new(nullptr, &e);
  if (!h) return Fail(err, "mpg123_new failed");
  mpg123_param(h, MPG123_FLAGS, MPG123_QUIET, 0.);
  mpg123_format_none(h);
  for (long r : {8000L, 11025L, 12000L, 16000L, 22050L, 24000L, 32000L, 44100L, 48000L})
    mpg123_format(h, r, MPG123_MONO | MPG123_STEREO, MPG123_ENC_SIGNED_16);
  bool ok = mpg123_open_feed(h) == MPG123_OK;
  std::vector<unsigned char> buf(16384);
  size_t done = 0;
  int ret = ok ? mpg123_decode(h, f.data(), f.size(), buf.data(), buf.size(), &done) : MPG123_ERR;
  while (ok) {
    if (ret == MPG123_NEW_FORMAT) {
      long rate = 0;
      int ch = 0, enc = 0;
      mpg123_getformat(h, &rate, &ch, &enc);
      out.rate = (int)rate;
      out.channels = ch;
    }
    for (size_t i = 0; i + 1 < done; i += 2) out.pcm.push_back((int16_t)(buf[i] | (buf[i + 1] << 8)));
    if (ret == MPG123_NEED_MORE || ret == MPG123_DONE || (ret != MPG123_OK && ret != MPG123_NEW_FORMAT)) break;
    ret = mpg123_decode(h, nullptr, 0, buf.data(), buf.size(), &done);
  }
  mpg123_delete(h);
  if (out.pcm.empty() || out.channels < 1 || out.channels > 2 || out.rate <= 0) return Fail(err, "bad MP3 data");
  return true;
#else
  (void)f;
  return Fail(err, "built without MP3 support");
#endif
}

bool DecodeSound(const std::vector<uint8_t>& f, Wave& out, std::string* err) {
  if (f.size() >= 12 && std::memcmp(f.data(), "RIFF", 4) == 0) return DecodeWav(f, out, err);
  return DecodeMp3(f, out, err);
}

std::string StripSoundChars(const std::string& name) {
  size_t i = 0;
  while (i < name.size() && std::strchr("*#@)^<>!?(}$&~`+%", name[i])) i++;
  std::string s = name.substr(i);
  for (char& c : s)
    if (c == '\\') c = '/';
  return s;
}

// soundchars.h: the leading characters of a sound name may carry flags
// ('*' stream, '?' uservox, '!' sentence, '#' drymix, '@' omni, '>' doppler,
// '<' directional, '^' distvariant, ')' spatialstereo, '}' fast pitch).
// TestSoundChar walks them and reports whether the flag char is among them.
static bool IsSoundChar(char c) {
  return c == '*' || c == '?' || c == '!' || c == '#' || c == '@' || c == '>' ||
         c == '<' || c == '^' || c == ')' || c == '}';
}

static bool TestSoundChar(const std::string& name, char c) {
  for (size_t i = 0; i < name.size() && IsSoundChar(name[i]); i++)
    if (name[i] == c) return true;
  return false;
}

// --- the entity channels ----------------------------------------------------

int chan::Parse(const std::string& nameIn) {
  std::string s = Lower(nameIn);
  if (s.rfind("chan_", 0) == 0) s.erase(0, 5);
  if (s == "replace") return -1;  // CHAN_REPLACE (-1)
  if (s == "auto") return kAuto;
  if (s == "weapon") return kWeapon;
  if (s == "voice") return kVoice;
  if (s == "item") return kItem;
  if (s == "body") return kBody;
  if (s == "stream") return kStream;
  if (s == "static") return kStatic;
  if (s == "voice2") return kVoice2;
  // a numeric channel: only digits count ("nonsense" is not CHAN_AUTO)
  const char* cs = s.c_str();
  char* end = nullptr;
  const long n = std::strtol(cs, &end, 10);
  return end != cs && end && *end == '\0' && n >= 0 && n < 256 ? (int)n : -1;
}

// --- the gain over distance (engine/sound_shared.cpp) ------------------------

static float GainFromMult(float gain, float distMult, float dist, const GainParams& p) {
  if (distMult <= 0.f) return gain;  // SND_GetGain: no dist_mult -> the plain gain
  // the foliage's extra dB loss (0.22 dB per 100 ft at 1000 Hz, 2 dB dense)
  const float additionalDbLoss = p.foliage * (dist / 1200.f);
  const float additionalDistMult = std::pow(10.f, additionalDbLoss / 20.f);
  const float relativeDist = dist * distMult * additionalDistMult;
  if (relativeDist > 0.1f) gain *= 1.f / relativeDist;
  else gain *= 10.f;
  if (gain > 0.5f) {  // the compression towards 1 above the threshold
    float power = 2.5f;  // SND_GAIN_COMP_EXP_MAX
    // sndlvl back from dist_mult, the curve flattens for loud sounds (90..140 dB)
    const float sndlvl = distMult > 0.f
                             ? 20.f * std::log10(std::pow(10.f, p.refdb / 20.f) /
                                                 (distMult * p.refdist))
                             : 0.f;
    if (sndlvl > 90.f) power = 2.5f + (sndlvl - 90.f) * (0.8f - 2.5f) / (140.f - 90.f);
    const float y = -1.f / (std::pow(0.5f, power) * (0.5f - 1.f));
    gain = (1.f - 1.f / (y * std::pow(gain, power))) * p.gainMax;
  }
  if (gain < p.gainMin) {  // fades out over the distance it took to fall to gainMin
    gain = p.gainMin * (2.f - relativeDist * p.gainMin);
    if (gain <= 0.f) gain = 0.001f;  // don't propagate 0 gain
  }
  return gain;
}

float GainForDistance(const GainParams& p, float soundlevel, float dist) {
  if (soundlevel <= 0.f) return p.gain;  // SNDLVL_NONE: everywhere at the base gain
  const float distMult = (std::pow(10.f, p.refdb / 20.f) / std::pow(10.f, soundlevel / 20.f)) / p.refdist;
  return GainFromMult(p.gain, distMult, dist, p);
}

float GainForDistance(float soundlevel, float dist) {
  GainParams def;
  return GainForDistance(def, soundlevel, dist);
}

// --- the DSP presets (scripts/dsp_presets.txt) -------------------------------

// one "{ ... }" block's fields split by whitespace, "//" comments skipped;
// stray text between blocks is ignored
static bool ScanBlock(const char*& s, std::vector<std::string>& out) {
  bool found = false;
  while (*s) {
    if (s[0] == '/' && s[1] == '/') {
      while (*s && *s != '\n') s++;
      continue;
    }
    if (*s == '{') {
      found = true;
      s++;
      break;
    }
    s++;
  }
  if (!found) return false;
  int depth = 1;
  std::string tok;
  while (*s) {
    if (s[0] == '/' && s[1] == '/') {
      while (*s && *s != '\n') s++;
      continue;
    }
    const char c = *s++;
    if (c == '{') {
      depth++;
      if (!tok.empty()) {  // a brace is not a token's part ("{0" would break the type)
        out.push_back(tok);
        tok.clear();
      }
      continue;
    }
    if (c == '}') {
      depth--;
      if (!tok.empty()) {
        out.push_back(tok);
        tok.clear();
      }
      if (depth <= 0) break;
      continue;
    }
    if (std::isspace((unsigned char)c)) {
      if (!tok.empty()) {
        out.push_back(tok);
        tok.clear();
      }
      continue;
    }
    tok.push_back(c);
  }
  if (!tok.empty()) out.push_back(tok);
  return depth == 0;
}

bool ParseDspPresets(const std::string& text, std::map<int, DspPreset>& out) {
  const char* s = text.c_str();
  std::vector<std::string> toks;
  // one block per call; the nested processor braces flatten in order
  while (ScanBlock(s, toks)) {
    if (toks.size() >= 6) {
      DspPreset p;
      p.index = std::atoi(toks[0].c_str());
      p.mixMin = (float)std::atof(toks[2].c_str());
      p.mixMax = (float)std::atof(toks[3].c_str());
      p.duration = (float)std::atof(toks[4].c_str());
      p.fadeTime = (float)std::atof(toks[5].c_str());
      if (toks.size() >= 8) {
        p.dbMin = (float)std::atof(toks[6].c_str());
        p.dbMixDrop = (float)std::atof(toks[7].c_str());
      }
      // the processors follow the 8 header fields: a type token then numbers
      size_t i = toks.size() >= 8 ? 8 : 6;
      while (i < toks.size()) {
        DspPreset::Proc pr;
        pr.type = toks[i++];
        if (pr.type == "0") pr.type = "NULL";
        while (i < toks.size() && pr.params.size() < 16) {
          char* end = nullptr;
          const float v = std::strtof(toks[i].c_str(), &end);
          if (end && *end == '\0') {
            pr.params.push_back(v);
            i++;
            continue;
          }
          break;
        }
        p.procs.push_back(pr);
      }
      out[p.index] = p;
    }
    toks.clear();
  }
  return !out.empty();
}

// --- soundscripts ----------------------------------------------------------

float ParseSoundlevel(const std::string& v) {
  std::string s = Lower(v);
  if (s == "sndlvl_none") return 0.f;
  if (s == "sndlvl_norm") return 75.f;
  if (s == "sndlvl_idle") return 60.f;
  if (s == "sndlvl_talking") return 80.f;
  if (s == "sndlvl_static") return 66.f;
  if (s == "sndlvl_statement") return 70.f;
  if (s == "sndlvl_gunfire") return 140.f;
  if (s.rfind("sndlvl_", 0) == 0) {  // SNDLVL_75dB
    return (float)std::atof(s.c_str() + 7);
  }
  return (float)std::atof(s.c_str());
}

static void ParseRange(const std::string& v, const char* normName, float norm, float& lo, float& hi) {
  std::string s = Lower(v);
  auto one = [&](const std::string& t) {
    std::string u = t;
    while (!u.empty() && u[0] == ' ') u.erase(0, 1);
    if (Lower(u).rfind(normName, 0) == 0) return norm;
    if (Lower(u) == "pitch_low") return 95.f;
    if (Lower(u) == "pitch_high") return 120.f;
    return (float)std::atof(u.c_str());
  };
  const size_t comma = s.find(',');
  if (comma == std::string::npos) lo = hi = one(s);
  else { lo = one(s.substr(0, comma)); hi = one(s.substr(comma + 1)); }
}

bool SoundScripts::LoadFile(const source::GameFileSystem& fs, const std::string& path) {
  std::vector<uint8_t> b;
  if (!fs.ReadFile(path, b)) return false;
  std::vector<kv::Node> top;
  if (!kv::Parse(std::string(b.begin(), b.end()), top)) return false;
  for (const kv::Node& e : top) {
    if (!e.isBlock) continue;
    SoundScript sc;
    for (const kv::Node& k : e.children) {
      const std::string key = Lower(k.key);
      if (key == "wave" && !k.isBlock) sc.waves.push_back(k.value);
      else if (key == "rndwave" && k.isBlock)
        for (const kv::Node& w : k.children) if (!w.isBlock) sc.waves.push_back(w.value);
      else if (key == "volume") { ParseRange(k.value, "vol_norm", 1.f, sc.volumeMin, sc.volume); }
      else if (key == "pitch") ParseRange(k.value, "pitch_norm", 100.f, sc.pitchMin, sc.pitchMax);
      else if (key == "soundlevel" || key == "attenuation") {
        if (key == "attenuation") {  // the older key: ATTN_* -> a soundlevel
          const float a = Lower(k.value) == "attn_none" ? 0.f : Lower(k.value) == "attn_static" ? 1.25f
                        : Lower(k.value) == "attn_idle" ? 2.f : Lower(k.value) == "attn_norm" ? 0.8f
                                                                                       : (float)std::atof(k.value.c_str());
          sc.soundlevel = a > 0.f ? 50.f + 20.f / a : 0.f;
        } else {
          sc.soundlevel = ParseSoundlevel(k.value);
        }
      } else if (key == "channel") sc.channel = chan::Parse(k.value);
    }
    if (!sc.waves.empty()) scripts_[Lower(e.key)] = sc;
  }
  return true;
}

bool SoundScripts::Load(const source::GameFileSystem& fs, std::string* err) {
  std::vector<uint8_t> b;
  if (!fs.ReadFile("scripts/game_sounds_manifest.txt", b)) return Fail(err, "no scripts/game_sounds_manifest.txt");
  std::vector<kv::Node> top;
  if (!kv::Parse(std::string(b.begin(), b.end()), top)) return Fail(err, "bad manifest");
  for (const kv::Node& m : top)
    for (const kv::Node& n : m.children)
      if (!n.isBlock) LoadFile(fs, n.value);
  return true;
}

const SoundScript* SoundScripts::Find(const std::string& name) const {
  auto it = scripts_.find(Lower(name));
  return it == scripts_.end() ? nullptr : &it->second;
}

// --- the engine ------------------------------------------------------------

// dB -> linear gain (snd_dma.cpp's dB_To_Gain)
static float DbToGain(float db) { return std::pow(10.f, db / 20.f); }

// the sound's approximate radius from its dB (dB_To_Radius: 2..20 feet over 60..140 dB)
static float DbToRadius(float db) {
  constexpr float kMax = 20.f * 12.f, kMin = 2.f * 12.f;
  return kMin + (kMax - kMin) * (db - 60.f) / (140.f - 60.f);
}

struct AudioEngine::Impl {
  ALCdevice* dev = nullptr;
  ALCcontext* ctx = nullptr;
  // EFX (ALC_EXT_EFX): one reverb effect slot is the Source dsp_room bus
  bool efx = false;
  ALuint reverb = 0, slot = 0;
  struct Buf {
    ALuint once = 0, loop = 0;  // the head (to the loop point) and the loop part
    bool loops = false;
    bool dryMix = false;  // '#' in the name: music, no reverb, no obscuring
  };
  std::map<std::string, Buf> buffers;  // by file path; once == 0: failed
  struct Src {
    ALuint src = 0;
    ALuint filter = 0;       // the direct path's filter (the dry part of dspmix)
    ALuint sendFilter = 0;   // the room bus's filter (the wet part of dspmix)
    Vec3 pos;
    float volume = 1.f, soundlevel = 75.f;
    bool local = false;   // SNDLVL_NONE: plays everywhere, no obscuring, no reverb
    bool music = false;   // dry mix: gain * snd_musicvolume
    bool player = false;  // the local player's sound (no obscuring)
    int owner = 0, channel = chan::kAuto;
    // the obscured gain (SND_GetGainObscured)
    bool traced = false;          // the first spatialization always traces
    bool tracedThisFrame = false;
    float obGain = 1.f, obTarget = 1.f, obInc = 0.f;
    // the reverb send (the preset's mix range, picked at the first spatialize)
    float mixMin = -1.f, mixMax = -1.f;
    // the last wet mix written to the EFX filters: alFilterf() is a driver
    // sync on some OpenAL implementations, so skip it when nothing changed
    float lastWet = -1.f;
    float lastGain = -1.f;
  };
  std::map<uint32_t, Src> sources;
  std::map<uint32_t, bool> loopPending;  // cue-looped sounds still playing their head
  std::map<std::pair<int, int>, uint32_t> byChannel;  // (owner, channel) -> handle
  uint32_t next = 1;
  Vec3 listener;
  float master = 1.f;
  bool mute = false;
  float musicVolume = 1.f;  // snd_musicvolume
  GainParams gainP;         // snd_refdb, snd_gain, ...
  // the room reverb
  int presetIndex = -1;
  DspPreset preset;
  float dspVolume = 1.f;  // dsp_volume
  bool dspOff = false;    // dsp_off
  float obscuredDb = -2.70f;  // snd_obscured_gain_dB
  int traceCount = 0;     // the obscuring traces of this frame (SND_TRACE_UPDATE_MAX 2)
  std::mt19937 rng{1234};

  bool Init(std::string* err) {
    dev = alcOpenDevice(nullptr);
    if (!dev) return Fail(err, "no OpenAL device");
    if (alcIsExtensionPresent(dev, "ALC_EXT_EFX")) {
      // one auxiliary send per source is the room reverb bus
      ALCint attrs[] = {ALC_MAX_AUXILIARY_SENDS, 1, 0};
      ctx = alcCreateContext(dev, attrs);
    }
    if (!ctx) ctx = alcCreateContext(dev, nullptr);
    if (!ctx || alcMakeContextCurrent(ctx) != AL_TRUE) {
      if (ctx) {
        alcDestroyContext(ctx);
        ctx = nullptr;
      }
      return Fail(err, "no OpenAL context");
    }
    efx = alcIsExtensionPresent(dev, "ALC_EXT_EFX") == AL_TRUE &&
          alIsExtensionPresent("AL_EXT_EFX") == AL_TRUE;
    if (efx) {
      alGenEffects(1, &reverb);
      alEffecti(reverb, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
      alGenAuxiliaryEffectSlots(1, &slot);
      alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, (ALint)reverb);
      if (alGetError() != AL_NO_ERROR) {
        efx = false;
        alDeleteEffects(1, &reverb);
        alDeleteAuxiliaryEffectSlots(1, &slot);
        reverb = slot = 0;
      }
    }
    alDistanceModel(AL_NONE);  // the gain is Source's, OpenAL only pans
    return true;
  }

  // applies the preset to the EFX reverb. Source's own DSP renders the preset's
  // processors (RVA parallel reverbs, DFR diffusors, ...); OpenAL has a standard
  // reverb, so the first RVA processor approximates it: the delay length comes
  // from the room size, the decay time from the feedback, the cutoff is the
  // processor's lowpass, the gains follow the feedback and output gain.
  void ApplyPreset(int index, const DspPreset* forced = nullptr) {
    presetIndex = index;
    if (!efx) return;
    const DspPreset* p = forced;
    if (!p && index > 0) {
      static std::map<int, DspPreset> cache;
      static bool loaded = false;
      if (!loaded && fsOwner) {
        loaded = true;
        if (std::vector<uint8_t> b; fsOwner->ReadFile("scripts/dsp_presets.txt", b))
          ParseDspPresets(std::string(b.begin(), b.end()), cache);
      }
      auto it = cache.find(index);
      if (it != cache.end()) p = &it->second;
    }
    if (p) preset = *p;
    if (index <= 0 || !p) {  // NULL preset: everything dry
      preset.mixMin = preset.mixMax = 0.f;
      return;
    }
    // the first RVA processor (the parallel reverbs)
    const DspPreset::Proc* rva = nullptr;
    bool diffusor = false;
    for (const DspPreset::Proc& pr : p->procs) {
      if (pr.type == "RVA" && !rva) rva = &pr;
      if (pr.type == "DFR") diffusor = true;
    }
    const float size = rva && rva->params.size() > 0 ? rva->params[0] : 80.f;   // feet
    const float fb = rva && rva->params.size() > 3 ? rva->params[3] : 0.9f;    // feedback
    const float out = rva && rva->params.size() > 4 ? rva->params[4] : 1.f;    // output gain
    const float cutoff = rva && rva->params.size() > 5 ? rva->params[5] : 4000.f;
    // -60 dB of decay from the feedback over delay lines of the room's length
    const float delaySec = std::clamp(size * 12.f / 13080.f, 0.01f, 0.5f);
    const float passDb = fb > 0.f && fb < 1.f ? -20.f * std::log10(fb) : 1.f;
    const float decay = std::clamp(60.f / std::max(0.01f, passDb) * delaySec, 0.1f, 15.f);
    // the cutoff is the processor's lowpass: with the standard reverb it maps
    // to how much faster the highs decay (a low cutoff: muffled highs)
    const float decayHf = std::clamp(cutoff / 5000.f, 0.1f, 1.f);
    alEffectf(reverb, AL_REVERB_DENSITY, 1.f);
    alEffectf(reverb, AL_REVERB_DIFFUSION, diffusor ? 0.8f : 0.7f);
    alEffectf(reverb, AL_REVERB_DECAY_TIME, decay);
    alEffectf(reverb, AL_REVERB_DECAY_HFRATIO, decayHf);
    alEffectf(reverb, AL_REVERB_DECAY_HFLIMIT, 5.f);
    alEffectf(reverb, AL_REVERB_GAIN, std::clamp(0.30f * out, 0.05f, 1.f));
    alEffectf(reverb, AL_REVERB_REFLECTIONS_GAIN, std::clamp(0.25f * fb, 0.05f, 1.f));
    alEffectf(reverb, AL_REVERB_LATE_REVERB_GAIN, std::clamp(0.6f * fb, 0.05f, 1.f));
    alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, (ALint)reverb);

    if (std::getenv("XS_SOUNDDIAG"))
      std::printf("[audio] dsp preset %d: RVA size %g fb %g cutoff %g -> decay %.2f s\n", index, size, fb,
                  cutoff, decay);
  }

  // the source's wet part (SND_GetDspMix), picked once per sound at its start
  void PickDspMix(Src& s) {
    if (s.mixMin >= 0.f) return;
    float mn = preset.mixMin, mx = preset.mixMax;
    // quiet sounds (below dsp_db_min) drop by dsp_db_mixdrop
    if (s.soundlevel > 0.f && s.soundlevel <= preset.dbMin) {
      mn *= preset.dbMixDrop;
      mx *= preset.dbMixDrop;
    }
    s.mixMin = mn;
    s.mixMax = mx;
  }

  // the obscuring state machine (SND_GetGainObscured + SND_FadeToNewGain)
  float ObscuredGain(Src& s, float dt) {
    if (s.local || s.music || s.player || s.soundlevel <= 0.f) return 1.f;
    const bool first = !s.traced;
    // short one-shots trace once; loops and long waves go round-robin, at most
    // 2 channels per frame (SND_TRACE_UPDATE_MAX)
    const bool longWave = s.channel == chan::kStatic || s.channel == chan::kStream;
    if (!first && !(longWave || s.channel == chan::kVoice) && traceCount >= 2) {
      return Fade(s, dt);
    }
    if (!first) {
      if (traceCount >= 2) return Fade(s, dt);
      traceCount++;
    }
    s.traced = true;
    s.tracedThisFrame = true;
    if (!traceFn || !*traceFn) {
      s.obTarget = 1.f;
      return Fade(s, dt);
    }
    const Vec3& ear = listener;
    float gain = 1.f;
    const bool blocked = (*traceFn)(ear, s.pos);
    if (blocked) {
      // the centre is hidden: 4 points on the radius diagonals, one clear point
      // still counts as visible (count > 1 drops the gain)
      const float sndlvl = s.soundlevel;
      const float radius = DbToRadius(std::clamp(sndlvl, 60.f, 140.f));
      Vec3 fwd = s.pos - ear;
      const float len = fwd.Length();
      if (len > 1e-4f) fwd = fwd * (1.f / len);
      Vec3 right = std::abs(fwd.z) < 0.99f ? Vec3(-fwd.y, fwd.x, 0.f) : Vec3(1.f, 0.f, 0.f);
      {
        const float rl = right.Length();
        if (rl > 1e-6f) right = right * (1.f / rl);
      }
      Vec3 up = right.Cross(fwd);
      {
        const float ul = up.Length();
        if (ul > 1e-6f) up = up * (1.f / ul);
      }
      if (s.pos.z > ear.z + 10.f * 12.f) up.z = -up.z;  // above: the diagonals go down
      Vec3 vL = up + right, vR = up - right;
      for (Vec3* v : {&vL, &vR}) {
        const float l = v->Length();
        if (l > 1e-6f) *v = *v * (1.f / l);
      }
      const Vec3 ends[4] = {s.pos + vL * (radius * 0.5f), s.pos + vR * (radius * 0.5f),
                            s.pos + vL * radius, s.pos + vR * radius};
      int count = 0;
      for (const Vec3& e : ends)
        if ((*traceFn)(ear, e)) {
          count++;
          if (count > 1) gain *= DbToGain(obscuredDb);
        }
    }
    s.obTarget = gain;
    return Fade(s, dt);
  }

  // SND_FadeToNewGain: the obscured gain approaches its target over 0.25 s
  float Fade(Src& s, float dt) const {
    if (std::fabs(s.obTarget - s.obGain) < 0.01f) {
      s.obGain = s.obTarget;
      return s.obGain;
    }
    const float speed = (dt / 0.25f) * (s.obTarget - s.obGain);
    s.obInc = std::fabs(speed);
    s.obGain = std::fabs(s.obTarget - s.obGain) > 0.01f
                   ? (s.obTarget > s.obGain ? std::min(s.obTarget, s.obGain + s.obInc)
                                            : std::max(s.obTarget, s.obGain - s.obInc))
                   : s.obTarget;
    return s.obGain;
  }

  const source::GameFileSystem* fsOwner = nullptr;
  std::function<bool(const Vec3&, const Vec3&)>* traceFn = nullptr;
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}

AudioEngine::~AudioEngine() {
  if (!impl_->ctx) return;
  StopAll();
  for (auto& [k, b] : impl_->buffers) {
    if (b.once) alDeleteBuffers(1, &b.once);
    if (b.loop) alDeleteBuffers(1, &b.loop);
  }
  if (impl_->efx) {
    alDeleteEffects(1, &impl_->reverb);
    alDeleteAuxiliaryEffectSlots(1, &impl_->slot);
  }
  alcMakeContextCurrent(nullptr);
  alcDestroyContext(impl_->ctx);
  alcCloseDevice(impl_->dev);
}

bool AudioEngine::Init(std::string* err) { return impl_->Init(err); }

bool AudioEngine::Ok() const { return impl_->ctx != nullptr; }

void AudioEngine::SetListener(const Vec3& pos, const Vec3& f, const Vec3& u) {
  if (!Ok()) return;
  impl_->listener = pos;
  alListener3f(AL_POSITION, pos.x, pos.y, pos.z);
  const float o[6] = {f.x, f.y, f.z, u.x, u.y, u.z};
  alListenerfv(AL_ORIENTATION, o);
}

void AudioEngine::SetMaster(float volume, bool mute) {
  impl_->master = std::clamp(volume, 0.f, 1.f);
  impl_->mute = mute;
  if (Ok()) alListenerf(AL_GAIN, mute ? 0.f : impl_->master);
}

uint32_t AudioEngine::Emit(const std::string& nameOrFile, const Vec3& pos, float volume, float soundlevel,
                           float pitch, bool loop, bool noLoop, bool scriptVolume, int owner, int channel,
                           bool music, bool player) {
  if (!Ok() || !fs_) return 0;
  // a soundscript name first, else a file
  std::string file = nameOrFile;
  float vol = volume, lvl = soundlevel >= 0.f ? soundlevel : 75.f, pit = pitch > 0.f ? pitch : 100.f;
  const SoundScript* sc = scripts_.Find(nameOrFile);
  if (sc) {
    std::uniform_int_distribution<size_t> pick(0, sc->waves.size() - 1);
    file = sc->waves[pick(impl_->rng)];
    std::uniform_real_distribution<float> vr(std::min(sc->volumeMin, sc->volume), std::max(sc->volumeMin, sc->volume));
    if (scriptVolume) vol *= vr(impl_->rng);
    if (soundlevel < 0.f) lvl = sc->soundlevel;
    if (pitch <= 0.f) {
      std::uniform_real_distribution<float> pr(std::min(sc->pitchMin, sc->pitchMax), std::max(sc->pitchMin, sc->pitchMax));
      pit = pr(impl_->rng);
    }
  }
  const std::string path = "sound/" + StripSoundChars(file);
  auto it = impl_->buffers.find(Lower(path));
  if (it == impl_->buffers.end()) {
    Impl::Buf buf;
    std::vector<uint8_t> bytes;
    Wave w;
    std::string werr;
    if (fs_->ReadFile(path, bytes) && DecodeSound(bytes, w, &werr) && !w.pcm.empty()) {
      // '#' in the leading sound characters is a dry mix: no dsp (music)
      buf.dryMix = TestSoundChar(file, '#');
      const ALenum fmt = w.channels == 2 ? AL_FORMAT_STEREO16 : AL_FORMAT_MONO16;
      const size_t frames = w.pcm.size() / (size_t)w.channels;
      const size_t head = w.loopStart > 0 ? (size_t)w.loopStart : (w.loopStart == 0 ? 0 : frames);
      if (head > 0) {
        alGenBuffers(1, &buf.once);
        alBufferData(buf.once, fmt, w.pcm.data(), (ALsizei)(head * (size_t)w.channels * 2), w.rate);
      }
      if (w.loopStart >= 0 && head < frames) {
        alGenBuffers(1, &buf.loop);
        alBufferData(buf.loop, fmt, w.pcm.data() + head * (size_t)w.channels,
                     (ALsizei)((frames - head) * (size_t)w.channels * 2), w.rate);
        buf.loops = true;
      }
    } else {
      static int reported = 0;
      if (reported++ < 10) std::printf("[audio] %s: %s\n", path.c_str(), werr.empty() ? "not found" : werr.c_str());
    }
    it = impl_->buffers.emplace(Lower(path), buf).first;
  }
  const Impl::Buf& buf = it->second;
  if (!buf.once && !buf.loop) return 0;
  Impl::Src s;
  alGenSources(1, &s.src);
  const bool looping = (buf.loops || loop) && !noLoop;
  if (buf.once && !(looping && !buf.loop)) alSourceQueueBuffers(s.src, 1, &buf.once);
  if (looping) {
    // the head plays once, the loop part repeats: queue it and loop the source
    // once only the loop part is left (Update switches AL_LOOPING on)
    const ALuint lb = buf.loop ? buf.loop : buf.once;
    if (!buf.once || !buf.loop) {
      alSourceQueueBuffers(s.src, 1, &lb);
      alSourcei(s.src, AL_LOOPING, AL_TRUE);
    } else {
      alSourceQueueBuffers(s.src, 1, &lb);
    }
  }
  s.pos = pos;
  s.volume = vol;
  s.soundlevel = lvl;
  s.local = lvl <= 0.f;
  s.owner = owner;
  s.music = music || buf.dryMix;
  s.player = player;
  // '#' anywhere in the leading sound characters is a dry mix (no reverb)
  s.channel = channel >= 0 ? channel : (sc ? sc->channel : chan::kAuto);
  alSourcef(s.src, AL_PITCH, std::clamp(pit / 100.f, 0.05f, 4.f));
  alSourcei(s.src, AL_SOURCE_RELATIVE, s.local ? AL_TRUE : AL_FALSE);
  if (s.local) alSource3f(s.src, AL_POSITION, 0.f, 0.f, 0.f);
  else alSource3f(s.src, AL_POSITION, pos.x, pos.y, pos.z);
  const float d = (pos - impl_->listener).Length();
  float g = GainForDistance(impl_->gainP, lvl, d);
  if (s.player && s.channel == chan::kWeapon) g *= DbToGain(2.f);  // SND_GAIN_PLAYER_WEAPON_DB
  alSourcef(s.src, AL_GAIN, std::min(1.26f, vol * g));
  if (impl_->efx) {
    // the direct path and the room bus (SND_BUFFER_FACING / SOUND_BUFFER_ROOM):
    // a lowpass filter on each path carries the dry and wet parts of dspmix
    alGenFilters(1, &s.filter);
    alFilteri(s.filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
    alFilterf(s.filter, AL_LOWPASS_GAIN, 1.f);
    alFilterf(s.filter, AL_LOWPASS_GAINHF, 1.f);
    alGenFilters(1, &s.sendFilter);
    alFilteri(s.sendFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
    alFilterf(s.sendFilter, AL_LOWPASS_GAIN, 0.f);
    alFilterf(s.sendFilter, AL_LOWPASS_GAINHF, 1.f);
    alSource3i(s.src, AL_DIRECT_FILTER, (ALint)s.filter, 0, 0);
    alSource3i(s.src, AL_AUXILIARY_SEND_FILTER, (ALint)impl_->slot, (ALint)s.sendFilter, 0);
  }
  alSourcePlay(s.src);
  const uint32_t h = impl_->next++;
  impl_->sources[h] = s;
  if (looping && buf.once && buf.loop) impl_->loopPending[h] = true;
  // SND_StealDynamicChannel: a new sound on the same entity and channel (not
  // CHAN_AUTO) always overrides the old one
  if (s.channel != chan::kAuto) {
    auto old = impl_->byChannel.find({s.owner, s.channel});
    if (old != impl_->byChannel.end() && old->second != h) Stop(old->second);
    impl_->byChannel[{s.owner, s.channel}] = h;
  }
  return h;
}

uint32_t AudioEngine::PlayLocal(const std::string& nameOrFile, float volume) {
  return Emit(nameOrFile, impl_->listener, volume, 0.f, -1.f, false, false, true, 0, -1, false, true);
}

uint32_t AudioEngine::PlayMusic(const std::string& nameOrFile, float volume) {
  return Emit(nameOrFile, impl_->listener, volume, 0.f, -1.f, false, false, true, 0, chan::kAuto, true, true);
}

void AudioEngine::SetVolume(uint32_t h, float volume) {
  auto it = impl_->sources.find(h);
  if (it != impl_->sources.end()) it->second.volume = std::max(0.f, volume);
}

void AudioEngine::Stop(uint32_t h) {
  auto it = impl_->sources.find(h);
  if (it == impl_->sources.end()) return;
  alSourceStop(it->second.src);
  if (it->second.filter) {
    alSourcei(it->second.src, AL_DIRECT_FILTER, 0);
    alDeleteFilters(1, &it->second.filter);
  }
  if (it->second.sendFilter) alDeleteFilters(1, &it->second.sendFilter);
  alDeleteSources(1, &it->second.src);
  if (it->second.channel != chan::kAuto)
    impl_->byChannel.erase({it->second.owner, it->second.channel});
  impl_->sources.erase(it);
  impl_->loopPending.erase(h);
}

void AudioEngine::StopAll() {
  std::vector<uint32_t> hs;
  for (auto& [h, s] : impl_->sources) hs.push_back(h);
  for (uint32_t h : hs) Stop(h);
  impl_->byChannel.clear();
}

bool AudioEngine::Playing(uint32_t h) const { return impl_->sources.count(h) != 0; }

void AudioEngine::SetPosition(uint32_t h, const Vec3& pos) {
  auto it = impl_->sources.find(h);
  if (it == impl_->sources.end()) return;
  it->second.pos = pos;
  if (!it->second.local) alSource3f(it->second.src, AL_POSITION, pos.x, pos.y, pos.z);
}

void AudioEngine::Update(float dt) {
  if (!Ok()) return;
  impl_->traceCount = 0;
  for (auto& [h, s] : impl_->sources) s.tracedThisFrame = false;
  std::vector<uint32_t> done;
  for (auto& [h, s] : impl_->sources) {
    ALint state = 0;
    alGetSourcei(s.src, AL_SOURCE_STATE, &state);
    // a cue-looped sound: once the head buffer is played, loop the rest
    if (impl_->loopPending.count(h)) {
      ALint processed = 0;
      alGetSourcei(s.src, AL_BUFFERS_PROCESSED, &processed);
      if (processed > 0) {
        ALuint b = 0;
        alSourceUnqueueBuffers(s.src, 1, &b);
        alSourcei(s.src, AL_LOOPING, AL_TRUE);
        impl_->loopPending.erase(h);
      }
    }
    if (state == AL_STOPPED) { done.push_back(h); continue; }
    const float d = (s.pos - impl_->listener).Length();
    float g = 1.f;
    if (!s.local) {
      g = GainForDistance(impl_->gainP, s.soundlevel, d);
      if (s.player && s.channel == chan::kWeapon) g *= DbToGain(2.f);
      g *= impl_->ObscuredGain(s, dt);
      g = std::min(1.26f, s.volume * g);
    } else {
      g = std::min(1.26f, s.volume * (s.music ? impl_->musicVolume : 1.f));
    }
    // alSourcef(AL_GAIN) also syncs with the driver on some backends; the
    // listener and the sources rarely change gain between consecutive frames
    if (std::fabs(g - s.lastGain) > 0.005f) {
      alSourcef(s.src, AL_GAIN, g);
      s.lastGain = g;
    }
    // the room bus: dspmix over the distance, dsp_volume scales it, dsp_off
    // turns it off; local (everywhere) and music sounds stay dry
    float wet = 0.f;
    if (impl_->efx && !impl_->dspOff && !s.local && !s.music &&
        !(impl_->preset.mixMin <= 0.f && impl_->preset.mixMax <= 0.f)) {
      impl_->PickDspMix(s);
      const float distMin = 0.f, distMax = 1440.f;  // dsp_dist_min / dsp_dist_max
      const float t = std::clamp((d - distMin) / (distMax - distMin), 0.f, 1.f);
      wet = std::min(1.f, (s.mixMin + (s.mixMax - s.mixMin) * t) * impl_->dspVolume);
    }
    if (impl_->efx && std::fabs(wet - s.lastWet) > 0.005f) {
      alFilterf(s.filter, AL_LOWPASS_GAIN, 1.f - wet);  // the dry part
      alFilterf(s.sendFilter, AL_LOWPASS_GAIN, wet);    // the wet part
      s.lastWet = wet;
    }
  }
  for (uint32_t h : done) Stop(h);
  if (std::getenv("XS_SOUNDDIAG")) {
    static double next = 0.0;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now > next) {
      next = now + 2.0;
      std::printf("[audio] %d sources, %d obscuring traces this frame\n",
                  (int)impl_->sources.size(), impl_->traceCount);
    }
  }
}

size_t AudioEngine::ActiveCount() const { return impl_->sources.size(); }

void AudioEngine::SetFileSystem(const source::GameFileSystem* fs) {
  fs_ = fs;
  impl_->fsOwner = fs;
}

void AudioEngine::SetGainParams(const GainParams& p) { impl_->gainP = p; }

void AudioEngine::SetReverbPreset(int preset, const DspPreset* p) {
  impl_->ApplyPreset(preset, p);
}

void AudioEngine::SetDspVolume(float v) { impl_->dspVolume = std::clamp(v, 0.f, 2.f); }

void AudioEngine::SetDspOff(bool off) { impl_->dspOff = off; }

int AudioEngine::CurrentReverbPreset() const { return impl_->presetIndex; }

void AudioEngine::SetObscuredGainDb(float db) { impl_->obscuredDb = db; }

void AudioEngine::SetMusicVolume(float v) { impl_->musicVolume = std::clamp(v, 0.f, 1.f); }

void AudioEngine::SetTrace(TraceFn fn) {
  trace_ = std::move(fn);
  impl_->traceFn = &trace_;
}

}  // namespace xs::audio
