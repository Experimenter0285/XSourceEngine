// xs_demo: the frames of the interface (the start/Esc menu, the in-game HUD and
// the console) assembled into one xs::ui::Canvas per frame. The builders only
// decide what and where; the canvas decides the drawing order and routes the
// commands to the glyph hosts. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "console.hpp"
#include "ui_canvas.hpp"
#include "xsource/hud_animation.hpp"
#include "xsource/platform_ui.hpp"

namespace xs::demo {

namespace fonts {
// the glyph hosts' indexes a Canvas font id refers to
enum Host { Body = 0, Menu = 1, Title = 2, Digits = 3, Glow = 4, SmallDigits = 5, Console = 6,
            Icons = 7, IconsSelected = 8,  // the HL2 weapon icon glyphs (WeaponIcons, WeaponIconsSelected)
            Crosshairs = 9,    // the weapons' crosshair glyphs (Crosshairs: HalfLife2)
            QuickInfo = 10,    // the brackets around the crosshair (QuickInfo: HL2cross)
            IconsSmall = 11,   // the ammunition icons (WeaponIconsSmall)
            SelNumbers = 12,   // the bucket numbers (HudSelectionNumbers)
            SelText = 13,      // the weapon names (HudSelectionText)
            ConInfo = 14,      // the console's version/map lines (DefaultSmallDropShadow)
            Fps = 15,          // cl_showfps / cl_showpos (DefaultFixedOutline)
            Caption = 16,      // close captions (CloseCaption_Normal, readable at 720p+)
            Count = 17};
}

// a font's measures for the scenes (the caller's glyph hosts)
struct TextMetrics {
  std::function<float(int font, const std::string& text)> width;
  std::function<float(int font)> lineHeight;
  float W(int font, const std::string& t) const { return width ? width(font, t) : 0.f; }
  float H(int font) const { return lineHeight ? lineHeight(font) : 0.f; }
};
namespace fonts {
}

// the menu's own frame: the page header, the rows, the selection marker and
// the footer hint; the backdrop picture/logo are drawn by the caller meanwhile
struct MenuScene {
  float W = 0, H = 0;
  float headerX = 0, headerY = 0;  // (empty header -> no header text)
  std::string header;
  std::vector<std::string> items;
  int sel = 0;
  bool showFooter = true;
};

inline void BuildMenuScene(xs::ui::Canvas& ui, const xs::ui::MenuLayout& lay,
                           const MenuScene& scene) {
  const xs::ui::Color grey = {0.55f, 0.55f, 0.55f};
  const xs::ui::Color dim = {0.42f, 0.42f, 0.46f};
  const xs::ui::Color bright = {1.f, 1.f, 1.f};
  const xs::ui::Color marker = {0.98f, 0.49f, 0.08f};  // the scheme's orange
  if (!scene.header.empty())
    ui.Text(fonts::Menu, scene.header, scene.headerX, scene.headerY, grey);
  const int n = (int)scene.items.size();
  const int first = lay.FirstRow(n, scene.sel);
  for (int i = std::max(first, 0); i < n && i < first + lay.maxRows; i++) {
    const float ry = lay.RowY(first, i);
    if (i == scene.sel) {
      // the selected entry: bright text with the orange marker bar
      ui.Rect(lay.left - 22.f, ry + 4.f, 5.f, lay.rowH - 10.f, marker, fonts::Menu);
      ui.Text(fonts::Menu, scene.items[(size_t)i], lay.left, ry, bright);
    } else {
      ui.Text(fonts::Menu, scene.items[(size_t)i], lay.left, ry, dim);
    }
  }
  if (scene.showFooter)
    ui.Text(fonts::Body, "UP/DOWN - SELECT    ENTER - OPEN    ESC - BACK", lay.left,
            scene.H - 40.f, {0.5f, 0.5f, 0.52f});
}

// the values the game's HUD elements display this frame (the demo state the
// panels bind to; the real panels read them from the client's player data)
struct HudState {
  int health = 100;        // HudHealth: the display value
  int suit = 0;            // HudSuit: the armor
  int ammo = -1;           // HudAmmo's primary digits; <0 hides them (no weapon)
  int ammoReserve = -1;    // HudAmmo's digit2 group (the reserve), same rule
  float auxPower = 100.f;  // HudSuitPower's charge in per cent
  bool sprinting = false;  // the AUX POWER panel's active-device line
  bool flashlight = false; // the flashlight drains the suit power (base HL2)
  bool dead = false;       // HIDEHUD_PLAYERDEAD: the health panel hides
  float glow = 0.f;        // the digits' blur flash 0..1 right after a change
  std::string ammoIcon;    // the weapon's "ammo" glyph (WeaponIconsSmall) over HudAmmo's label
  int ammo2 = -1;          // HudAmmoSecondary's digits (SMG grenades, AR2 balls); <0: no such ammo
  std::string ammo2Icon;   // the weapon's "ammo2" glyph over HudAmmoSecondary's label
  TextMetrics metrics;     // for placing the icons over the labels
};

// the in-game HUD: every panel is an element of scripts/HudLayout.res (its
// rect from the game's file, resolved for this window). The painting follows
// the game's own panels (CHudNumericDisplay::Paint):
//  - the box background of "PaintBackgroundType" "2" — the rounded corners;
//  - the label at text_xpos/text_ypos (the Default scheme font, FgColor);
//  - the digits at digit_xpos/digit_ypos with HudNumbers (an additive face),
//    HudNumbersGlow drawn on top while the blur flash lasts;
//  - the secondary number at digit2_*pos with HudNumbersSmall (the reserve);
//  - HudSuitPower paints a chunk bar: chunkCount = BarWidth / (chunk + gap),
//    rounded count * power/100 lit, the exhausted ones at the disabled alpha,
//    the low state (a quarter of the chunks) switches to the low color.
inline void BuildHudScene(xs::ui::Canvas& ui, const xs::ui::HudScheme& scheme,
                          const xs::ui::Color& fg, float W, float H, const HudState& st,
                          const xs::ui::HudAnimationController* anim = nullptr) {
  const float s = H / 480.f;  // the scheme's proportional unit
  auto element = [&](const char* name) -> const xs::ui::HudElement* {
    const auto it = scheme.elements.find(kv::ToLower(name));
    return it == scheme.elements.end() ? nullptr : &it->second;
  };
  // a panel leaf ("text_xpos"): proportional pixels; the default matches the
  // CPanelAnimationVar defaults of the game's panels
  auto propF = [&](const xs::ui::HudElement* e, const char* key, float def) {
    const auto p = e->props.find(key);
    return (p == e->props.end() ? def : (float)std::atof(p->second.c_str())) * s;
  };
  // an animated variable of a panel (HudAnimations.txt), else the fallback
  auto var = [&](const char* panel, const char* name, xs::ui::AnimValue def) {
    xs::ui::AnimValue v;
    if (anim && anim->GetValue(panel, name, v)) return v;
    return def;
  };
  auto rgba = [](const xs::ui::AnimValue& v, float alphaMul) {
    return xs::ui::Color{v.a / 255.f, v.b / 255.f, v.c / 255.f, v.d / 255.f * alphaMul};
  };
  const xs::ui::AnimValue fgDef = {fg.r * 255.f, fg.g * 255.f, fg.b * 255.f, fg.a * 255.f};
  xs::ui::AnimValue bgDef = {0.f, 0.f, 0.f, 76.f};
  if (auto it = scheme.colors.find("bgcolor"); it != scheme.colors.end())
    bgDef = {(float)(it->second & 0xff), (float)((it->second >> 8) & 0xff),
             (float)((it->second >> 16) & 0xff), (float)((it->second >> 24) & 0xff)};
  // the panel's bounds: the animated Position/Size, else its layout
  auto bounds = [&](const char* name, float pos[2], float size[2]) {
    if (!xs::ui::ResolveElement(scheme, name, (int)W, (int)H, pos, size)) return false;
    if (anim && !anim->Visible(name)) return false;
    const xs::ui::AnimValue p = var(name, "position", {pos[0], pos[1], 0, 0});
    const xs::ui::AnimValue z = var(name, "size", {size[0], size[1], 0, 0});
    pos[0] = p.a; pos[1] = p.b; size[0] = z.a; size[1] = z.b;
    return true;
  };

  // CHudNumericDisplay::Paint: the rounded box in BgColor, the digits and the
  // label in FgColor, the glow face laid over the digits once per whole unit
  // of Blur (the last unit at its fraction), the panel's Alpha over it all
  auto digitsAt = [&](const char* name, const char* label, int value, int value2, bool show2) {
    float pos[2], size[2];
    if (!bounds(name, pos, size)) return false;
    const float alpha = var(name, "alpha", {255.f, 0, 0, 0}).a / 255.f;
    if (alpha <= 0.f) return false;
    const xs::ui::HudElement* e = element(name);
    ui.RoundedRect(pos[0], pos[1], size[0], size[1], rgba(var(name, "bgcolor", bgDef), alpha),
                   std::max(8.f, std::floor(8.f * s * 0.5f)), fonts::Body);
    const xs::ui::Color col = rgba(var(name, "fgcolor", fgDef), alpha);
    const float tx = propF(e, "text_xpos", 8.f), ty = propF(e, "text_ypos", 20.f);
    const float dx = propF(e, "digit_xpos", 50.f), dy = propF(e, "digit_ypos", 2.f);
    const float d2x = propF(e, "digit2_xpos", 98.f), d2y = propF(e, "digit2_ypos", 16.f);
    if (value >= 0) {
      const std::string num = std::to_string(value);
      ui.Text(fonts::Digits, num, pos[0] + dx, pos[1] + dy, col);  // the additive face
      float blur = var(name, "blur", {st.glow * 3.f, 0, 0, 0}).a;
      for (; blur > 0.f; blur -= 1.f)
        ui.Text(fonts::Glow, num, pos[0] + dx, pos[1] + dy,
                {col.r, col.g, col.b, col.a * std::min(blur, 1.f)});
      if (show2 && value2 >= 0)
        ui.Text(fonts::SmallDigits, std::to_string(value2), pos[0] + d2x, pos[1] + d2y, col);
    }
    ui.Text(fonts::Body, label, pos[0] + tx, pos[1] + ty, col);
    return true;
  };
  // CHudAmmo / CHudSecondaryAmmo::Paint: the ammunition's icon centred over the
  // label, its middle on the label's top (text_ypos - (labelTall + iconTall / 2))
  auto iconOver = [&](const char* name, const char* label, const std::string& icon) {
    float pos[2], size[2];
    if (icon.empty() || !bounds(name, pos, size)) return;
    const float alpha = var(name, "alpha", {255.f, 0, 0, 0}).a / 255.f;
    const xs::ui::HudElement* e = element(name);
    const float tx = propF(e, "text_xpos", 8.f), ty = propF(e, "text_ypos", 20.f);
    const float lw = st.metrics.W(fonts::Body, label), lh = st.metrics.H(fonts::Body);
    const float iw = st.metrics.W(fonts::IconsSmall, icon), ih = st.metrics.H(fonts::IconsSmall);
    xs::ui::Color col = rgba(var(name, "fgcolor", fgDef), alpha);
    col.additive = true;  // WeaponIconsSmall is an additive face
    ui.Text(fonts::IconsSmall, icon, pos[0] + tx + (lw - iw) * 0.5f, pos[1] + ty - (lh + ih * 0.5f), col);
  };
  if (!st.dead) digitsAt("HudHealth", "HEALTH", st.health, -1, false);
  digitsAt("HudSuit", "SUIT", st.suit, -1, false);
  if (st.ammo >= 0 && digitsAt("HudAmmo", "AMMO", st.ammo, st.ammoReserve, st.ammoReserve >= 0))
    iconOver("HudAmmo", "AMMO", st.ammoIcon);
  // the secondary ammunition panel (#Valve_Hud_AMMO_ALT), faded in and out by the
  // WeaponUsesSecondaryAmmo / WeaponDoesNotUseSecondaryAmmo events
  if (st.ammo2 >= 0 && digitsAt("HudAmmoSecondary", "ALT", st.ammo2, -1, false))
    iconOver("HudAmmoSecondary", "ALT", st.ammo2Icon);

  // CHudSuitPower::Paint: drawn while its AuxPowerColor is visible (the
  // SuitAuxPowerMax event fades it out); chunk bar, AUX POWER and the devices
  {
    float pos[2], size[2];
    if (!bounds("HudSuitPower", pos, size)) return;
    const xs::ui::HudElement* e = element("HudSuitPower");
    xs::ui::AnimValue auxDef = {255.f, 0.f, 0.f, 255.f};  // the panel's default AuxPowerColor
    if (!anim) auxDef = st.auxPower < 100.f || st.sprinting || st.flashlight
                            ? xs::ui::AnimValue{255.f, 220.f, 0.f, 220.f}
                            : xs::ui::AnimValue{0, 0, 0, 0};
    const xs::ui::AnimValue aux = var("HudSuitPower", "auxpowercolor", auxDef);
    if (aux.d <= 0.f) return;
    ui.RoundedRect(pos[0], pos[1], size[0], size[1], rgba(var("HudSuitPower", "bgcolor", bgDef), 1.f),
                   std::max(8.f, std::floor(8.f * s * 0.5f)), fonts::Body);
    const float bx = pos[0] + propF(e, "barinsetx", 8.f);
    const float by = pos[1] + propF(e, "barinsety", 8.f);
    const float bw = propF(e, "barwidth", 80.f);
    const float cw = propF(e, "barchunkwidth", 10.f);
    const float gap = propF(e, "barchunkgap", 2.f);
    const float bh = propF(e, "barheight", 10.f);
    const int chunkCount = cw + gap > 0.f ? (int)(bw / (cw + gap)) : 0;
    const int enabled = (int)((float)chunkCount * st.auxPower / 100.f + 0.5f);
    float disabled = 70.f;  // "AuxPowerDisabledAlpha"
    if (const auto p = e->props.find("auxpowerdisabledalpha"); p != e->props.end())
      disabled = (float)std::atof(p->second.c_str());
    const xs::ui::Color on = rgba(aux, 1.f);
    for (int i = 0; i < chunkCount; i++) {
      const xs::ui::Color c = i < enabled ? on : xs::ui::Color{on.r, on.g, on.b, disabled / 255.f};
      ui.Rect(bx + (float)i * (cw + gap), by, cw, bh, c);
    }
    const float tx = propF(e, "text_xpos", 8.f), ty = propF(e, "text_ypos", 20.f);
    const float t2x = propF(e, "text2_xpos", 8.f), t2y = propF(e, "text2_ypos", 40.f);
    const float gap2 = propF(e, "text2_gap", 10.f);
    ui.Text(fonts::Body, "AUX POWER", pos[0] + tx, pos[1] + ty, on);
    // one line per active device, text2_gap apart (the game's order: oxygen,
    // flashlight, sprint)
    float ly = pos[1] + t2y;
    if (st.flashlight) {
      ui.Text(fonts::Body, "FLASHLIGHT", pos[0] + t2x, ly, on);
      ly += gap2;
    }
    if (st.sprinting) ui.Text(fonts::Body, "SPRINT", pos[0] + t2x, ly, on);
  }
}

// --- the developer console as a separate inside-the-engine window -----------
// The VGUI frame the game opens over the world (CConsoleDialog/CConsolePanel
// semantics, no code copied): a caption bar with the title and a close button
// (the strip is the drag grip), a bordered log, the input entry and the Submit
// button. Numbers from the dialog's own layout: frame inset 5, caption 28,
// caption top border 7, panel inset 8, entry height 24, submit 64 wide.
struct ConsoleWindow {
  bool placed = false;
  int x = 0, y = 0, w = 0, h = 0;  // the window bounds
  bool dragging = false;           // the caption strip moves the window
  int dragDx = 0, dragDy = 0;
  bool resizing = false;           // the bottom-right grip sizes the window (a sizeable Frame)
  int scroll = 0;                  // history rows scrolled back from the newest
  int totalRows = 0, visibleRows = 0;  // filled by the painter (the scroll bar's range)
  static constexpr float kBar = 16.f;  // the history's scroll bar width
  // the history's text selection (wrapped rows, byte columns) and the entry's
  bool selecting = false, hasSel = false, inputSelected = false;
  int selAR = 0, selAC = 0, selBR = 0, selBC = 0;  // the anchor and the moving end
  std::vector<std::string> rowText;                // the wrapped rows of the last paint
  int firstRow = 0;                                // the top visible row then
  float rowLineH = 16.f;

  // the history row and the byte column nearest a point; false off the history
  bool LogPoint(float px, float py, const std::function<float(const std::string&)>& measure, int* row,
                int* col) const {
    float lx, ly, lw, lh;
    LogRect(&lx, &ly, &lw, &lh);
    if (rowText.empty() || px < lx || px >= lx + lw - kBar || py < ly || py >= ly + lh) return false;
    const int r = std::clamp(firstRow + (int)std::floor((py - ly - 2.f) / std::max(rowLineH, 1.f)), 0,
                             (int)rowText.size() - 1);
    const std::string& t = rowText[(size_t)r];
    int c = 0;
    float best = 1e30f;
    for (size_t i = 0;;) {
      const float x = lx + 3.f + (measure ? measure(t.substr(0, i)) : 0.f);
      if (std::fabs(x - px) < best) { best = std::fabs(x - px); c = (int)i; }
      if (i >= t.size()) break;
      i++;
      while (i < t.size() && ((unsigned char)t[i] & 0xC0) == 0x80) i++;  // a whole UTF-8 character
    }
    *row = r;
    *col = c;
    return true;
  }
  // the selection in reading order
  void SelRange(int* r0, int* c0, int* r1, int* c1) const {
    if (selAR < selBR || (selAR == selBR && selAC <= selBC)) { *r0 = selAR; *c0 = selAC; *r1 = selBR; *c1 = selBC; }
    else { *r0 = selBR; *c0 = selBC; *r1 = selAR; *c1 = selAC; }
  }
  std::string SelectedText() const {
    if (!hasSel || rowText.empty()) return {};
    int r0, c0, r1, c1;
    SelRange(&r0, &c0, &r1, &c1);
    std::string out;
    for (int r = std::max(0, r0); r <= r1 && r < (int)rowText.size(); r++) {
      const std::string& t = rowText[(size_t)r];
      const size_t a = r == r0 ? std::min((size_t)c0, t.size()) : 0;
      const size_t b = r == r1 ? std::min((size_t)c1, t.size()) : t.size();
      if (r != r0) out += "\n";
      if (b > a) out += t.substr(a, b - a);
    }
    return out;
  }

  // the first size: centred (the dialog's centered default)
  void Default(float W, float H) {
    w = (int)(W * 0.6f);
    h = (int)(H * 0.68f);
    if (w > (int)W - 40) w = (int)W - 40;
    if (h > (int)H - 40) h = (int)H - 40;
    x = (int)(W - w) / 2;
    y = (int)(H - h) / 2;
    placed = true;
  }

  // the VGUI proportional scale (height over the 480-tall base screen); the
  // window's own height, a real frame scales by itself
  static float S(float tall) { return tall / 480.f; }
  float S() const { return S((float)h); }
  // Frame::PaintBackground: inset 5, caption 28; GetClientArea: yinset 5 +
  // captionTall + CAPTION_TITLE_BORDER 7 + 1
  float CaptionTall() const { return 28.f * S(); }
  void ClientArea(float* cx, float* cy, float* cw, float* ch) const {
    const float s = S();
    *cx = (float)x + 5.f * s;
    *cy = (float)y + 5.f * s + CaptionTall() + 7.f * s + s;
    *cw = (float)w - 2.f * 5.f * s;
    *ch = (float)y + h - *cy;
  }
  // CConsolePanel::PerformLayout: inset 8, entryHeight 24, entryInset 4,
  // submitWide 64, submitInset 7
  void EntryRect(float* ex, float* ey, float* ew, float* eh) const {
    const float s = S();
    float cx, cy, cw, ch;
    ClientArea(&cx, &cy, &cw, &ch);
    const float submitX = cx + cw - (8.f * s + 64.f * s + 7.f * s);
    *ex = cx + 8.f * s;
    *ey = (float)y + h - (4.f * s * 2.f + 24.f * s);
    *ew = submitX - 4.f * s - 2.f * 8.f * s - *ex;
    *eh = 24.f * s;
  }
  void SubmitRect(float* bx, float* by, float* bw, float* bh) const {
    const float s = S();
    float cx, cy, cw, ch;
    ClientArea(&cx, &cy, &cw, &ch);
    *bx = cx + cw - (8.f * s + 64.f * s + 7.f * s);
    *by = (float)y + h - (4.f * s * 2.f + 24.f * s);
    *bw = 64.f * s;
    *bh = 24.f * s;
  }
  void LogRect(float* lx, float* ly, float* lw, float* lh) const {
    const float s = S();
    float cx, cy, cw, ch;
    ClientArea(&cx, &cy, &cw, &ch);
    *lx = cx + 8.f * s;
    *ly = cy + 8.f * s + 4.f * s;  // panel inset + topHeight
    *lw = cw - 2.f * 8.f * s;
    *lh = ch - (4.f * s * 2 + 8.f * s * 2 + 4.f * s + 24.f * s) - 8.f * s;
  }

  // which console control a screen point is over: 0 none, 1 the caption strip
  // (the drag grip), 2 the close button, 3 the submit button, 4 the entry,
  // 5+i a row of the completion popup; -1 the resize grip, -2 the scroll bar's
  // up arrow, -3 its down arrow, -4 the bar's track
  int HitTest(float px, float py, float lineH,
              const std::vector<std::string>& completions) const {
    const float s = S();
    // the completion popup first: a VGUI menu is not clipped by its frame, so
    // its rows below the window's bottom edge still hit
    if (!completions.empty()) {
      float ex, ey, ew, eh;
      EntryRect(&ex, &ey, &ew, &eh);
      const float listY = ey + eh;
      if (py >= listY) {
        const int row = (int)((py - listY) / (lineH + 4.f * s));
        if (row >= 0 && row < (int)completions.size()) return 5 + row;
      }
    }
    if (px < (float)x || px >= x + w || py < (float)y || py >= y + h) return 0;
    // the caption bar: the close button, else the drag grip
    if (py < (float)y + 5.f * s + CaptionTall()) {
      if (px >= x + w - 26.f * s && px < x + w - 8.f * s && py >= y + 6.f * s &&
          py < y + 24.f * s)
        return 2;
      return 1;
    }
    // the resize grip in the bottom-right corner
    if (px >= x + w - 14.f && py >= y + h - 14.f) return -1;
    float rx, ry, rw, rh;
    LogRect(&rx, &ry, &rw, &rh);
    if (px >= rx + rw - kBar && px < rx + rw && py >= ry && py < ry + rh) {
      if (py < ry + kBar) return -2;
      if (py >= ry + rh - kBar) return -3;
      return -4;
    }
    SubmitRect(&rx, &ry, &rw, &rh);
    if (px >= rx && px < rx + rw && py >= ry && py < ry + rh) return 3;
    EntryRect(&rx, &ry, &rw, &rh);
    if (px >= rx && px < rx + rw && py >= ry && py < ry + rh) return 4;
    return 0;
  }
};

// the window console's frame, painted in the engine scheme (SourceScheme.res)
// as the GameUI console dialog: Frame.BgColor body with the FrameBorder lines,
// the white title, the history in Console.TextColor on a dark panel (the
// depressed border), the TextEntry with its blinking caret, the raised Submit
// button, and the completion menu (Menu.BgColor, the armed row in Orange).
// log: the newest last; completions: the popup rows below the entry
inline void BuildConsoleWindowScene(xs::ui::Canvas& ui, ConsoleWindow& win,
                                    const xs::ui::HudScheme& scheme, float lineH,
                                    const std::function<float(const std::string&)>& measure,
                                    const std::vector<xs::demo::Console::LogLine>& log,
                                    const std::string& input,
                                    const std::vector<std::string>& completions, double time,
                                    int completionSel = -1, const std::string& title = "Console") {
  const float s = win.S();
  const float X = (float)win.x, Y = (float)win.y, W = (float)win.w, H = (float)win.h;
  auto col = [&](const char* name, xs::ui::Color def) {
    auto it = scheme.colors.find(kv::ToLower(name));
    if (it == scheme.colors.end()) return def;
    const uint32_t c = it->second;
    return xs::ui::Color{(float)(c & 0xff) / 255.f, (float)((c >> 8) & 0xff) / 255.f,
                         (float)((c >> 16) & 0xff) / 255.f, (float)((c >> 24) & 0xff) / 255.f};
  };
  const xs::ui::Color bright = col("Border.Bright", {200 / 255.f, 200 / 255.f, 200 / 255.f, 196 / 255.f});
  const xs::ui::Color dark = col("Border.Dark", {40 / 255.f, 40 / 255.f, 40 / 255.f, 196 / 255.f});
  // a one-pixel border: lit top/left and dark bottom/right (raised), or the
  // other way round (depressed)
  auto border = [&](float x, float y, float w, float h, bool raised) {
    const xs::ui::Color tl = raised ? bright : dark, br = raised ? dark : bright;
    ui.Rect(x, y, w, 1.f, tl, fonts::Console);
    ui.Rect(x, y, 1.f, h, tl, fonts::Console);
    ui.Rect(x, y + h - 1.f, w, 1.f, br, fonts::Console);
    ui.Rect(x + w - 1.f, y, 1.f, h, br, fonts::Console);
  };
  // the frame
  ui.Rect(X, Y, W, H, col("Frame.BgColor", {132 / 255.f, 132 / 255.f, 132 / 255.f, 212 / 255.f}),
          fonts::Console);
  border(X, Y, W, H, true);
  ui.Text(fonts::Console, title, X + 14.f, Y + 6.f,
          col("FrameTitleBar.TextColor", {1.f, 1.f, 1.f, 1.f}));
  // the sizer grip: three diagonal strokes in the corner
  for (int i = 0; i < 3; i++) {
    const float o = 4.f + 4.f * (float)i;
    for (int k = 0; k <= (int)o; k += 2)
      ui.Rect(X + W - 3.f - o + (float)k, Y + H - 3.f - (float)k, 1.f, 1.f, bright, fonts::Console);
  }
  // the close button: the title button glyph (an "x" for the Marlett "r")
  {
    const float bx = X + W - 26.f * s, by = Y + 6.f * s;
    ui.Text(fonts::Body, "x", bx + 5.f * s, by - 1.f * s,
            col("FrameTitleButton.FgColor", {200 / 255.f, 200 / 255.f, 200 / 255.f, 196 / 255.f}));
  }
  // the history
  float lx, ly, lw, lh;
  win.LogRect(&lx, &ly, &lw, &lh);
  ui.Rect(lx, ly, lw, lh, col("TextEntry.BgColor", {0.f, 0.f, 0.f, 0.5f}), fonts::Console);
  border(lx, ly, lw, lh, false);
  const xs::ui::Color textCol = col("Console.TextColor", {221 / 255.f, 221 / 255.f, 221 / 255.f, 1.f});
  const xs::ui::Color devCol = col("Console.DevTextColor", {1.f, 1.f, 1.f, 1.f});
  const xs::ui::Color hiCol = {1.f, 100 / 255.f, 100 / 255.f, 1.f};
  // the history wraps at the panel's width (RichText); the scroll bar on its
  // right side scrolls it back (the newest rows at the bottom)
  const int rows = lh > lineH ? (int)((lh - 4.f) / lineH) : 1;
  const float maxW = lw - 8.f - ConsoleWindow::kBar;
  std::vector<std::pair<std::string, int>> wrapped;  // top-down
  const size_t firstLine = log.size() > 600 ? log.size() - 600 : 0;
  for (size_t i = firstLine; i < log.size(); i++) {
    const std::string& t = log[i].text;
    size_t start = 0;
    do {
      size_t len = t.size() - start;
      if (measure)
        while (len > 1 && measure(t.substr(start, len)) > maxW) {
          const size_t sp = t.rfind(' ', start + len - 1);
          len = (sp != std::string::npos && sp > start) ? sp - start : len - 1;
        }
      wrapped.push_back({t.substr(start, len), log[i].style});
      start += len;
      while (start < t.size() && t[start] == ' ') start++;
      if (len == 0) break;
    } while (start < t.size());
  }
  win.totalRows = (int)wrapped.size();
  win.visibleRows = rows;
  win.scroll = std::clamp(win.scroll, 0, std::max(0, win.totalRows - rows));
  const int end = win.totalRows - win.scroll;
  const int begin = std::max(0, end - rows);
  win.rowText.clear();
  for (const auto& w : wrapped) win.rowText.push_back(w.first);
  win.firstRow = begin;
  win.rowLineH = lineH;
  int s0r = 0, s0c = 0, s1r = -1, s1c = 0;
  if (win.hasSel) win.SelRange(&s0r, &s0c, &s1r, &s1c);
  const xs::ui::Color selCol = col("Console.SelectedTextBg", {0.25f, 0.4f, 0.75f, 0.6f});
  for (int r = begin; r < end; r++) {
    // the selected part of this row
    if (win.hasSel && r >= s0r && r <= s1r) {
      const std::string& t = wrapped[(size_t)r].first;
      const size_t a = r == s0r ? std::min((size_t)s0c, t.size()) : 0;
      const size_t b = r == s1r ? std::min((size_t)s1c, t.size()) : t.size();
      const float x0 = lx + 3.f + (measure ? measure(t.substr(0, a)) : 0.f);
      float x1 = lx + 3.f + (measure ? measure(t.substr(0, b)) : 0.f);
      if (r != s1r) x1 = std::max(x1, x0 + 4.f);  // a selected line break
      if (x1 > x0) ui.Rect(x0, ly + 2.f + (float)(r - begin) * lineH, x1 - x0, lineH, selCol, fonts::Console);
    }
    const int st = wrapped[(size_t)r].second;
    ui.Text(fonts::Console, wrapped[(size_t)r].first, lx + 3.f, ly + 2.f + (float)(r - begin) * lineH,
            st == 1 ? devCol : st == 3 ? hiCol : textCol);
  }
  // the scroll bar: the arrow buttons, the track, the nob for the visible part
  {
    const float bw = ConsoleWindow::kBar, bx = lx + lw - bw;
    const xs::ui::Color arrow = col("ScrollBarButton.FgColor", {1.f, 1.f, 1.f, 1.f});
    border(bx, ly, bw, bw, true);
    border(bx, ly + lh - bw, bw, bw, true);
    for (int k = 0; k < 4; k++) {
      ui.Rect(bx + bw * 0.5f - (float)k, ly + 5.f + (float)k, 1.f + 2.f * (float)k, 1.f, arrow, fonts::Console);
      ui.Rect(bx + bw * 0.5f - (float)k, ly + lh - 5.f - (float)k, 1.f + 2.f * (float)k, 1.f, arrow, fonts::Console);
    }
    const float tr0 = ly + bw, trH = lh - 2.f * bw;
    if (win.totalRows > rows && trH > 8.f) {
      const float frac = (float)rows / (float)win.totalRows;
      const float nobH = std::max(10.f, trH * frac);
      const float pos = (float)begin / (float)std::max(1, win.totalRows - rows);
      const float ny = tr0 + (trH - nobH) * pos;
      ui.Rect(bx + 1.f, ny, bw - 2.f, nobH, col("Frame.BgColor", {0.52f, 0.52f, 0.52f, 1.f}), fonts::Console);
      border(bx + 1.f, ny, bw - 2.f, nobH, true);
    }
  }
  // the entry and its caret (half a second on, half off)
  float ex, ey, ew, eh;
  win.EntryRect(&ex, &ey, &ew, &eh);
  ui.Rect(ex, ey, ew, eh, col("TextEntry.BgColor", {0.f, 0.f, 0.f, 0.5f}), fonts::Console);
  border(ex, ey, ew, eh, false);
  const xs::ui::Color entryCol = col("TextEntry.TextColor", textCol);
  const float ty = ey + (eh - lineH) * 0.5f;
  if (win.inputSelected && !input.empty())
    ui.Rect(ex + 3.f, ty, measure ? measure(input) : 8.f, lineH, col("Console.SelectedTextBg", {0.25f, 0.4f, 0.75f, 0.6f}),
            fonts::Console);
  ui.Text(fonts::Console, input, ex + 3.f, ty, entryCol);
  if (std::fmod(time, 1.0) < 0.5) {
    const float cx = ex + 3.f + (measure ? measure(input) : 0.f);
    ui.Rect(cx, ty + 1.f, 1.f, lineH - 2.f, col("TextEntry.CursorColor", entryCol), fonts::Console);
  }
  // Submit
  float bx, by, bw, bh;
  win.SubmitRect(&bx, &by, &bw, &bh);
  border(bx, by, bw, bh, true);
  const float sw = measure ? measure("Submit") : 40.f;
  ui.Text(fonts::Console, "Submit", bx + (bw - sw) * 0.5f, by + (bh - lineH) * 0.5f,
          col("Button.TextColor", {1.f, 1.f, 1.f, 1.f}));
  // the completion menu below the entry
  if (!completions.empty()) {
    const float listY = ey + eh;
    const float rowH2 = lineH + 4.f * s;
    const int visible = std::min((int)completions.size(), 24);
    float menuW = ew * 0.6f;
    for (int i = 0; i < visible; i++)
      if (measure) menuW = std::max(menuW, measure(completions[(size_t)i]) + 16.f);
    ui.Rect(ex, listY, menuW, (float)visible * rowH2,
            col("Menu.BgColor", {160 / 255.f, 160 / 255.f, 160 / 255.f, 64 / 255.f}), fonts::Console);
    border(ex, listY, menuW, (float)visible * rowH2, true);
    for (int i = 0; i < visible; i++) {
      const bool armed = i == completionSel;
      if (armed)
        ui.Rect(ex + 1.f, listY + (float)i * rowH2, menuW - 2.f, rowH2,
                col("Menu.ArmedBgColor", {1.f, 155 / 255.f, 0.f, 1.f}), fonts::Console);
      ui.Text(fonts::Console, completions[(size_t)i], ex + 6.f * s, listY + (float)i * rowH2 + 2.f * s,
              armed ? col("Menu.ArmedTextColor", {0, 0, 0, 1}) : col("Menu.TextColor", {1, 1, 1, 1}));
    }
  }
}


// --- the weapon selection (CHudWeaponSelection, HUDTYPE_BUCKETS, the PC layout;
// behaviour checked against the SDK's hl2/hud_weaponselection.cpp, written anew):
//  - a row of the six buckets centred on the screen at HudWeaponSelection's top:
//    width = 5 * (SmallBoxSize + BoxGap) + LargeBoxWide;
//  - a bucket without the highlighted weapon is one SmallBoxSize box: BoxColor with
//    its number when it holds weapons, EmptyBoxColor and no number when it is empty;
//  - the highlighted weapon's bucket opens into a column of LargeBoxWide x
//    LargeBoxTall boxes, one per weapon, BoxGap apart; the bucket's number sits
//    in the first box at SelectionNumberXPos/YPos (HudSelectionNumbers, NumberColor);
//  - box alpha: the highlighted one SelectionAlpha, the others SelectionAlpha *
//    Alpha / 255 (Alpha is 128 on the PC: OpenWeaponSelectionMenu);
//  - the highlighted box is SelectedBoxColor (WeaponHighlight flashes it
//    "250 220 0 80" and fades it to BgColor in 1.5 s); its icon is drawn twice:
//    the blurred WeaponIconsSelected face, then the plain WeaponIcons face, in
//    SelectedFgColor; the others only the plain face in FgColor;
//  - the highlighted weapon's name (its printname, localized) is typed out under
//    the icon at TextYPos in HudSelectionText / TextColor, TextScan of its letters.
struct WeaponSelEntry {
  std::string icon;          // the glyph of the weapon's icon font
  std::string name;          // the localized printname
  bool selected = false;     // the highlighted weapon
};
struct WeaponSelState {
  bool visible = false;
  int activeBucket = -1;                  // the bucket that opens (0..5)
  std::vector<WeaponSelEntry> buckets[6]; // the owned weapons of each bucket, in order
};
using WeaponSelMetrics = TextMetrics;

inline void BuildWeaponSelectionScene(xs::ui::Canvas& ui, const xs::ui::HudScheme& scheme, const xs::ui::Color& fg,
                                      float W, float H, const WeaponSelState& st, const WeaponSelMetrics& m,
                                      const xs::ui::HudAnimationController* anim = nullptr) {
  if (!st.visible) return;
  const float s = H / 480.f;
  float pos[2] = {0.f, 16.f * s}, size[2] = {0.f, 0.f};
  xs::ui::ResolveElement(scheme, "HudWeaponSelection", (int)W, (int)H, pos, size);
  const auto el = scheme.elements.find(kv::ToLower("HudWeaponSelection"));
  auto prop = [&](const char* key, float def) {
    if (el == scheme.elements.end()) return def * s;
    const auto p = el->second.props.find(kv::ToLower(key));
    return (p == el->second.props.end() ? def : (float)std::atof(p->second.c_str())) * s;
  };
  // the CPanelAnimationVar defaults of the panel
  const float small = std::floor(prop("SmallBoxSize", 32.f)), largeW = std::floor(prop("LargeBoxWide", 108.f)),
              largeH = std::floor(prop("LargeBoxTall", 72.f)), gap = std::floor(prop("BoxGap", 12.f));
  const float numX = prop("SelectionNumberXPos", 4.f), numY = prop("SelectionNumberYPos", 4.f);
  const float textY = prop("TextYPos", 54.f);
  auto schemeColor = [&](const char* name, xs::ui::Color def) {
    const auto it = scheme.colors.find(kv::ToLower(name));
    if (it == scheme.colors.end()) return def;
    const uint32_t c = it->second;
    return xs::ui::Color{(c & 0xff) / 255.f, ((c >> 8) & 0xff) / 255.f, ((c >> 16) & 0xff) / 255.f,
                         ((c >> 24) & 0xff) / 255.f};
  };
  auto animColor = [&](const char* name, xs::ui::Color def) {
    xs::ui::AnimValue v;
    if (!anim || !anim->GetValue("HudWeaponSelection", name, v)) return def;
    return xs::ui::Color{v.a / 255.f, v.b / 255.f, v.c / 255.f, v.d / 255.f};
  };
  auto animFloat = [&](const char* name, float def) {
    xs::ui::AnimValue v;
    return anim && anim->GetValue("HudWeaponSelection", name, v) ? v.a : def;
  };
  const xs::ui::Color boxBg = animColor("BoxColor", schemeColor("SelectionBoxBg", {0.f, 0.f, 0.f, 80.f / 255.f}));
  const xs::ui::Color emptyBg = animColor("EmptyBoxColor", schemeColor("SelectionEmptyBoxBg", {0.f, 0.f, 0.f, 80.f / 255.f}));
  const xs::ui::Color numberFg = animColor("NumberColor", schemeColor("SelectionNumberFg", {1.f, 220.f / 255.f, 0.f, 1.f}));
  const xs::ui::Color selBox = animColor("SelectedBoxColor", schemeColor("SelectionSelectedBoxBg", {0.f, 0.f, 0.f, 80.f / 255.f}));
  const xs::ui::Color fgCol = animColor("FgColor", fg);
  const xs::ui::Color selFg = animColor("SelectedFgColor", fg);
  const xs::ui::Color textCol = animColor("TextColor", schemeColor("SelectionTextFg", {1.f, 220.f / 255.f, 0.f, 1.f}));
  const float alphaOverride = animFloat("Alpha", 128.f);          // 0..255
  const float selAlphaOverride = animFloat("SelectionAlpha", 255.f);
  const float textScan = std::clamp(animFloat("TextScan", 1.f), 0.f, 1.f);
  const float radius = std::max(4.f, std::floor(8.f * s * 0.5f));
  auto scaled = [](xs::ui::Color c, float alpha255) {  // DrawBox: the colour's alpha times alpha / 255
    c.a *= std::clamp(alpha255 / 255.f, 0.f, 1.f);
    return c;
  };
  auto drawBox = [&](float x, float y, float w, float h, xs::ui::Color c, float alpha255, int number) {
    ui.RoundedRect(x, y, w, h, scaled(c, alpha255), radius, fonts::Body);
    if (number >= 0) {
      xs::ui::Color nc = scaled(numberFg, alpha255);
      nc.additive = true;
      ui.Text(fonts::SelNumbers, std::to_string(number), x + numX, y + numY, nc);
    }
  };
  const float rowW = 5.f * (small + gap) + largeW;
  float x = std::floor((W - rowW) * 0.5f);
  const float y0 = pos[1];
  for (int b = 0; b < 6; b++) {
    const auto& list = st.buckets[b];
    if (b == st.activeBucket && !list.empty()) {
      float yy = y0;
      for (size_t i = 0; i < list.size(); i++) {
        const WeaponSelEntry& e = list[i];
        const float a = e.selected ? selAlphaOverride : selAlphaOverride * alphaOverride / 255.f;
        drawBox(x, yy, largeW, largeH, e.selected ? selBox : boxBg, a, i == 0 ? b + 1 : -1);
        xs::ui::Color col = e.selected ? selFg : fgCol;
        col.a *= std::clamp(a / 255.f, 0.f, 1.f);
        col.additive = true;  // WeaponIcons / WeaponIconsSelected are additive faces
        const float iw = m.W(fonts::Icons, e.icon), ih = m.H(fonts::Icons);
        const float ix = x + std::floor((largeW - iw) * 0.5f), iy = yy + std::floor((largeH - ih) * 0.5f);
        if (e.selected) {
          xs::ui::Color glow = col;
          glow.a = std::clamp(a / 255.f, 0.f, 1.f) * (selFg.a);
          ui.Text(fonts::IconsSelected, e.icon, ix, iy, glow);  // the active (blurred) version
        }
        ui.Text(fonts::Icons, e.icon, ix, iy, col);  // the inactive version over it
        if (e.selected && !e.name.empty()) {
          // the typed-out name: TextScan of its letters; each line centred on the
          // box, the next one 1.1 font heights lower ("\n" in the localized name)
          std::vector<std::string> lines(1);
          for (size_t c = 0; c < e.name.size(); c++) {
            if (e.name[c] == '\\' && c + 1 < e.name.size() && e.name[c + 1] == 'n') { lines.emplace_back(); c++; }
            else if (e.name[c] == '\n') lines.emplace_back();
            else if (e.name[c] != '\r') lines.back().push_back(e.name[c]);
          }
          size_t total = 0;
          for (const std::string& l : lines) total += l.size();
          size_t left = (size_t)std::floor((float)total * textScan + 0.0001f);
          xs::ui::Color tc = textCol;
          tc.additive = true;
          float ty = yy + textY;
          for (const std::string& l : lines) {
            const std::string shown = l.substr(0, std::min(left, l.size()));
            left -= shown.size();
            ui.Text(fonts::SelText, shown, x + std::floor((largeW - m.W(fonts::SelText, l)) * 0.5f), ty, tc);
            ty += std::floor(m.H(fonts::SelText) * 1.1f);
            if (left == 0) break;
          }
        }
        yy += largeH + gap;
      }
      x += largeW;
    } else {
      if (!list.empty()) drawBox(x, y0, small, small, boxBg, alphaOverride, b + 1);
      else drawBox(x, y0, small, small, emptyBg, alphaOverride, -1);
      x += small;
    }
    x += gap;
  }
}

// --- the crosshair: CHudCrosshair (the held weapon's "crosshair" glyph of the
// Crosshairs font, centred, in the HUD's Normal colour) and CHUDQuickInfo (the
// health and ammunition brackets either side of it). Checked against the SDK's
// hud_crosshair.cpp and hl2/hud_quickinfo.cpp, written anew:
//  - the brackets are the QuickInfo font's "[" "]" (full) over "{" "}" (empty),
//    cut vertically: the empty glyph shows the spent part from the top, the full
//    one the rest (CHud::DrawIconProgressBar, HUDPB_VERTICAL); left health of 100,
//    right the magazine (empty brackets for a weapon without one);
//  - their colour is Normal at alpha 138; at 25 health or less, or with a quarter
//    of the magazine left (CLIP_PERC_THRESHOLD 0.75), the bracket blinks in
//    Caution (|sin(8t)| * 128, put into a byte as the game does) after a warning
//    flash of about 1.3 s, and the warning sound plays once;
//  - the panel's alpha drops to 64 over 2 s once nothing has changed for 1 s,
//    and comes back to 255 in 0.5 s on a change;
//  - the qi_center sprite of hud_textures.txt is a 40x40 corner of a 128 texture
//    that is empty: nothing of it shows, so it is not drawn.
class QuickInfo {
 public:
  // per frame; returns the warning sound to play ("" for none)
  std::string Update(double t, float dt, int health, int clip, int clipMax) {
    std::string sound;
    frameTime_ = dt;
    if (health != lastHealth_) {
      lastEvent_ = t;
      lastHealth_ = health;
      if (health <= 25) {
        if (!warnHealth_) {
          healthFade_ = 255.f;
          warnHealth_ = true;
          sound = "HUDQuickInfo.LowHealth";
        }
      } else {
        warnHealth_ = false;
      }
    }
    if (clip != lastAmmo_) {
      lastEvent_ = t;
      lastAmmo_ = clip;
      const float perc = clipMax > 0 ? (float)clip / (float)clipMax : 1.f;
      if (clipMax > 1 && perc <= 1.f - 0.75f) {
        if (!warnAmmo_) {
          ammoFade_ = 255.f;
          warnAmmo_ = true;
          sound = "HUDQuickInfo.LowAmmo";
        }
      } else {
        warnAmmo_ = false;
      }
    }
    // OnThink: dim when nothing happened for QUICKINFO_EVENT_DURATION
    const bool elapsed = t - lastEvent_ > 1.0;
    if (elapsed && !dimmed_) { dimmed_ = true; Fade(t, 64.f, 2.f); }
    else if (!elapsed && dimmed_) { dimmed_ = false; Fade(t, 255.f, 0.5f); }
    return sound;
  }
  float Alpha(double t) const {
    if (fadeLen_ <= 0.f || t >= fadeStart_ + fadeLen_) return fadeTo_;
    const float k = (float)((t - fadeStart_) / fadeLen_);
    return fadeFrom_ + (fadeTo_ - fadeFrom_) * std::clamp(k, 0.f, 1.f);
  }
  // the warning blink of one side (DrawWarning); false once it is over
  bool Warning(double t, float& fade, float& alpha255) const {
    const int scale = (int)(std::fabs(std::sin(t * 8.0)) * 128.0);
    const float step = frameTime_ * 200.f;
    if (fade <= step) {
      if (scale < 40) { fade = 0.f; return false; }
      fade += step;
    }
    fade -= step;
    alpha255 = (float)((scale * 255) & 0xff);  // Color's alpha is a byte: the game's value wraps
    return true;
  }
  float healthFade_ = 0.f, ammoFade_ = 0.f;
  bool warnHealth_ = false, warnAmmo_ = false;

 private:
  void Fade(double t, float to, float len) {
    fadeFrom_ = Alpha(t);
    fadeTo_ = to;
    fadeStart_ = t;
    fadeLen_ = len;
  }
  int lastHealth_ = 100, lastAmmo_ = 0;
  double lastEvent_ = 0.0;
  bool dimmed_ = false;
  float frameTime_ = 0.f;
  double fadeStart_ = 0.0;
  float fadeLen_ = 0.f, fadeFrom_ = 255.f, fadeTo_ = 255.f;
};

struct CrosshairState {
  bool visible = false;      // a living player with a weapon, no menu over the view
  std::string glyph;         // the weapon's crosshair glyph (Crosshairs font)
  bool quickInfo = true;     // hud_quickinfo
  int health = 100;
  int clip = 0, clipMax = -1;
};

inline void BuildCrosshairScene(xs::ui::Canvas& ui, const xs::ui::HudScheme& scheme, float W, float H,
                                const CrosshairState& st, QuickInfo& qi, double t, const TextMetrics& m) {
  if (!st.visible) return;
  auto schemeColor = [&](const char* name, xs::ui::Color def) {
    const auto it = scheme.colors.find(kv::ToLower(name));
    if (it == scheme.colors.end()) return def;
    const uint32_t c = it->second;
    return xs::ui::Color{(c & 0xff) / 255.f, ((c >> 8) & 0xff) / 255.f, ((c >> 16) & 0xff) / 255.f,
                         ((c >> 24) & 0xff) / 255.f};
  };
  const xs::ui::Color normal = schemeColor("Normal", {1.f, 208.f / 255.f, 64.f / 255.f, 1.f});
  const xs::ui::Color caution = schemeColor("Caution", {1.f, 48.f / 255.f, 0.f, 1.f});
  const float cx = std::floor(W * 0.5f), cy = std::floor(H * 0.5f);
  // CHudCrosshair: the weapon's glyph centred, full alpha
  if (!st.glyph.empty()) {
    xs::ui::Color c = normal;
    c.additive = true;
    const float w = m.W(fonts::Crosshairs, st.glyph), h = m.H(fonts::Crosshairs);
    ui.Text(fonts::Crosshairs, st.glyph, cx - std::floor(w * 0.5f), cy - std::floor(h * 0.5f), c);
  }
  if (!st.quickInfo) return;
  // CHUDQuickInfo::Paint
  const float panelAlpha = qi.Alpha(t) / 255.f;
  const float lw = m.W(fonts::QuickInfo, "["), lh = m.H(fonts::QuickInfo);
  const float rw = m.W(fonts::QuickInfo, "]");
  const float yTop = cy - std::floor(lh * 0.5f);
  const float scalar = 138.f;
  const int sinScale = (int)(std::fabs(std::sin(t * 8.0)) * 128.0);
  auto bar = [&](float x, const char* full, const char* empty, float spent, bool warn, float& fade) {
    float a255 = 0.f;
    if (fade > 0.f && qi.Warning(t, fade, a255)) {
      xs::ui::Color c = caution;
      c.a = a255 / 255.f * panelAlpha;
      c.additive = true;
      ui.Text(fonts::QuickInfo, full, x, yTop, c);
      return;
    }
    xs::ui::Color c = warn ? caution : normal;
    c.a = (warn ? (float)((sinScale * 255) & 0xff) : scalar) / 255.f * panelAlpha;
    c.additive = true;
    const float split = yTop + std::floor(lh * std::clamp(spent, 0.f, 1.f));
    ui.TextClipped(fonts::QuickInfo, empty, x, yTop, c, yTop, split);         // the spent part, from the top
    ui.TextClipped(fonts::QuickInfo, full, x, yTop, c, split, yTop + lh);    // the rest
  };
  const float healthPerc = std::clamp((float)st.health / 100.f, 0.f, 1.f);
  bar(cx - lw * 2.f, "[", "{", 1.f - healthPerc, qi.warnHealth_, qi.healthFade_);
  float ammoSpent = 0.f;  // GetMaxClip1() <= 0: the bracket stays full
  if (st.clipMax > 0) ammoSpent = std::clamp(1.f - (float)st.clip / (float)st.clipMax, 0.f, 1.f);
  bar(cx + rw, "]", "}", ammoSpent, qi.warnAmmo_, qi.ammoFade_);
}

}  // namespace xs::demo
