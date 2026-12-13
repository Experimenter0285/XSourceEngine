// xsource: the game's HUD/panel layout read from the game's own VGUI resource
// files ("platform work" of the Source engine: the game files position the
// interface, the engine only renders it). Reads scripts/HudLayout.res (element
// rectangles: xpos/ypos/wide/tall with the x/f/r/c/prefixes, proportional
// pixels designed for 480-tall screens) and resource/clientscheme.res (colors).
// The files stay on the user's disk, nothing is copied.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <map>
#include <set>
#include <string>

#include "xsource/keyvalues.hpp"
#include "xsource/source_fs.hpp"

namespace xs::ui {

// one term of a HudLayout coordinate chain: vgui's ComputePos reads angles of
// an expression like "c-30+r20", term after term (the '+'/'-' recurse)
struct HudTerm {
  char anchor = 0;  // 0 left/top, 'r' right/bottom edge, 'c' centre
  char prop = 0;    // 0 plain scaled digits, 's' share of the panel's size,
                    // 'p' share of the parent size (vgui's *_PROPORTIONAL_*)
  float value = 0.f;
  char oper = 0;    // 0 for the first term, '+'/'-' for the rest
};

// a HudLayout.res "xpos"/"ypos"/"wide"/"tall" token, parsed per vgui's
// ComputePos / ComputeWide / ComputeTall (the semantics verified against the
// engine: plain digits scale with screenTall/480, "f" is full-minus-scaled,
// r/c hang from the right/centre, and fractions multiply shares).
struct HudRect {
  bool valid = false;
  // size mode (wide/tall): 0 plain digits, 'f' full minus the scaled digits,
  // 'o' like the sibling dimension's digits, 'p' (parent - scaled) * share,
  // 's' the panel's own size * share
  char mode = 0;
  float value = 0.f;     // the leading digits (atoi); for 'p'/'s' the share
  float fraction = 0.f;  // the whole token as atof (multiplier of 'o'/'p'/'s')
  std::vector<HudTerm> terms;  // xpos/ypos: the '+'/'-' chain
};

// one panel block of HudLayout.res
struct HudElement {
  std::string name;       // the panel's fieldName, e.g. HudHealth
  HudRect x, y, wide, tall;
  bool visible = true;
  bool enabled = true;
  std::vector<std::string> tags;             // the block's own [$X360]-style guards
  std::map<std::string, std::string> props;  // remaining leaves ("text_xpos", ...)
  std::map<std::string, kv::Node> children;  // nested blocks of the panel (4d: subcontrols)
};

// one glyph-set entry of the scheme's Fonts section ("1" { "name" "Verdana"
// "tall" "12" "yres" "480 599" ... })
struct HudFont {
  std::string family;   // the FS family name ("Verdana", "HalfLife2")
  int tall = 16;
  int blur = 0;         // the scheme's glow digits: a soft alpha spread
  int scanlines = 0;    // every Nth row dims (the CRT look of the HUD digits)
  bool additive = false;
  bool dropShadow = false;  // "dropshadow" 1: a black copy 1 px down-right
  bool outline = false;     // "outline" 1: a 1 px black ring
  bool custom = false;  // the game ships the font in its resource/ folder
  int yresMin = 0, yresMax = 0;  // 0s: no resolution filter
  int index = 0;                 // the numbered entry ("1", "2", ...)
};

struct HudScheme {
  std::map<std::string, HudElement> elements;  // by fieldName
  // scheme colors of clientscheme.res (name -> 0..255 RGBA, as "R G B A")
  std::map<std::string, uint32_t> colors;
  // condition symbols for [$NAME]/[!$NAME] tags; the engine reads the game's
  // files as its own platform does: the PC base ($WIN32, kept set on every
  // desktop build) plus the running platform ($LINUX/$POSIX here — the scheme
  // picks Verdana 24 for MenuLarge on exactly those). $X360/$PS3/$DECK/$OSX/
  // $WINDOWS ship unset. Tests/loaders may extend it.
  std::set<std::string> defines{"$WIN32", "$LINUX", "$POSIX"};
  // the Fonts section: scheme font name (lowercased) -> entries in file order
  std::map<std::string, std::vector<HudFont>> fonts;
};

// Load: HudLayout.res and clientscheme.res through the mounted game fs.
// False (and *err) when HudLayout.res is missing — the caller keeps its own
// layout; a missing scheme is not an error (only element colors optional).
bool LoadHudScheme(const source::GameFileSystem& gfs, HudScheme& out, std::string* err = nullptr);

// one scheme file (resource/SourceScheme.res and its #base chain, or any
// other): its colours with the names resolved as VGUI's GetColor does (a
// BaseSettings value may name a Colors entry, "OffWhite" -> 221 221 221 255,
// or another setting) and its fonts. Colours land in `colors` by lower-case key.
bool LoadScheme(const source::GameFileSystem& gfs, const std::string& resPath, HudScheme& out,
                std::string* err = nullptr);

// picks an element's layout for a window size; returns false when the element
// is invisible, disabled or missing
bool ResolveElement(const HudScheme& scheme, const std::string& name, int winW, int winH,
                    float outPos[2], float outSize[2]);

// parses one coordinate token by the engine rules: plain digits are
// proportional pixels (scaled by screenTall/480), "r12"/"c-30" hang from the
// right/centre (anchored, chains like "c-30+10" recurse), "f10" is
// full-minus-scaled (wide/tall), "o"/"p"/"s" are the sibling dimension, the
// parent share and the panel's own share (see HudRect)
HudRect ParseHudCoord(const std::string& token);

// picks a scheme font's entry for a screen height: the engine builds the glyph
// set from the first entry whose yres range holds screenTall; a proportional
// font's entry without a yres range scales tall/blur/scanlines by
// screenTall/480 (Scheme.cpp ReloadFontGlyphs). False when no entry matches.
bool ResolveSchemeFont(const HudScheme& scheme, const std::string& schemeFontName,
                       int screenTall, bool proportional, HudFont& out);

// the scheme's font family -> the game's TTF ("Verdana" ships on Linux as
// dejavusans.ttf, "HalfLife2" as halflife2.ttf; direct <family>.ttf matches
// first). False with an empty name when the fonts are absent.
bool FindSchemeFontFile(const source::GameFileSystem& gfs, const std::string& family,
                        std::string& outFileName);

// a scheme color literal ("R G B A" bytes; alpha 255 when only RGB is given)
// -> 0..1 floats {r,g,b,a}. False when the text holds no color at all.
bool ParseSchemeColor(const std::string& text, float out[4]);

}  // namespace xs::ui
