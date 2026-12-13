// xsource: HudLayout.res / clientscheme.res loading, see platform_ui.hpp.
//
// The coordinate and condition semantics follow the engine's VGUI reader
// (verified against vgui2's Panel.cpp ComputePos/ComputeWide/ComputeTall and
// Scheme.cpp GetProportionalScaledValue_, no code copied):
//   proportional scale = screenTall / 480 (base 640x480), the same factor for
//   both axes; "r"/"c" anchor from the right edge / centre of the parent (the
//   HUD root is a screen-wide parent); "f10" = parentWide - scaled(digits);
//   "o" borrows the sibling dimension's digits, "p"/"s" take shares of the
//   parent/panel size by the fractional part; expressions chain with '+'/'-'.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/platform_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>

namespace xs::ui {

namespace {

// vgui Panel defaults (a fresh panel is 64x24): the 's' prefix measures shares
// of the panel's own size, which for HUD panels created from the file is this
constexpr float kSelfWide = 64.f;
constexpr float kSelfTall = 24.f;

bool TagTextPasses(const std::string& tag, const std::set<std::string>& defines) {
  // "[$X360]" / "[!$DECK]": a tag passes when every named symbol matches
  if (tag.size() < 3 || tag.front() != '[' || tag.back() != ']') return true;  // not a condition
  std::string sym = tag.substr(1, tag.size() - 2);
  bool negate = false;
  if (!sym.empty() && sym[0] == '!') {
    negate = true;
    sym.erase(0, 1);
  }
  if (sym.empty()) return true;
  const bool defined = defines.count(sym) != 0;
  return negate ? !defined : defined;
}

bool TagsPass(const std::vector<std::string>& tags, const std::set<std::string>& defines) {
  for (const std::string& t : tags)
    if (!TagTextPasses(t, defines)) return false;
  return true;
}

// strips spaces; the reader tolerates the shipped files' ragged spacing
std::string Squeeze(const std::string& token) {
  std::string s;
  for (char c : token)
    if (!std::isspace((unsigned char)c)) s.push_back(c);
  return s;
}

struct SizeParse {
  char mode = 0;
  float value = 0.f;
  float fraction = 0.f;
  bool digits = false;
};

// ComputeWide-wide front matter: an 'f'/'o'/'p'/'s' prefix selects the size
// mode; the rest are the digits (atoi) and the full number (atof).
SizeParse ParseSizeChars(const std::string& s) {
  SizeParse p;
  if (s.empty()) return p;
  const char c = (char)std::tolower((unsigned char)s[0]);
  if (c == 'f' || c == 'o' || c == 'p' || c == 's') {
    p.mode = c;
    p.digits = true;
    const char* rest = s.c_str() + 1;
    p.value = (float)std::atoi(rest);
    p.fraction = (float)std::atof(rest);
    return p;
  }
  const bool plain = (char)std::isdigit((unsigned char)s[0]) || s[0] == '-' ||
                     s[0] == '+' || s[0] == '.';
  if (!plain) return p;  // unknown token: stays 0
  p.digits = true;
  p.value = (float)std::atoi(s.c_str());
  p.fraction = (float)std::atof(s.c_str());
  return p;
}

// ComputePos's numeral part: a signed float
bool ReadNumber(const std::string& s, size_t& i, float& out) {
  size_t j = i;
  if (j < s.size() && (s[j] == '+' || s[j] == '-')) j++;
  size_t digitsStart = j;
  while (j < s.size() && (std::isdigit((unsigned char)s[j]) || s[j] == '.')) j++;
  if (j == digitsStart) return false;
  out = (float)std::atof(s.substr(i, j - i).c_str());
  i = j;
  return true;
}

// one ComputePos term: the anchors r/c, then s/p, then the number; the caller
// of the chain picks up the '+'/'-' between the terms
bool ParseTerm(const std::string& s, size_t& i, HudTerm& t) {
  if (i < s.size()) {
    const char c = (char)std::tolower((unsigned char)s[i]);
    if (c == 'r' || c == 'c') {
      t.anchor = c;
      i++;
    }
  }
  if (i < s.size()) {
    const char c = (char)std::tolower((unsigned char)s[i]);
    if (c == 's' || c == 'p') {
      t.prop = c;
      i++;
    }
  }
  return ReadNumber(s, i, t.value);
}

}  // namespace

HudRect ParseHudCoord(const std::string& token) {
  HudRect r;
  const std::string s = Squeeze(token);
  if (s.empty()) return r;
  r.valid = true;
  const char head = (char)std::tolower((unsigned char)s[0]);

  if (head == 'f' || head == 'o' || head == 'p' || head == 's') {
    // size grammar ("f10", "p0.5", "s.25"). 'p'/'s' are also valid position
    // prefixes ("s0.5" as xpos = a share of the panel's own size), so the
    // position chain sees the same token as a one-term share expression.
    const SizeParse sz = ParseSizeChars(s);
    r.mode = sz.mode;
    r.value = sz.value;
    r.fraction = sz.fraction;
    HudTerm t;
    t.prop = head;
    t.value = sz.fraction;
    r.terms.push_back(t);
    return r;
  }

  // position grammar: plain digits or the anchored/share chains
  const SizeParse sz = ParseSizeChars(s);
  r.mode = 0;
  r.value = sz.value;
  r.fraction = sz.fraction;
  size_t i = 0;
  while (i < s.size()) {
    HudTerm t;
    t.oper = (s[i] == '-') ? '-' : (s[i] == '+' ? '+' : 0);
    if (t.oper) i++;
    if (!ParseTerm(s, i, t)) break;
    r.terms.push_back(t);
    // the chain continues only while a new operator is present
    if (i >= s.size() || (s[i] != '+' && s[i] != '-')) break;
  }
  return r;
}

// one term of ComputePos: the delta rules, then the alignment correction
static float EvalTerm(const HudTerm& t, float selfSize, float parentSize, float scale) {
  float delta = 0.f;
  if (t.prop == 's') delta = selfSize * t.value;
  else if (t.prop == 'p') delta = parentSize * t.value;
  else delta = t.value * scale;
  float v = delta;
  if (t.anchor == 'r') v = parentSize - delta;
  else if (t.anchor == 'c') v = parentSize / 2.f + delta;
  return v;
}

// the whole chain, values combined by their operators (ComputePos recursion)
static float EvalChain(const HudRect& r, float selfSize, float parentSize, float scale) {
  float v = 0.f;
  for (const HudTerm& t : r.terms) {
    const float e = EvalTerm(t, selfSize, parentSize, scale);
    v += (t.oper == '-') ? -e : e;
  }
  return v;
}

// ComputeWide / ComputeTall for one dimension
static float EvalSize(const HudRect& r, const HudRect& sibling, float parentSize,
                      float scale, float selfSize) {
  if (!r.valid) return selfSize >= 0 ? selfSize : 0.f;
  switch (r.mode) {
    case 'f':
      return parentSize - r.value * scale;
    case 'o': {
      if (sibling.mode == 'o') return 0.f;  // engine warning: both borrow
      return sibling.valid ? sibling.value * scale * r.fraction : 0.f;
    }
    case 'p':
      return (parentSize - r.value * scale) * r.fraction;
    case 's':
      return selfSize * r.fraction;
    default:
      return r.value * scale;
  }
}

// one leaf "key" "value" pair of a block; a repeated key wins from the guard
// matching (the files pair "f10" [$WIN32] with "f60" [$X360]: one passes)
static void TakeLeaf(const kv::Node& block, const char* key, const std::set<std::string>& d,
                     std::string& out) {
  for (const kv::Node& n : block.children) {
    if (n.isBlock) continue;
    // the first key that passes its condition (KeyValues::FindKey order):
    // "tall" "14" [$LINUX] before "tall" "10" is 14 on Linux
    if (kv::ToLower(n.key) == kv::ToLower(key) && TagsPass(n.tags, d)) {
      out = n.value;
      return;
    }
  }
}

static uint32_t ParseColor(const std::string& v) {
  // "255 220 0 220" or "255 220 0" (alpha 255); bytes as in the files: R G B A
  int c[4] = {0, 0, 0, 255};
  if (std::sscanf(v.c_str(), "%d %d %d %d", &c[0], &c[1], &c[2], &c[3]) < 3) return 0;
  return ((uint32_t)std::clamp(c[3], 0, 255) << 24) |
         ((uint32_t)std::clamp(c[2], 0, 255) << 16) |
         ((uint32_t)std::clamp(c[1], 0, 255) << 8) |
         (uint32_t)std::clamp(c[0], 0, 255);
}

// one res file with its #base preambles; the bases parse first, the file's own
// blocks follow (later blocks override the same-named earlier ones)
bool LoadRes(const source::GameFileSystem& gfs, const std::string& path,
             std::vector<kv::Node>& out, int depth, std::string* err) {
  if (depth > 8) {
    if (err) *err = "recursive #base: " + path;
    return false;
  }
  std::vector<uint8_t> bytes;
  if (!gfs.ReadFile(path, bytes, err)) return false;
  std::vector<kv::Node> nodes;
  if (!kv::Parse(std::string(bytes.begin(), bytes.end()), nodes, err)) return false;

  // "#base" "SourceSchemeBase.res": the referenced file is resolved next to
  // this file, then as given (the engine's scheme search goes down the search
  // paths; here the file's own folder is the common case)
  const size_t slash = path.rfind('/');
  const std::string dir = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
  for (const kv::Node& n : nodes) {
    if (n.isBlock || n.value.empty()) continue;
    if (n.key != "#base" && n.key != "#include") continue;
    const std::string& base = n.value;
    std::string baseErr;
    if (!LoadRes(gfs, dir + base, out, depth + 1, &baseErr) &&
        !LoadRes(gfs, base, out, depth + 1, &baseErr) &&
        !LoadRes(gfs, "resource/" + base, out, depth + 1, &baseErr) &&
        !LoadRes(gfs, "platform/resource/" + base, out, depth + 1, &baseErr) &&
        !LoadRes(gfs, "scripts/" + base, out, depth + 1, &baseErr)) {
      // a missing base is tolerated like the engine's scheme loader warns only
      std::fprintf(stderr, "[ui] #base not found: %s (%s)\n", base.c_str(),
                   baseErr.c_str());
    }
  }
  for (kv::Node& n : nodes) out.push_back(std::move(n));
  return true;
}

void CollectSchemeElements(const std::vector<kv::Node>& nodes, HudScheme& out,
                           const std::set<std::string>& defines) {
  // the file's own panels: top-level blocks of the wrapper (HudLayout.res);
  // later same-named blocks override earlier ones when their guards pass
  const std::vector<kv::Node>* panels = &nodes;
  std::vector<kv::Node> unwrapped;
  if (nodes.size() == 1 && nodes[0].isBlock &&
      kv::ToLower(nodes[0].key).find("hudlayout") != std::string::npos) {
    unwrapped = nodes[0].children;
    panels = &unwrapped;
  }
  for (const kv::Node& n : *panels) {
    if (!n.isBlock) continue;
    if (!TagsPass(n.tags, out.defines)) continue;
    std::string field = n.key;
    TakeLeaf(n, "fieldName", defines, field);
    HudElement e;
    std::string v;
    v.clear(); TakeLeaf(n, "xpos", defines, v); e.x = ParseHudCoord(v);
    v.clear(); TakeLeaf(n, "ypos", defines, v); e.y = ParseHudCoord(v);
    v.clear(); TakeLeaf(n, "wide", defines, v); e.wide = ParseHudCoord(v);
    v.clear(); TakeLeaf(n, "tall", defines, v); e.tall = ParseHudCoord(v);
    v.clear(); TakeLeaf(n, "visible", defines, v); e.visible = v.empty() || v != "0";
    v.clear(); TakeLeaf(n, "enabled", defines, v); e.enabled = v.empty() || v != "0";
    e.tags = n.tags;
    for (const kv::Node& leaf : n.children) {
      if (leaf.isBlock) {
        e.children[kv::ToLower(leaf.key)] = leaf;
        continue;
      }
      if (!TagsPass(leaf.tags, defines)) continue;
      e.props[kv::ToLower(leaf.key)] = leaf.value;
    }
    e.name = field;
    out.elements[kv::ToLower(e.name)] = e;  // later same-named blocks override
  }
}

void CollectSchemeColors(const std::vector<kv::Node>& ns, HudScheme& out,
                         const std::set<std::string>& defines) {
  std::function<void(const std::vector<kv::Node>&)> walk =
      [&](const std::vector<kv::Node>& nodes) {
        for (const kv::Node& n : nodes) {
          if (n.isBlock) {
            walk(n.children);
          } else if (TagsPass(n.tags, defines)) {
            const uint32_t c = ParseColor(n.value);
            if (c) out.colors[kv::ToLower(n.key)] = c;
          }
        }
      };
  walk(ns);
}

// the Fonts section: "SchemeFontName" { "1" { "name" "Verdana" ... "yres" "480 599" } }
void CollectSchemeFonts(const std::vector<kv::Node>& ns, HudScheme& out,
                        const std::set<std::string>& defines) {
  std::function<const kv::Node*(const std::vector<kv::Node>&)> findFonts =
      [&](const std::vector<kv::Node>& nodes) -> const kv::Node* {
    for (const kv::Node& n : nodes) {
      if (n.isBlock && kv::ToLower(n.key) == "fonts") return &n;
      if (n.isBlock) {
        if (const kv::Node* inner = findFonts(n.children)) return inner;
      }
    }
    return nullptr;
  };
  const kv::Node* fonts = findFonts(ns);
  if (!fonts) return;
  for (const kv::Node& entry : fonts->children) {
    if (!entry.isBlock) continue;
    std::vector<HudFont>& list = out.fonts[kv::ToLower(entry.key)];
    for (const kv::Node& variant : entry.children) {
      if (!variant.isBlock) continue;
      if (!TagsPass(variant.tags, defines)) continue;
      HudFont f;
      f.index = (int)std::atoi(variant.key.c_str());
      std::string v;
      TakeLeaf(variant, "name", defines, v);
      f.family = v;
      v.clear(); TakeLeaf(variant, "tall", defines, v);
      f.tall = std::atoi(v.c_str());
      v.clear(); TakeLeaf(variant, "blur", defines, v);
      f.blur = std::atoi(v.c_str());
      v.clear(); TakeLeaf(variant, "scanlines", defines, v);
      f.scanlines = std::atoi(v.c_str());
      v.clear(); TakeLeaf(variant, "additive", defines, v);
      f.additive = !v.empty() && v != "0";
      v.clear(); TakeLeaf(variant, "dropshadow", defines, v);
      f.dropShadow = !v.empty() && v != "0";
      v.clear(); TakeLeaf(variant, "outline", defines, v);
      f.outline = !v.empty() && v != "0";
      v.clear(); TakeLeaf(variant, "custom", defines, v);
      f.custom = !v.empty() && v != "0";
      v.clear(); TakeLeaf(variant, "yres", defines, v);
      int lo = 0, hi = 0;
      std::sscanf(v.c_str(), "%d %d", &lo, &hi);
      f.yresMin = lo;
      f.yresMax = hi ? hi : lo;  // a single number pins exactly that height
      list.push_back(f);
    }
  }
}

// the proportional scaling step of the picked font (Scheme.cpp: only the
// entries without a yres filter grow; the clip matches the engine's 127 cap)
void ScaleHudFont(HudFont& f, int screenTall, bool proportional) {
  if (!proportional || f.yresMin != 0 || f.yresMax != 0) return;
  const double scale = (double)screenTall / 480.0;
  f.tall = (int)(f.tall * scale);
  f.blur = (int)(f.blur * scale);
  f.scanlines = (int)(f.scanlines * scale);
  if (f.tall > 127) f.tall = 127;
}

// Scheme.cpp ReloadFontGlyphs: the first entry whose yres range holds the
// screen height wins; entries with no range are always candidates, and for a
// proportional font they scale tall/blur/scanlines with the resolution
bool ResolveSchemeFont(const HudScheme& scheme, const std::string& schemeFontName,
                       int screenTall, bool proportional, HudFont& out) {
  const auto it = scheme.fonts.find(kv::ToLower(schemeFontName));
  if (it == scheme.fonts.end()) return false;
  for (const HudFont& f : it->second) {
    if ((f.yresMin != 0 || f.yresMax != 0) &&
        (screenTall < f.yresMin || screenTall > f.yresMax)) continue;
    out = f;
    ScaleHudFont(out, screenTall, proportional);
    return true;
  }
  return false;
}

// the Windows families map to the TTFs the game ships (Linux Source substitutes
// DejaVu Sans for the UI families; "HalfLife2" is the keyring of the HUD digits)
namespace {
// the family names (name ID 1) of a TrueType font: the Windows UTF-16BE records
// and the Mac Roman ones. vgui finds a scheme's custom font by this name, not
// by the file name
std::vector<std::string> TtfFamilies(const std::vector<uint8_t>& b) {
  std::vector<std::string> out;
  auto u16 = [&](size_t o) -> uint32_t { return o + 2 <= b.size() ? (uint32_t)(b[o] << 8 | b[o + 1]) : 0u; };
  auto u32 = [&](size_t o) -> uint32_t { return o + 4 <= b.size() ? (u16(o) << 16 | u16(o + 2)) : 0u; };
  const uint32_t tables = u16(4);
  size_t nameOff = 0;
  for (uint32_t i = 0; i < tables; i++) {
    const size_t rec = 12 + (size_t)i * 16;
    if (rec + 16 > b.size()) break;
    if (b[rec] == 'n' && b[rec + 1] == 'a' && b[rec + 2] == 'm' && b[rec + 3] == 'e') nameOff = u32(rec + 8);
  }
  if (!nameOff) return out;
  const uint32_t count = u16(nameOff + 2), strOff = u16(nameOff + 4);
  for (uint32_t i = 0; i < count; i++) {
    const size_t r = nameOff + 6 + (size_t)i * 12;
    if (r + 12 > b.size()) break;
    const uint32_t platform = u16(r), nameId = u16(r + 6), len = u16(r + 8), off = u16(r + 10);
    if (nameId != 1) continue;
    const size_t at = nameOff + strOff + off;
    if (at + len > b.size()) continue;
    std::string name;
    if (platform == 3 || platform == 0) {
      for (uint32_t k = 0; k + 1 < len; k += 2)
        if (b[at + k] == 0 && b[at + k + 1] < 128) name.push_back((char)b[at + k + 1]);
    } else {
      name.assign(reinterpret_cast<const char*>(&b[at]), len);
    }
    if (!name.empty()) out.push_back(name);
  }
  return out;
}
}  // namespace

bool FindSchemeFontFile(const source::GameFileSystem& gfs, const std::string& family,
                        std::string& outFileName) {
  auto norm = [](std::string s) {
    s = kv::ToLower(s);
    std::string t;
    for (char c : s)
      if (c != ' ') t.push_back(c);
    return t;
  };
  const std::string n = norm(family);
  std::string direct = n + ".ttf";
  // shipped replacements for the Windows families the scheme names
  // "Courier New": Liberation Mono. The console's "Lucida Console" is absent on
  // Linux and fontconfig gives DejaVu Sans for it (what the Linux games show)
  if (n == "lucidaconsole" && gfs.Exists("resource/linux_fonts/dejavusans.ttf")) {
    outFileName = "linux_fonts/dejavusans.ttf";
    return true;
  }
  if ((n == "couriernew" || n == "liberationmono") &&
      gfs.Exists("resource/linux_fonts/liberationmono-regular.ttf")) {
    outFileName = "linux_fonts/liberationmono-regular.ttf";
    return true;
  }
  // the face name inside HL2crosshairs.ttf (the scheme's CustomFontFiles) is "HL2cross"
  if (n == "hl2cross") direct = "hl2crosshairs.ttf";
  if (n == "verdana" || n == "arial" || n == "tahoma" || n == "trebuchetms" ||
      n == "helvetica" || n == "helveticabold" ||
      n == "tahomabold" || n == "dejavusans")
    direct = "dejavusans.ttf";
  if (gfs.Exists("resource/" + direct)) {
    outFileName = direct;
    return true;
  }
  // a game's custom font (the scheme's CustomFontFiles): matched by the family
  // name inside the files the Source games ship in resource/
  static const char* const kGameFonts[] = {"halflife2.ttf", "hl2crosshairs.ttf", "hl2mp.ttf", "hl2ep2.ttf"};
  for (const char* file : kGameFonts) {
    std::vector<uint8_t> bytes;
    if (!gfs.ReadFile(std::string("resource/") + file, bytes)) continue;
    for (const std::string& fam : TtfFamilies(bytes))
      if (norm(fam) == n) {
        outFileName = file;
        return true;
      }
  }
  const std::string candidates[] = {n, "dejavusans.ttf", "linux_fonts/dejavusans.ttf"};
  for (const std::string& base : candidates) {
    if (gfs.Exists(std::string("resource/") + base)) {
      outFileName = base;
      return true;
    }
  }
  outFileName.clear();
  return false;
}

void CollectOneScheme(const source::GameFileSystem& gfs, const char* resPath, HudScheme& out) {
  std::vector<kv::Node> nodes;
  if (!LoadRes(gfs, resPath, nodes, 0, nullptr)) return;
  CollectSchemeColors(nodes, out, out.defines);
  CollectSchemeFonts(nodes, out, out.defines);
}

bool ParseSchemeColor(const std::string& text, float out[4]) {
  const uint32_t c = ParseColor(text);
  if (!c) return false;
  out[0] = (float)(c & 0xff) / 255.f;
  out[1] = (float)((c >> 8) & 0xff) / 255.f;
  out[2] = (float)((c >> 16) & 0xff) / 255.f;
  out[3] = (float)((c >> 24) & 0xff) / 255.f;
  return true;
}

bool LoadScheme(const source::GameFileSystem& gfs, const std::string& resPath, HudScheme& out,
                std::string* err) {
  std::vector<kv::Node> nodes;
  if (!LoadRes(gfs, resPath, nodes, 0, err)) return false;
  // every leaf that passes its condition; the #base files come first in the
  // list, so a later value (the file's own) overrides them; then names are
  // resolved through the others
  std::map<std::string, std::string> raw;
  std::function<void(const std::vector<kv::Node>&, bool)> walk = [&](const std::vector<kv::Node>& ns,
                                                                    bool inFonts) {
    for (const kv::Node& n : ns) {
      if (!TagsPass(n.tags, out.defines)) continue;
      if (n.isBlock) {
        const std::string k = kv::ToLower(n.key);
        walk(n.children, inFonts || k == "fonts" || k == "borders" || k == "customfontfiles");
      } else if (!inFonts) {
        raw[kv::ToLower(n.key)] = n.value;
      }
    }
  };
  walk(nodes, false);
  for (const auto& [k, v] : raw) {
    std::string val = v;
    for (int depth = 0; depth < 6 && !ParseColor(val); depth++) {
      auto it = raw.find(kv::ToLower(val));
      if (it == raw.end()) break;
      val = it->second;
    }
    const uint32_t c = ParseColor(val);
    // "0 0 0 0" parses as 0 too: keep blank colours ("Blank") as fully transparent
    if (c || val.find_first_not_of("0 \t") == std::string::npos)
      out.colors[k] = c;
  }
  CollectSchemeFonts(nodes, out, out.defines);
  return true;
}

bool LoadHudScheme(const source::GameFileSystem& gfs, HudScheme& out, std::string* err) {
  std::vector<kv::Node> nodes;
  if (!LoadRes(gfs, "scripts/HudLayout.res", nodes, 0, err)) return false;
  CollectSchemeElements(nodes, out, out.defines);

  // colors: best effort, optional; the PC scheme keeps them in BaseSettings
  // (its Colors section is empty). The font lists: the game's scheme plus the
  // engine's scheme (MenuLarge and friends come from the platform's
  // SourceSchemeBase.res through the #base chain of sourcescheme.res).
  CollectOneScheme(gfs, "resource/clientscheme.res", out);
  CollectOneScheme(gfs, "resource/sourcescheme.res", out);
  return true;
}

bool ResolveElement(const HudScheme& scheme, const std::string& name, int winW, int winH,
                    float outPos[2], float outSize[2]) {
  const auto it = scheme.elements.find(kv::ToLower(name));
  if (it == scheme.elements.end()) return false;
  const HudElement& e = it->second;
  if (!e.visible || !e.enabled) return false;
  // Scheme::GetProportionalScaledValue_: scale = screenTall / 480 for both axes
  const float scale = (float)winH / 480.f;
  // ComputeWide/Tall run first (an 'o' borrows the sibling's digits); then the
  // positions use the computed sizes as their 's' shares
  const float wide = EvalSize(e.wide, e.tall, (float)winW, scale, kSelfWide);
  const float tall = EvalSize(e.tall, e.wide, (float)winH, scale, kSelfTall);
  const float x = EvalChain(e.x, wide, (float)winW, scale);
  const float y = EvalChain(e.y, tall, (float)winH, scale);
  outPos[0] = x;
  outPos[1] = y;
  outSize[0] = wide;
  outSize[1] = tall;
  return true;
}

}  // namespace xs::ui
