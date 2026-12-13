// The sound system without a device: WAV decoding (PCM, MS ADPCM, cue loops),
// Source's gain over distance, sound-name characters. Synthetic data only.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "xsource/audio.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
void Put32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
void Put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }
void Tag(std::vector<uint8_t>& b, const char* t) { b.insert(b.end(), t, t + 4); }

std::vector<uint8_t> Wav(int format, int channels, int rate, int bits, int blockAlign,
                         const std::vector<uint8_t>& fmtExtra, const std::vector<uint8_t>& data, int cue) {
  std::vector<uint8_t> body;
  Tag(body, "WAVE");
  Tag(body, "fmt ");
  Put32(body, (uint32_t)(16 + fmtExtra.size()));
  Put16(body, (uint16_t)format); Put16(body, (uint16_t)channels); Put32(body, (uint32_t)rate);
  Put32(body, (uint32_t)(rate * blockAlign)); Put16(body, (uint16_t)blockAlign); Put16(body, (uint16_t)bits);
  body.insert(body.end(), fmtExtra.begin(), fmtExtra.end());
  if (cue >= 0) {
    Tag(body, "cue "); Put32(body, 4 + 24); Put32(body, 1);
    Put32(body, 1); Put32(body, 0); Tag(body, "data"); Put32(body, 0); Put32(body, 0); Put32(body, (uint32_t)cue);
  }
  Tag(body, "data"); Put32(body, (uint32_t)data.size());
  body.insert(body.end(), data.begin(), data.end());
  if (data.size() & 1) body.push_back(0);
  std::vector<uint8_t> f;
  Tag(f, "RIFF"); Put32(f, (uint32_t)body.size());
  f.insert(f.end(), body.begin(), body.end());
  return f;
}
}  // namespace

int main() {
  using namespace xs::audio;
  // 16-bit PCM mono
  {
    std::vector<uint8_t> d;
    for (int16_t v : {0, 1000, -1000, 32767}) Put16(d, (uint16_t)v);
    Wave w;
    Check(DecodeWav(Wav(1, 1, 22050, 16, 2, {}, d, -1), w) && w.rate == 22050 && w.channels == 1 &&
              w.pcm.size() == 4 && w.pcm[1] == 1000 && w.pcm[2] == -1000 && w.loopStart == -1,
          "16-bit PCM decodes, no cue: plays once");
  }
  // 8-bit PCM stereo with a cue point: loops from it
  {
    std::vector<uint8_t> d = {128, 255, 0, 128, 128, 128};
    Wave w;
    Check(DecodeWav(Wav(1, 2, 11025, 8, 2, {}, d, 1), w) && w.channels == 2 && w.pcm.size() == 6 &&
              w.pcm[0] == 0 && w.pcm[1] == 127 * 256 && w.pcm[2] == -128 * 256 && w.loopStart == 1,
          "8-bit PCM centres on 128; a cue chunk sets the loop start");
  }
  // MS ADPCM mono: header samples come first, then nibbles with the predictor
  {
    std::vector<uint8_t> extra;
    Put16(extra, 32);  // cbSize
    const int spb = 4;  // 2 header samples + 2 from one byte
    Put16(extra, (uint16_t)spb);
    const int coefs[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
    Put16(extra, 7);
    for (auto& c : coefs) { Put16(extra, (uint16_t)c[0]); Put16(extra, (uint16_t)c[1]); }
    std::vector<uint8_t> blk;
    blk.push_back(0);           // predictor 0: c1 256, c2 0 -> next = s1 + nib*delta
    Put16(blk, 16);             // delta
    Put16(blk, 100);            // sample1
    Put16(blk, 50);             // sample2
    blk.push_back(0x1F);        // nibbles +1, -1
    Wave w;
    const bool ok = DecodeWav(Wav(2, 1, 22050, 4, (int)blk.size(), extra, blk, -1), w);
    Check(ok && w.pcm.size() == 4 && w.pcm[0] == 50 && w.pcm[1] == 100 && w.pcm[2] == 116 && w.pcm[3] == 116 - 16,
          "MS ADPCM decodes with the predictor and delta adaptation");
  }
  {
    Wave w;
    std::vector<uint8_t> junk = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'A', 'V', 'I', ' '};
    Check(!DecodeWav(junk, w), "a non-WAVE file is refused");
  }
  // names
  Check(StripSoundChars("*#)ambient\\machines\\hum.wav") == "ambient/machines/hum.wav",
        "sound characters stripped, backslashes turned");
  // the gain curve
  Check(GainForDistance(0.f, 5000.f) == 1.f, "SNDLVL_NONE plays at full gain anywhere");
  const float g0 = GainForDistance(75.f, 1.f), g1 = GainForDistance(75.f, 200.f), g2 = GainForDistance(75.f, 1000.f),
              g3 = GainForDistance(75.f, 20000.f);
  Check(g0 <= 1.f && g0 > 0.9f, "close up: compressed towards 1");
  Check(g0 > g1 && g1 > g2 && g2 > g3, "the gain falls with distance");
  Check(g3 < 0.01f, "far away it fades out");
  Check(GainForDistance(140.f, 2000.f) > GainForDistance(75.f, 2000.f), "a louder soundlevel carries further");
  // 1/dist in the middle range: at sndlvl 75 the distance multiplier is
  // 10^(-15/20)/36; at 400 units gain = 1/(400*mult*foliage)
  {
    const float mult = std::pow(10.f, -15.f / 20.f) / 36.f;
    const float rel = 400.f * mult * std::pow(10.f, 4.f * (400.f / 1200.f) / 20.f);
    Check(std::fabs(GainForDistance(75.f, 400.f) - 1.f / rel) < 1e-4f, "the middle range is 1/relative distance");
  }
  // the gain variables (engine/sound_shared.cpp): the defaults behave as the
  // plain helper, snd_gain scales the middle range, snd_gain_min fades out
  {
    GainParams p;  // snd_refdb 60, snd_refdist 36, snd_gain 1, gain_max 1, gain_min 0.01
    bool same = true;
    for (float d : {1.f, 36.f, 400.f, 1500.f, 20000.f}) same &= std::fabs(GainForDistance(p, 75.f, d) - GainForDistance(75.f, d)) < 1e-5f;
    Check(same, "the default gain variables match the plain gain curve");
    GainParams half = p;
    half.gain = 0.5f;
    Check(std::fabs(GainForDistance(half, 75.f, 400.f) - 0.5f * GainForDistance(75.f, 400.f)) < 1e-4f,
          "snd_gain scales the 1/relative range linearly");
    GainParams loud = p;
    loud.refdb = 80.f;
    Check(GainForDistance(loud, 75.f, 400.f) < GainForDistance(p, 75.f, 400.f),
          "snd_refdb higher: the same soundlevel is quieter than the reference, so it falls off sooner");
    GainParams quiet = p;
    quiet.gainMin = 1.f;
    Check(GainForDistance(quiet, 75.f, 20000.f) == 0.001f, "a gain at or below zero becomes the 0.001 floor");
  }
  // the entity channels (public/soundflags.h names)
  Check(chan::Parse("CHAN_WEAPON") == chan::kWeapon && chan::Parse("chan_weapon") == chan::kWeapon,
        "CHAN_WEAPON parses (any case)");
  Check(chan::Parse("CHAN_AUTO") == chan::kAuto && chan::Parse("CHAN_BODY") == chan::kBody &&
            chan::Parse("CHAN_ITEM") == chan::kItem && chan::Parse("CHAN_STATIC") == chan::kStatic &&
            chan::Parse("CHAN_VOICE2") == chan::kVoice2,
        "the CHAN_* names parse to their indexes");
  Check(chan::Parse("CHAN_REPLACE") == -1 && chan::Parse("4") == 4 && chan::Parse("nonsense") == -1,
        "CHAN_REPLACE is -1, numbers pass through, unknown names fail");
  // the DSP presets (the dsp_presets.txt block format)
  {
    const char* frag =
        "// the real file's shape: { idx ptype mixmin mixmax dur fade dbmin mixdrop { type params } }\n"
        "{\t0\tLINEAR\t0.2 0.7 0.0  0.0  80 0.5\n"
        "\t{0\t0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 }\n"
        "}\n"
        "\t\t\t\t// *** METALIC S ***\n"
        "{\t2\tLINEAR\t0.2 0.7\t0.0  0.0  80 0.5\t\t\n"
        "\t\t\t\t\t\t// RVA size  min  #dly feedbk gain cutoff ...\n"
        "\t{  RVA  80.0 30.0  \t4\t\t0.85\t1.1\t\t4000\t1\t\t0 0    0  0  0  0   0   0   0}\n"
        "}";
    std::map<int, DspPreset> out;
    Check(ParseDspPresets(frag, out), "the dsp_presets.txt fragment parses");
    Check(out.count(0) == 1 && out.count(2) == 1, "both presets are indexed by their number");
    const DspPreset& z = out[0];
    Check(z.mixMin == 0.2f && z.mixMax == 0.7f && z.dbMin == 80.f && z.dbMixDrop == 0.5f,
          "the header carries the mix range and the db drop");
    Check(z.procs.size() == 1 && z.procs[0].type == "NULL", "preset 0 is the pass-through");
    const DspPreset& m = out[2];
    Check(m.procs.size() == 1 && m.procs[0].type == "RVA" && m.procs[0].params.size() == 16 &&
              m.procs[0].params[0] == 80.f && m.procs[0].params[1] == 30.f && m.procs[0].params[4] == 1.1f &&
              m.procs[0].params[5] == 4000.f,
          "the RVA processor keeps its size, feedback and cutoff");
  }
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
