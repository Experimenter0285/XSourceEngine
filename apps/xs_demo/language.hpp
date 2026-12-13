// xs_demo: the Source language table and the language scan of the game files.
//
// Facts checked read-only against the leaked engine's public/common/language.cpp
// (the short names, the VGUI tokens and the ICU codes) and engine/cl_main.cpp
// (-language overrides cl_language). The implementation is ours.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "xsource/source_fs.hpp"

namespace xs::demo {

struct LanguageInfo {
  const char* name;       // "Russian"
  const char* shortName;  // "russian" (the -language / cl_language value)
  const char* vguiToken;  // "#GameUI_Language_Russian"
  const char* icu;        // "ru_RU"
};

inline const std::vector<LanguageInfo>& Languages() {
  // The order and the values are Source's (common/language.cpp). The later
  // shipped files also contain latam/indonesian/vietnamese; they are accepted
  // as extra detected languages even though the 2013 table has no token.
  static const std::vector<LanguageInfo> kTable = {
      {"English", "english", "#GameUI_Language_English", "en_US"},
      {"German", "german", "#GameUI_Language_German", "de_DE"},
      {"French", "french", "#GameUI_Language_French", "fr_FR"},
      {"Italian", "italian", "#GameUI_Language_Italian", "it_IT"},
      {"Korean", "koreana", "#GameUI_Language_Korean", "ko_KR"},
      {"Spanish", "spanish", "#GameUI_Language_Spanish", "es_ES"},
      {"Simplified_Chinese", "schinese", "#GameUI_Language_Simplified_Chinese", "zh_CN"},
      {"Traditional_Chinese", "tchinese", "#GameUI_Language_Traditional_Chinese", "zh_TW"},
      {"Russian", "russian", "#GameUI_Language_Russian", "ru_RU"},
      {"Thai", "thai", "#GameUI_Language_Thai", "th_TH"},
      {"Japanese", "japanese", "#GameUI_Language_Japanese", "ja_JP"},
      {"Portuguese", "portuguese", "#GameUI_Language_Portuguese", "pt_PT"},
      {"Polish", "polish", "#GameUI_Language_Polish", "pl_PL"},
      {"Danish", "danish", "#GameUI_Language_Danish", "da_DK"},
      {"Dutch", "dutch", "#GameUI_Language_Dutch", "nl_NL"},
      {"Finnish", "finnish", "#GameUI_Language_Finnish", "fi_FI"},
      {"Norwegian", "norwegian", "#GameUI_Language_Norwegian", "no_NO"},
      {"Swedish", "swedish", "#GameUI_Language_Swedish", "sv_SE"},
      {"Romanian", "romanian", "#GameUI_Language_Romanian", "ro_RO"},
      {"Turkish", "turkish", "#GameUI_Language_Turkish", "tr_TR"},
      {"Hungarian", "hungarian", "#GameUI_Language_Hungarian", "hu_HU"},
      {"Czech", "czech", "#GameUI_Language_Czech", "cs_CZ"},
      {"Brazilian", "brazilian", "#GameUI_Language_Brazilian", "pt_BR"},
      {"Bulgarian", "bulgarian", "#GameUI_Language_Bulgarian", "bg_BG"},
      {"Greek", "greek", "#GameUI_Language_Greek", "el_GR"},
      {"Ukrainian", "ukrainian", "#GameUI_Language_Ukrainian", "uk_UA"},
  };
  return kTable;
}

inline std::string LowerAscii(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

inline const LanguageInfo* FindLanguage(const std::string& value) {
  const std::string v = LowerAscii(value);
  if (v.empty()) return nullptr;
  for (const LanguageInfo& l : Languages())
    if (v == LowerAscii(l.shortName) || v == LowerAscii(l.name) || v == LowerAscii(l.icu))
      return &l;
  // an ICU code or OS locale may carry a region/encoding suffix: ru_RU.UTF-8,
  // en-US, pt_BR
  std::string base = v;
  const size_t dot = base.find('.');
  if (dot != std::string::npos) base.resize(dot);
  std::replace(base.begin(), base.end(), '-', '_');
  for (const LanguageInfo& l : Languages()) {
    const std::string icu = LowerAscii(l.icu);
    if (base == icu) return &l;
    // a bare language part ("ru") matches the first table row of that language
    const size_t under = icu.find('_');
    if (under != std::string::npos && base == icu.substr(0, under)) return &l;
  }
  return nullptr;
}

// The Source short name for a user value. A few common spellings are accepted
// as aliases (the engine itself only matches the short names); unknown values
// are returned lower-case so a language shipped under that name still works.
inline std::string NormalizeLanguage(const std::string& value) {
  const std::string v = LowerAscii(value);
  if (v.empty()) return std::string();
  if (v == "russia" || v == "rus") return "russian";
  if (v == "eng") return "english";
  if (v == "de" || v == "ger") return "german";
  if (v == "fr" || v == "fre") return "french";
  if (v == "it" || v == "ita") return "italian";
  if (v == "ko" || v == "kor") return "koreana";
  if (v == "es" || v == "spa") return "spanish";
  if (v == "zh-cn" || v == "zh_cn" || v == "chs") return "schinese";
  if (v == "zh-tw" || v == "zh_tw" || v == "cht") return "tchinese";
  if (v == "pt-br" || v == "pt_br") return "brazilian";
  if (v == "ja" || v == "jpn") return "japanese";
  if (v == "pl" || v == "pol") return "polish";
  if (v == "da" || v == "dan") return "danish";
  if (v == "nl" || v == "dut") return "dutch";
  if (v == "fi" || v == "fin") return "finnish";
  if (v == "no" || v == "nor") return "norwegian";
  if (v == "sv" || v == "swe") return "swedish";
  if (v == "ro" || v == "rum") return "romanian";
  if (v == "tr" || v == "tur") return "turkish";
  if (v == "hu" || v == "hun") return "hungarian";
  if (v == "cs" || v == "cze") return "czech";
  if (v == "bg" || v == "bul") return "bulgarian";
  if (v == "el" || v == "gre") return "greek";
  if (v == "uk" || v == "ukr") return "ukrainian";
  if (const LanguageInfo* l = FindLanguage(v)) return l->shortName;
  return v;
}

// A language is available when the game ships at least one of the localized
// UI tables. The value is the Source short name.
inline std::vector<std::string> DetectLanguages(const xs::source::GameFileSystem& fs) {
  static const char* const kPrefixes[] = {"resource/gameui_", "resource/hl2_",
                                          "resource/valve_", "resource/vgui_"};
  std::vector<std::string> out;
  for (const char* prefix : kPrefixes) {
    // "resource/gameui_" -> the file name starts with "gameui_"
    const std::string namePrefix = std::string(prefix).substr(sizeof("resource/") - 1);
    for (const std::string& path : fs.ListFiles(prefix)) {
      const size_t slash = path.find_last_of('/');
      const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
      if (file.size() <= 4 || file.compare(file.size() - 4, 4, ".txt") != 0) continue;
      const std::string stem = file.substr(0, file.size() - 4);
      if (stem.compare(0, namePrefix.size(), namePrefix) != 0) continue;
      const std::string lang = NormalizeLanguage(stem.substr(namePrefix.size()));
      if (!lang.empty() && std::find(out.begin(), out.end(), lang) == out.end()) out.push_back(lang);
    }
  }
  if (out.empty()) out.push_back("english");
  const auto& table = Languages();
  std::stable_sort(out.begin(), out.end(), [&](const std::string& a, const std::string& b) {
    auto rank = [&](const std::string& s) {
      for (size_t i = 0; i < table.size(); i++)
        if (LowerAscii(table[i].shortName) == s) return (int)i;
      return (int)table.size();
    };
    const int ra = rank(a), rb = rank(b);
    if (ra != rb) return ra < rb;
    return a < b;
  });
  return out;
}

// The localized display name of a language for the options list.
inline std::string LanguageToken(const std::string& shortName) {
  for (const LanguageInfo& l : Languages())
    if (LowerAscii(l.shortName) == LowerAscii(shortName)) return l.vguiToken;
  if (LowerAscii(shortName) == "latam") return "#GameUI_Language_Latam_Spanish";
  std::string upper = shortName;
  for (char& c : upper) c = (char)std::toupper((unsigned char)c);
  return upper;
}

}  // namespace xs::demo
