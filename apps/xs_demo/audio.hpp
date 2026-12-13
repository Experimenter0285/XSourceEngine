// xs_demo: audio output. A mixer sums the sounds that are playing into the stereo
// float stream the platform layer asks for. Sounds are PCM WAV files (8, 16, 24 or
// 32-bit integer, or 32-bit float; mono or stereo), converted once to the device
// rate. The master volume and mute come from the snd_volume and snd_mute variables.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace xs::demo {

// Decodes a PCM WAV file into interleaved stereo float samples at targetRate.
// Resampling is linear: good enough for interface sounds and voices.
inline bool LoadWavStereo(const std::string& path, int targetRate, std::vector<float>& out,
                          std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  std::ifstream in(path, std::ios::binary);
  if (!in) return fail("cannot open " + path);
  std::ostringstream ss;
  ss << in.rdbuf();
  const std::string d = ss.str();
  auto u16 = [&](size_t p) { return (uint32_t)(uint8_t)d[p] | ((uint32_t)(uint8_t)d[p + 1] << 8); };
  auto u32 = [&](size_t p) { return u16(p) | (u16(p + 2) << 16); };
  if (d.size() < 12 || d.compare(0, 4, "RIFF") != 0 || d.compare(8, 4, "WAVE") != 0)
    return fail(path + " is not a WAV file");

  uint32_t channels = 0, rate = 0, bits = 0, format = 0;
  size_t dataAt = 0, dataLen = 0;
  for (size_t p = 12; p + 8 <= d.size();) {
    const std::string id = d.substr(p, 4);
    const uint32_t len = u32(p + 4);
    const size_t body = p + 8;
    if (id == "fmt " && body + 16 <= d.size()) {
      format = u16(body);
      channels = u16(body + 2);
      rate = u32(body + 4);
      bits = u16(body + 14);
      if (format == 0xFFFE && len >= 26 && body + 26 <= d.size()) format = u16(body + 24);
    } else if (id == "data") {
      dataAt = body;
      dataLen = std::min<size_t>(len, d.size() - body);
      break;
    }
    p = body + len + (len & 1);
  }
  const bool isFloat = format == 3;
  if (!(format == 1 || isFloat) || channels < 1 || channels > 2 || rate == 0 || dataAt == 0)
    return fail(path + ": only PCM or float WAV with 1 or 2 channels is supported");
  const size_t bytes = bits / 8;
  if (!((bytes == 1 && !isFloat) || (bytes == 2 && !isFloat) || (bytes == 3 && !isFloat) ||
        (bytes == 4)))
    return fail(path + ": unsupported sample size");

  const size_t frames = dataLen / (bytes * channels);
  std::vector<float> src(frames * 2);
  for (size_t f = 0; f < frames; f++) {
    for (uint32_t c = 0; c < 2; c++) {
      const uint32_t sc = channels == 1 ? 0 : c;
      const size_t p = dataAt + (f * channels + sc) * bytes;
      float v = 0.f;
      if (bytes == 1) {
        v = ((float)(uint8_t)d[p] - 128.f) / 128.f;
      } else if (bytes == 2) {
        v = (float)(int16_t)u16(p) / 32768.f;
      } else if (bytes == 3) {
        int32_t s = (int32_t)((uint32_t)(uint8_t)d[p] | ((uint32_t)(uint8_t)d[p + 1] << 8) |
                              ((uint32_t)(uint8_t)d[p + 2] << 16));
        if (s & 0x800000) s |= (int32_t)0xFF000000;
        v = (float)s / 8388608.f;
      } else if (isFloat) {
        float fv;
        const uint32_t bits32 = u32(p);
        std::memcpy(&fv, &bits32, 4);
        v = fv;
      } else {
        v = (float)(int32_t)u32(p) / 2147483648.f;
      }
      src[f * 2 + c] = v;
    }
  }
  // linear resampling to the device rate
  if (rate == (uint32_t)targetRate || frames < 2) {
    out = src;
    return true;
  }
  const double ratio = (double)rate / (double)targetRate;
  const size_t outFrames = (size_t)((double)frames / ratio);
  out.assign(outFrames * 2, 0.f);
  for (size_t f = 0; f < outFrames; f++) {
    const double pos = f * ratio;
    const size_t i0 = (size_t)pos;
    const size_t i1 = std::min(i0 + 1, frames - 1);
    const float t = (float)(pos - (double)i0);
    for (int c = 0; c < 2; c++)
      out[f * 2 + c] = src[i0 * 2 + c] * (1.f - t) + src[i1 * 2 + c] * t;
  }
  return true;
}

// a sine tone in stereo at the device rate: the test sound of the audio page
inline std::vector<float> ToneStereo(int rate, float hz, float seconds, float amplitude) {
  const size_t n = (size_t)(rate * seconds);
  std::vector<float> out(n * 2);
  for (size_t i = 0; i < n; i++) {
    // fade in and out so the tone does not click
    const float edge = std::min<float>(1.f, std::min<float>((float)i, (float)(n - i)) / (rate * 0.02f));
    const float v = amplitude * edge * std::sin(2.f * 3.14159265f * hz * (float)i / (float)rate);
    out[i * 2] = out[i * 2 + 1] = v;
  }
  return out;
}

class Mixer {
 public:
  // adds a sound to play now (stereo at the device rate)
  void Play(std::vector<float> samples) {
    std::lock_guard<std::mutex> lock(mu_);
    voices_.push_back({std::move(samples), 0});
  }

  // the master level: snd_volume / 100, or 0 when muted
  void SetLevel(float level, bool muted) {
    std::lock_guard<std::mutex> lock(mu_);
    level_ = muted ? 0.f : level;
  }

  void StopAll() {
    std::lock_guard<std::mutex> lock(mu_);
    voices_.clear();
  }

  int Voices() {
    std::lock_guard<std::mutex> lock(mu_);
    return (int)voices_.size();
  }

  // called by the audio device: fills interleaved stereo frames
  void Mix(float* out, int frames) {
    std::lock_guard<std::mutex> lock(mu_);
    std::memset(out, 0, sizeof(float) * 2 * (size_t)frames);
    for (Voice& v : voices_) {
      for (int f = 0; f < frames && v.pos < v.samples.size(); f++, v.pos += 2) {
        out[f * 2] += v.samples[v.pos];
        out[f * 2 + 1] += v.samples[v.pos + 1];
      }
    }
    for (int i = 0; i < frames * 2; i++) {
      const float s = out[i] * level_;
      out[i] = s > 1.f ? 1.f : (s < -1.f ? -1.f : s);
    }
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(),
                                 [](const Voice& v) { return v.pos >= v.samples.size(); }),
                  voices_.end());
  }

 private:
  struct Voice {
    std::vector<float> samples;
    size_t pos;
  };
  std::mutex mu_;
  std::vector<Voice> voices_;
  float level_ = 1.f;
};

// the device callback: the platform layer passes the mixer as the user pointer
inline void MixerCallback(float* out, int frames, void* user) {
  static_cast<Mixer*>(user)->Mix(out, frames);
}

}  // namespace xs::demo
