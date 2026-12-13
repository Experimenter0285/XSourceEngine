// xs_demo: Source close-caption and sentence tables (the dialogue substratum
// of the weapon/NPC sounds). The game ships UTF-16 `resource/closecaption_*.txt`
// token tables and `scripts/sentences.txt`; this module reads them, resolves
// <clr>/<I>/<B>/<cr> tags, and queues a timed subtitle for the HUD.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "xsource/keyvalues.hpp"

namespace xs::demo {

// decode the UTF-16LE/BE BOM forms the localized closecaption.txt files use;
// UTF-8 (with or without BOM) is returned unchanged.
inline std::string DecodeCaptionText(const std::vector<uint8_t>& b) {
  if (b.size() >= 2 && b[0] == 0xFF && b[1] == 0xFE) {
    std::string out;
    for (size_t i = 2; i + 1 < b.size(); i += 2) {
      uint32_t cp = (uint32_t)b[i] | ((uint32_t)b[i + 1] << 8);
      if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < b.size()) {
        const uint32_t lo = (uint32_t)b[i + 2] | ((uint32_t)b[i + 3] << 8);
        if (lo >= 0xDC00 && lo <= 0xDFFF) {
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          i += 2;
        }
      }
      if (cp < 0x80) out.push_back((char)cp);
      else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      }
    }
    return out;
  }
  if (b.size() >= 2 && b[0] == 0xFE && b[1] == 0xFF) {
    std::string out;
    for (size_t i = 2; i + 1 < b.size(); i += 2) {
      uint32_t cp = ((uint32_t)b[i] << 8) | b[i + 1];
      if (cp < 0x80) out.push_back((char)cp);
      else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      } else {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      }
    }
    return out;
  }
  if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) return std::string(b.begin() + 3, b.end());
  return std::string(b.begin(), b.end());
}

// Localized player-action captions. The game's closecaption tables do not ship
// tokens for footsteps/weapon handling, so Source's "all subtitles" mode needs
// a small localized fallback table. English is the final fallback.
inline std::string ActionCaption(const std::string& language, const std::string& key) {
  static const std::map<std::string, std::map<std::string, std::string>> table = {
      {"english", {{"switch", "[weapon switch]"}, {"fire", "[gunshot]"}, {"secondary", "[secondary fire]"},
                   {"reload", "[reload]"}, {"empty", "[empty]"}, {"step", "[footsteps]"}, {"sprint", "[sprint]"}}},
      {"russian", {{"switch", "*смена оружия*"}, {"fire", "*выстрел*"}, {"secondary", "*вторичный выстрел*"},
                   {"reload", "*перезарядка*"}, {"empty", "*пусто*"}, {"step", "*шаги*"}, {"sprint", "*бег*"}}},
      {"ukrainian", {{"switch", "*зміна зброї*"}, {"fire", "*постріл*"}, {"secondary", "*додатковий постріл*"},
                     {"reload", "*перезаряджання*"}, {"empty", "*порожньо*"}, {"step", "*кроки*"}, {"sprint", "*біг*"}}},
      {"german", {{"switch", "[Waffenwechsel]"}, {"fire", "[Schuss]"}, {"secondary", "[Sekundärschuss]"},
                  {"reload", "[Nachladen]"}, {"empty", "[leer]"}, {"step", "[Schritte]"}, {"sprint", "[Rennen]"}}},
      {"french", {{"switch", "[changement d'arme]"}, {"fire", "[coup de feu]"}, {"secondary", "[tir secondaire]"},
                  {"reload", "[rechargement]"}, {"empty", "[vide]"}, {"step", "[pas]"}, {"sprint", "[course]"}}},
      {"spanish", {{"switch", "[cambio de arma]"}, {"fire", "[disparo]"}, {"secondary", "[disparo secundario]"},
                   {"reload", "[recarga]"}, {"empty", "[vacío]"}, {"step", "[pasos]"}, {"sprint", "[correr]"}}},
      {"italian", {{"switch", "[cambio arma]"}, {"fire", "[sparo]"}, {"secondary", "[sparo secondario]"},
                   {"reload", "[ricarica]"}, {"empty", "[vuoto]"}, {"step", "[passi]"}, {"sprint", "[corsa]"}}},
      {"portuguese", {{"switch", "[troca de arma]"}, {"fire", "[tiro]"}, {"secondary", "[tiro secundário]"},
                      {"reload", "[recarga]"}, {"empty", "[vazio]"}, {"step", "[passos]"}, {"sprint", "[corrida]"}}},
      {"brazilian", {{"switch", "[troca de arma]"}, {"fire", "[tiro]"}, {"secondary", "[tiro secundário]"},
                     {"reload", "[recarga]"}, {"empty", "[vazio]"}, {"step", "[passos]"}, {"sprint", "[corrida]"}}},
      {"polish", {{"switch", "[zmiana broni]"}, {"fire", "[strzał]"}, {"secondary", "[strzał dodatkowy]"},
                  {"reload", "[przeładowanie]"}, {"empty", "[pusto]"}, {"step", "[kroki]"}, {"sprint", "[bieg]"}}},
      {"czech", {{"switch", "[změna zbraně]"}, {"fire", "[výstřel]"}, {"secondary", "[vedlejší výstřel]"},
                 {"reload", "[přebíjení]"}, {"empty", "[prázdno]"}, {"step", "[kroky]"}, {"sprint", "[běh]"}}},
      {"dutch", {{"switch", "[wapenwissel]"}, {"fire", "[schot]"}, {"secondary", "[secundair schot]"},
                 {"reload", "[herladen]"}, {"empty", "[leeg]"}, {"step", "[voetstappen]"}, {"sprint", "[rennen]"}}},
      {"turkish", {{"switch", "[silah değişimi]"}, {"fire", "[ateş]"}, {"secondary", "[ikincil ateş]"},
                   {"reload", "[şarjör değişimi]"}, {"empty", "[boş]"}, {"step", "[ayak sesleri]"}, {"sprint", "[koşu]"}}},
      {"schinese", {{"switch", "[切换武器]"}, {"fire", "[开枪]"}, {"secondary", "[副射击]"},
                    {"reload", "[换弹]"}, {"empty", "[空仓]"}, {"step", "[脚步]"}, {"sprint", "[奔跑]"}}},
      {"tchinese", {{"switch", "[切換武器]"}, {"fire", "[開槍]"}, {"secondary", "[副射擊]"},
                    {"reload", "[換彈]"}, {"empty", "[空倉]"}, {"step", "[腳步]"}, {"sprint", "[奔跑]"}}},
      {"japanese", {{"switch", "[武器切り替え]"}, {"fire", "[発砲]"}, {"secondary", "[サブ射撃]"},
                    {"reload", "[リロード]"}, {"empty", "[空]"}, {"step", "[足音]"}, {"sprint", "[走る]"}}},
      {"koreana", {{"switch", "[무기 교체]"}, {"fire", "[발사]"}, {"secondary", "[보조 발사]"},
                   {"reload", "[재장전]"}, {"empty", "[비어 있음]"}, {"step", "[발소리]"}, {"sprint", "[달리기]"}}},
  };
  auto lang = table.find(language);
  if (lang == table.end()) lang = table.find("english");
  auto it = lang->second.find(key);
  return it == lang->second.end() ? std::string() : it->second;
}

// Source closecaption tokens: the text after <clr:...>, <I>, <B>, <cr> etc.
inline std::string CleanCaption(std::string s) {
  std::string out;
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '<') {
      const size_t e = s.find('>', i);
      if (e != std::string::npos) {
        const std::string tag = s.substr(i + 1, e - i - 1);
        if (tag == "cr" || tag == "CR") out.push_back('\n');
        i = e + 1;
        continue;
      }
    }
    out.push_back(s[i++]);
  }
  // the localized tables often leave a trailing space; Source trims the line
  while (!out.empty() &&
         (out.back() == ' ' || out.back() == '\t' || out.back() == '\r' || out.back() == '\n'))
    out.pop_back();
  size_t start = 0;
  while (start < out.size() && (out[start] == ' ' || out[start] == '\t')) start++;
  if (start) out.erase(0, start);
  return out;
}

// The compiled PC closecaption format (`resource/closecaption_*.dat`): a
// 24-byte header (magic "VCCD", version 1, block count, fixed block size, a
// directory size and the data offset), a directory of 12-byte entries
// (CRC-32 token hash, block, UTF-16 byte offset and length) and fixed-size
// UTF-16LE blocks. The hash is the standard reflected CRC-32 of the lower-case
// ASCII token. This is the runtime table Source reads instead of parsing the
// localized .txt resources.
class CompiledCaptionTable {
 public:
  static uint32_t TokenHash(const std::string& token) {
    uint32_t crc = 0xFFFFFFFFu;
    for (char ch : token) {
      unsigned char c = (unsigned char)ch;
      if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
      crc ^= c;
      for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
  }

  bool Load(const std::vector<uint8_t>& bytes) {
    *this = CompiledCaptionTable{};
    constexpr uint32_t kMagic = 0x44434356u;  // 'V','C','C','D' in little endian
    constexpr uint32_t kVersion = 1;
    auto rd32 = [&](size_t off) {
      return (uint32_t)bytes[off] | ((uint32_t)bytes[off + 1] << 8) |
             ((uint32_t)bytes[off + 2] << 16) | ((uint32_t)bytes[off + 3] << 24);
    };
    auto rd16 = [&](size_t off) { return (uint16_t)((uint16_t)bytes[off] | ((uint16_t)bytes[off + 1] << 8)); };
    if (bytes.size() < 24) return false;
    if (rd32(0) != kMagic || rd32(4) != kVersion) return false;
    const uint32_t numblocks = rd32(8), blocksize = rd32(12), dirsize = rd32(16), dataoffset = rd32(20);
    if (numblocks == 0 || numblocks > (1u << 20)) return false;
    if (blocksize == 0 || blocksize > (1u << 20) || (blocksize & 1u) != 0) return false;
    if (dirsize > (1u << 20)) return false;
    const uint64_t dirBytes = (uint64_t)dirsize * 12u;
    if (dirBytes > (uint64_t)bytes.size() - 24u) return false;
    if ((uint64_t)dataoffset < 24u + dirBytes || (uint64_t)dataoffset > bytes.size()) return false;
    const uint64_t dataBytes = (uint64_t)numblocks * blocksize;
    if ((uint64_t)dataoffset + dataBytes > bytes.size()) return false;
    std::vector<Entry> entries;
    entries.reserve(dirsize);
    for (uint32_t i = 0; i < dirsize; i++) {
      const size_t off = 24u + (size_t)i * 12u;
      Entry e;
      e.hash = rd32(off);
      e.block = (int32_t)rd32(off + 4);
      e.offset = rd16(off + 8);
      e.length = rd16(off + 10);
      if (e.block < 0 || (uint32_t)e.block >= numblocks) return false;
      if ((uint32_t)e.offset + (uint32_t)e.length > blocksize) return false;
      if ((e.length & 1u) != 0) return false;
      entries.push_back(e);
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.hash < b.hash; });
    for (size_t i = 1; i < entries.size(); i++)
      if (entries[i].hash == entries[i - 1].hash) return false;  // compiler rejects collisions
    bytes_ = bytes;
    entries_ = std::move(entries);
    blocksize_ = (int)blocksize;
    numblocks_ = (int)numblocks;
    dataoffset_ = dataoffset;
    return true;
  }

  bool Empty() const { return entries_.empty(); }
  size_t Size() const { return entries_.size(); }
  bool Has(const std::string& token) const { return Find(TokenHash(token)) != nullptr; }
  std::string Get(const std::string& token) const {
    const Entry* e = Find(TokenHash(token));
    if (!e || e->length == 0) return std::string();
    const uint64_t start = (uint64_t)dataoffset_ + (uint64_t)e->block * (uint64_t)blocksize_ + e->offset;
    if (start + e->length > bytes_.size()) return std::string();
    std::string out;
    auto put = [&](uint32_t cp) {
      if (cp < 0x80) {
        out.push_back((char)cp);
      } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
      }
    };
    const size_t count = e->length / 2;
    for (size_t i = 0; i < count; i++) {
      const size_t off = (size_t)start + i * 2;
      uint32_t cp = (uint32_t)bytes_[off] | ((uint32_t)bytes_[off + 1] << 8);
      if (cp == 0) break;
      if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < count) {
        const size_t lo = off + 2;
        const uint32_t low = (uint32_t)bytes_[lo] | ((uint32_t)bytes_[lo + 1] << 8);
        if (low >= 0xDC00 && low <= 0xDFFF) {
          cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
          i++;
        } else {
          cp = 0xFFFD;
        }
      } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
        cp = 0xFFFD;
      }
      put(cp);
    }
    return out;
  }

 private:
  struct Entry {
    uint32_t hash = 0;
    int32_t block = 0;
    uint16_t offset = 0, length = 0;
  };
  const Entry* Find(uint32_t hash) const {
    auto it = std::lower_bound(entries_.begin(), entries_.end(), hash,
                               [](const Entry& e, uint32_t h) { return e.hash < h; });
    return it != entries_.end() && it->hash == hash ? &*it : nullptr;
  }
  std::vector<uint8_t> bytes_;
  std::vector<Entry> entries_;
  int blocksize_ = 0, numblocks_ = 0;
  uint32_t dataoffset_ = 0;
};

class CloseCaptionTable {
 public:
  bool Load(const std::vector<uint8_t>& bytes) {
    tokens_.clear();
    compiled_ = CompiledCaptionTable{};
    std::vector<xs::kv::Node> roots;
    if (!xs::kv::Parse(DecodeCaptionText(bytes), roots)) return false;
    const xs::kv::Node* lang = xs::kv::Find(roots, "lang");
    if (!lang) return false;
    const xs::kv::Node* tokens = xs::kv::Find(lang->children, "Tokens");
    if (!tokens) tokens = &lang->children[0];
    for (const xs::kv::Node& n : tokens->children)
      if (!n.isBlock) tokens_[n.key] = CleanCaption(n.value);
    return !tokens_.empty();
  }
  // the compiled .dat table; it replaces the text tokens on success
  bool LoadCompiled(const std::vector<uint8_t>& bytes) {
    CompiledCaptionTable t;
    if (!t.Load(bytes)) return false;
    compiled_ = std::move(t);
    tokens_.clear();
    return !compiled_.Empty();
  }
  bool Compiled() const { return !compiled_.Empty(); }
  bool Empty() const { return tokens_.empty() && compiled_.Empty(); }
  size_t Size() const { return tokens_.size() + compiled_.Size(); }
  bool Has(const std::string& token) const {
    return compiled_.Has(token) || tokens_.find(token) != tokens_.end();
  }
  std::string Get(const std::string& token) const {
    // the compiled .dat stores the same <clr>/<sfx>/<norepeat> tags as the text
    // resources; the HUD must only receive the rendered caption text
    if (compiled_.Has(token)) return CleanCaption(compiled_.Get(token));
    const auto it = tokens_.find(token);
    return it == tokens_.end() ? std::string() : it->second;
  }

 private:
  std::map<std::string, std::string> tokens_;
  CompiledCaptionTable compiled_;
};

struct SentenceEntry {
  std::string name;
  std::vector<std::string> words;
  std::string caption;
  float length = 1.f;
};

class SentenceTable {
 public:
  bool Load(const std::vector<uint8_t>& bytes) {
    const std::string text = DecodeCaptionText(bytes);
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line[0] == '\r') line.erase(0, 1);
      if (const size_t c = line.find("//"); c != std::string::npos) line.resize(c);
      while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.pop_back();
      if (line.empty()) continue;
      const size_t brace = line.find('{');
      const std::string head = brace == std::string::npos ? line : line.substr(0, brace);
      const std::string opt = brace == std::string::npos ? std::string() : line.substr(brace + 1);
      std::istringstream ls(head);
      std::string name;
      ls >> name;
      if (name.empty()) continue;
      SentenceEntry e;
      e.name = name;
      std::string w;
      while (ls >> w) e.words.push_back(w);
      std::istringstream os(opt);
      std::string k;
      while (os >> k) {
        if (k == "Len") { os >> e.length; }
        else if (k == "closecaption") {
          std::string token;
          os >> token;
          if (!token.empty() && token.back() == '}') token.pop_back();
          e.caption = token;
        }
      }
      entries_[e.name] = e;
    }
    return !entries_.empty();
  }
  bool Empty() const { return entries_.empty(); }
  size_t Size() const { return entries_.size(); }
  const SentenceEntry* Find(const std::string& name) const {
    const auto it = entries_.find(name);
    return it == entries_.end() ? nullptr : &it->second;
  }
  std::string CaptionFor(const std::string& name) const {
    const SentenceEntry* e = Find(name);
    return e ? e->caption : std::string();
  }
  // the first wave word of a sentence (a path, not a V_/rule token)
  std::string SoundFor(const std::string& name) const {
    const SentenceEntry* e = Find(name);
    if (!e) return std::string();
    for (const std::string& w : e->words) {
      if (w.empty() || w[0] == '(' || w.rfind("V_", 0) == 0) continue;
      if (w.find('/') != std::string::npos || (w.size() > 4 && w.substr(w.size() - 4) == ".wav"))
        return w;
    }
    return std::string();
  }

 private:
  std::map<std::string, SentenceEntry> entries_;
};

// timed subtitle queue: one caption at a time, replaced by a newer one
class CaptionQueue {
 public:
  void Show(std::string text, double now, float duration) {
    if (text.empty()) return;
    text_ = std::move(text);
    end_ = now + std::max(0.2f, duration);
  }
  void Clear() { text_.clear(); end_ = 0.0; }
  bool Visible(double now) const { return !text_.empty() && now < end_; }
  const std::string& Text() const { return text_; }
  double End() const { return end_; }

 private:
  std::string text_;
  double end_ = 0.0;
};

}  // namespace xs::demo
