// xs_demo: the GameUI dialogs of a Source game built from the game's own .res
// layouts (resource/optionssub*.res, newgamedialog.res, ...): the controls,
// their positions and labels come from the files, the localized texts from
// resource/*_english.txt, the look from the engine scheme (SourceScheme.res).
// VGUI semantics (Frame, PropertySheet tabs, PropertyDialog OK/Cancel/Apply at
// the bottom right, Label alignment, CheckButton, Slider, ComboBox, Divider,
// TextEntry, SectionedListPanel) were checked against the Source sources for
// reference only; the code is written anew. SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "ui_canvas.hpp"
#include "xsource/keyvalues.hpp"
#include "xsource/platform_ui.hpp"
#include "xsource/source_fs.hpp"

namespace xs::demo::vgui {

// --- localization ------------------------------------------------------------
// "lang" { "Tokens" { "GameUI_Options" "OPTIONS" ... } } files, UTF-16 or UTF-8
class Localizer {
 public:
  void Load(const xs::source::GameFileSystem& fs, const std::string& path) {
    std::vector<uint8_t> b;
    if (!fs.ReadFile(path, b)) return;
    std::string text = Decode(b);
    std::vector<xs::kv::Node> top;
    if (!xs::kv::Parse(text, top)) return;
    std::function<void(const std::vector<xs::kv::Node>&)> walk = [&](const std::vector<xs::kv::Node>& ns) {
      for (const xs::kv::Node& n : ns) {
        if (n.isBlock) walk(n.children);
        else tokens_.emplace(xs::kv::ToLower(n.key), n.value);  // the first file wins
      }
    };
    walk(top);
  }
  // "#GameUI_Options" -> "OPTIONS"; anything else (or an unknown token) as given
  std::string Find(const std::string& label) const {
    if (label.empty() || label[0] != '#') return label;
    auto it = tokens_.find(xs::kv::ToLower(label.substr(1)));
    return it == tokens_.end() ? label.substr(1) : it->second;
  }
  bool Has(const std::string& token) const { return tokens_.count(xs::kv::ToLower(token)) != 0; }

 private:
  static void PutUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out.push_back((char)cp);
    else if (cp < 0x800) { out.push_back((char)(0xC0 | (cp >> 6))); out.push_back((char)(0x80 | (cp & 0x3F))); }
    else { out.push_back((char)(0xE0 | (cp >> 12))); out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
           out.push_back((char)(0x80 | (cp & 0x3F))); }
  }
  static std::string Decode(const std::vector<uint8_t>& b) {
    if (b.size() >= 2 && b[0] == 0xFF && b[1] == 0xFE) {  // UTF-16LE with its mark
      std::string out;
      for (size_t i = 2; i + 1 < b.size(); i += 2) {
        uint32_t cp = (uint32_t)b[i] | ((uint32_t)b[i + 1] << 8);
        if (cp >= 0xD800 && cp < 0xE000) cp = '?';
        PutUtf8(out, cp);
      }
      return out;
    }
    return std::string(b.begin(), b.end());
  }
  std::map<std::string, std::string> tokens_;
};

// --- controls ----------------------------------------------------------------
enum class Kind { Label, Button, Check, Slider, Combo, Divider, TextEntry, ImagePanel, KeyList, Other };

struct Control {
  std::string name;     // fieldName
  std::string type;     // ControlName as written
  Kind kind = Kind::Other;
  float x = 0, y = 0, w = 0, h = 0;
  std::string text;     // localized labelText
  std::string align = "west";
  float insetX = 0.f;
  bool visible = true, enabled = true;
  std::string command;  // Button "Command"
  // state
  bool checked = false;
  float value = 0.f, vmin = 0.f, vmax = 1.f;  // Slider
  std::vector<std::string> items;            // ComboBox
  int sel = 0;
  // the cvar the control edits (filled by the dialog's owner)
  std::string cvar;
  bool negate = false;  // CCvarNegateCheckButton: checked while the value is negative / 0
  float scale = 1.f;    // the cvar value = control value * scale
};

inline Kind KindOf(const std::string& t) {
  if (t == "Label" || t == "URLLabel") return Kind::Label;
  if (t == "Button" || t == "URLButton") return Kind::Button;
  if (t == "CheckButton" || t == "CCvarToggleCheckButton" || t == "CCvarNegateCheckButton" ||
      t == "CKeyToggleCheckButton")
    return Kind::Check;
  if (t == "Slider" || t == "CCvarSlider") return Kind::Slider;
  if (t == "ComboBox" || t == "CLabeledCommandComboBox") return Kind::Combo;
  if (t == "Divider") return Kind::Divider;
  if (t == "TextEntry") return Kind::TextEntry;
  if (t == "ImagePanel") return Kind::ImagePanel;
  if (t == "SectionedListPanel") return Kind::KeyList;
  return Kind::Other;
}

// the PC/Linux conditions of the .res files: $WIN32 (PC), $LINUX, $POSIX
inline bool TagOk(const std::vector<std::string>& tags) {
  for (const std::string& t0 : tags) {
    std::string t = t0;
    if (!t.empty() && t.front() == '[') t.erase(0, 1);
    if (!t.empty() && t.back() == ']') t.pop_back();
    bool neg = false;
    if (!t.empty() && t[0] == '!') { neg = true; t.erase(0, 1); }
    t = xs::kv::ToLower(t);
    const bool on = t == "$win32" || t == "$linux" || t == "$posix";
    if (on == neg) return false;
  }
  return true;
}

// the controls of one .res layout (non-proportional GameUI pixels)
inline bool LoadControls(const xs::source::GameFileSystem& fs, const std::string& path,
                         const Localizer& loc, std::vector<Control>& out) {
  std::vector<uint8_t> b;
  if (!fs.ReadFile(path, b)) return false;
  std::vector<xs::kv::Node> top;
  if (!xs::kv::Parse(std::string(b.begin(), b.end()), top)) return false;
  const std::vector<xs::kv::Node>* blocks = &top;
  for (const xs::kv::Node& n : top)
    if (n.isBlock) { blocks = &n.children; break; }
  for (const xs::kv::Node& n : *blocks) {
    if (!n.isBlock || !TagOk(n.tags)) continue;
    auto get = [&](const char* k) {
      for (const xs::kv::Node& c : n.children)
        if (!c.isBlock && xs::kv::ToLower(c.key) == xs::kv::ToLower(k) && TagOk(c.tags)) return c.value;
      return std::string();
    };
    Control c;
    c.type = get("ControlName");
    c.kind = KindOf(c.type);
    c.name = get("fieldName").empty() ? n.key : get("fieldName");
    c.x = (float)std::atof(get("xpos").c_str());
    c.y = (float)std::atof(get("ypos").c_str());
    c.w = (float)std::atof(get("wide").c_str());
    c.h = (float)std::atof(get("tall").c_str());
    c.text = loc.Find(get("labelText"));
    if (!get("textAlignment").empty()) c.align = xs::kv::ToLower(get("textAlignment"));
    c.insetX = (float)std::atof(get("textinsetx").c_str());
    c.visible = get("visible") != "0";
    c.enabled = get("enabled") != "0";
    c.command = get("Command");
    // the Frame's own grips, caption and system buttons (drawn by PaintDialog)
    if (c.name.rfind("frame_", 0) == 0) continue;
    out.push_back(c);
  }
  return true;
}

// --- a dialog: a frame with optional property sheet pages ---------------------
struct Dialog {
  std::string title;
  float x = 0, y = 0, w = 512, h = 406;
  bool open = false;
  std::vector<std::string> tabs;               // the property sheet's tabs (empty: none)
  std::vector<std::vector<Control>> pages;     // one control list per tab
  int active = 0;
  std::vector<Control> frame;                  // controls on the frame itself
  bool okCancelApply = false;                  // PropertyDialog buttons
  bool dirty = false;                          // a value changed: Apply is enabled (Source PropertyDialog)
  // interaction
  bool dragging = false;
  float dragDx = 0, dragDy = 0;
  int comboOpen = -1;     // the open drop-down (index into the active list)
  bool comboOnFrame = false;
  int sliderDrag = -1;
  int keyRow = -1;        // the key list's selected row
  bool waitingKey = false;
  int keyScroll = 0;
  float hoverX = -1, hoverY = -1;
  // the key list rows (section titles have an empty command)
  struct KeyRow { std::string command, label; };
  std::vector<KeyRow> keyRows;

  static constexpr float kCaption = 28.f;  // the title bar (font tall + border 7)
  float ClientX() const { return x + 8.f; }
  float ClientY() const { return y + 6.f + kCaption; }
  float ClientW() const { return w - 16.f; }
  float ClientH() const { return h - 6.f - kCaption - 6.f; }
  // the sheet: the client area minus the bottom inset of 32 (the buttons' row)
  float SheetH() const { return okCancelApply ? ClientH() - 32.f : ClientH(); }
  static constexpr float kTab = 28.f;
  float PageX() const { return ClientX(); }
  float PageY() const { return ClientY() + (tabs.empty() ? 0.f : kTab); }
  std::vector<Control>& Active() { return tabs.empty() ? frame : pages[(size_t)active]; }

  void Center(float W, float H) {
    x = std::floor((W - w) * 0.5f);
    y = std::floor((H - h) * 0.5f);
  }
};

using Measure = std::function<float(const std::string&)>;

struct Theme {
  const xs::ui::HudScheme* scheme = nullptr;
  xs::ui::Color Get(const char* name, xs::ui::Color def) const {
    if (!scheme) return def;
    auto it = scheme->colors.find(xs::kv::ToLower(name));
    if (it == scheme->colors.end()) return def;
    const uint32_t c = it->second;
    return {(float)(c & 0xff) / 255.f, (float)((c >> 8) & 0xff) / 255.f,
            (float)((c >> 16) & 0xff) / 255.f, (float)((c >> 24) & 0xff) / 255.f};
  }
};

// the bottom-right buttons of a PropertyDialog: OK, Cancel, Apply (72 x 24,
// indent 8, from the right)
inline void PropertyButtons(const Dialog& d, float out[3][4]) {
  const float bw = 72.f, bh = 24.f;
  float bx = d.ClientX() + d.ClientW() - bw - 8.f;
  const float by = d.ClientY() + d.ClientH() - bh - 4.f;
  for (int i = 2; i >= 0; i--) {  // Apply, Cancel, OK from the right
    out[i][0] = bx; out[i][1] = by; out[i][2] = bw; out[i][3] = bh;
    bx -= bw + 8.f;
  }
}

// a control's absolute rectangle
inline void Abs(const Dialog& d, const Control& c, bool onFrame, float r[4]) {
  const float ox = onFrame ? d.x : d.PageX();
  const float oy = onFrame ? d.y : d.PageY();
  r[0] = ox + c.x; r[1] = oy + c.y; r[2] = c.w; r[3] = c.h;
}

inline void Border(xs::ui::Canvas& ui, float x, float y, float w, float h, bool raised,
                   const Theme& th, int font) {
  const xs::ui::Color br = th.Get("Border.Bright", {0.78f, 0.78f, 0.78f, 0.77f});
  const xs::ui::Color dk = th.Get("Border.Dark", {0.16f, 0.16f, 0.16f, 0.77f});
  const xs::ui::Color tl = raised ? br : dk, bt = raised ? dk : br;
  ui.Rect(x, y, w, 1.f, tl, font);
  ui.Rect(x, y, 1.f, h, tl, font);
  ui.Rect(x, y + h - 1.f, w, 1.f, bt, font);
  ui.Rect(x + w - 1.f, y, 1.f, h, bt, font);
}

inline bool Inside(float px, float py, const float r[4]) {
  return px >= r[0] && px < r[0] + r[2] && py >= r[1] && py < r[1] + r[3];
}

// paints one control
inline void PaintControl(xs::ui::Canvas& ui, const Dialog& d, const Control& c, bool onFrame,
                         const Theme& th, const Measure& measure, float lineH, int font,
                         const std::function<std::string(const std::string&)>& keyOf) {
  if (!c.visible) return;
  float r[4];
  Abs(d, c, onFrame, r);
  const xs::ui::Color text = th.Get("Label.TextColor", {0.87f, 0.87f, 0.87f, 1.f});
  const xs::ui::Color dull = th.Get("Label.DisabledFgColor1", {0.46f, 0.46f, 0.46f, 1.f});
  const xs::ui::Color fg = c.enabled ? text : dull;
  const bool hot = Inside(d.hoverX, d.hoverY, r) && c.enabled;
  auto label = [&](const std::string& s, float lx, float ly, float lw, float lh, xs::ui::Color col) {
    const float tw = measure ? measure(s) : 0.f;
    float tx = lx + c.insetX;
    if (c.align.find("east") != std::string::npos) tx = lx + lw - tw - c.insetX;
    else if (c.align == "center" || c.align == "north" || c.align == "south") tx = lx + (lw - tw) * 0.5f;
    ui.Text(font, s, tx, ly + (lh - lineH) * 0.5f, col);
  };
  switch (c.kind) {
    case Kind::Label:
      label(c.text, r[0], r[1], r[2], r[3], fg);
      break;
    case Kind::Button: {
      // RaisedBorder; armed (the mouse over it) brightens the text
      ui.Rect(r[0], r[1], r[2], r[3], th.Get("Button.BgColor", {0, 0, 0, 0}), font);
      Border(ui, r[0], r[1], r[2], r[3], true, th, font);
      const xs::ui::Color col = !c.enabled ? dull
                              : hot ? th.Get("Button.ArmedTextColor", {1, 1, 1, 1})
                                    : th.Get("Button.TextColor", {1, 1, 1, 1});
      const float tw = measure ? measure(c.text) : 0.f;
      const float bx = r[0] + (r[2] - tw) * 0.5f, by = r[1] + (r[3] - lineH) * 0.5f;
      if (!c.enabled) {
        // Label's disabled look: DisabledFgColor1 one pixel down-right, then
        // DisabledFgColor2 on top (an embossed text)
        ui.Text(font, c.text, bx + 1.f, by + 1.f, th.Get("Label.DisabledFgColor1", {0.46f, 0.46f, 0.46f, 1.f}));
        ui.Text(font, c.text, bx, by, th.Get("Label.DisabledFgColor2", {0.12f, 0.12f, 0.12f, 1.f}));
      } else {
        ui.Text(font, c.text, bx, by, col);
      }
      break;
    }
    case Kind::Check: {
      // the 12 x 12 box (DepressedBorder) at the left, the check, the text after it
      const float bs = 12.f, bx = r[0] + 2.f, by = r[1] + (r[3] - bs) * 0.5f;
      ui.Rect(bx, by, bs, bs, th.Get("CheckButton.BgColor", {0, 0, 0, 0.5f}), font);
      Border(ui, bx, by, bs, bs, false, th, font);
      if (c.checked) {
        const xs::ui::Color ck = th.Get("CheckButton.Check", {1, 1, 1, 1});
        for (int i = 0; i < 4; i++) ui.Rect(bx + 2.f + i, by + 5.f + i, 1.5f, 1.5f, ck, font);
        for (int i = 0; i < 6; i++) ui.Rect(bx + 5.f + i, by + 8.f - i, 1.5f, 1.5f, ck, font);
      }
      ui.Text(font, c.text, bx + bs + 6.f, r[1] + (r[3] - lineH) * 0.5f,
              hot ? th.Get("CheckButton.HighlightFgColor", fg) : fg);
      break;
    }
    case Kind::Slider: {
      // the label on top, the track in the middle, the nob, the ticks below
      const float ty = r[1] + r[3] * 0.5f;
      // (a CCvarSlider's caption is a separate Label of the page)
      const float tx0 = r[0] + 4.f, tx1 = r[0] + r[2] - 4.f;
      ui.Rect(tx0, ty - 2.f, tx1 - tx0, 4.f, th.Get("TextEntry.BgColor", {0, 0, 0, 0.5f}), font);
      Border(ui, tx0, ty - 2.f, tx1 - tx0, 4.f, false, th, font);
      for (int i = 0; i <= 10; i++) {
        const float kx = tx0 + (tx1 - tx0) * (float)i / 10.f;
        ui.Rect(kx, ty + 8.f, 1.f, 4.f, fg, font);
      }
      const float f = c.vmax != c.vmin ? std::clamp((c.value - c.vmin) / (c.vmax - c.vmin), 0.f, 1.f) : 0.f;
      const float nx = tx0 + (tx1 - tx0) * f - 4.f;
      ui.Rect(nx, ty - 8.f, 8.f, 16.f, th.Get("Frame.BgColor", {0.52f, 0.52f, 0.52f, 1.f}), font);
      Border(ui, nx, ty - 8.f, 8.f, 16.f, true, th, font);
      break;
    }
    case Kind::Combo: {
      ui.Rect(r[0], r[1], r[2], r[3], th.Get("TextEntry.BgColor", {0, 0, 0, 0.5f}), font);
      Border(ui, r[0], r[1], r[2], r[3], false, th, font);
      const std::string cur = c.sel >= 0 && c.sel < (int)c.items.size() ? c.items[(size_t)c.sel] : "";
      ui.Text(font, cur, r[0] + 4.f, r[1] + (r[3] - lineH) * 0.5f,
              c.enabled ? th.Get("TextEntry.TextColor", text) : dull);
      // the arrow button (Marlett "u"): a raised square with a down triangle
      const float aw = r[3] - 4.f, ax = r[0] + r[2] - aw - 2.f, ay = r[1] + 2.f;
      Border(ui, ax, ay, aw, aw, true, th, font);
      const xs::ui::Color arrow = th.Get("ComboBoxButton.ArrowColor", {0.75f, 0.75f, 0.75f, 1.f});
      for (int i = 0; i < 4; i++) ui.Rect(ax + aw * 0.5f - 4.f + i, ay + aw * 0.4f + i, 8.f - 2.f * i, 1.f, arrow, font);
      break;
    }
    case Kind::Divider:
      ui.Rect(r[0], r[1], r[2], 1.f, th.Get("Border.Dark", {0.16f, 0.16f, 0.16f, 0.77f}), font);
      ui.Rect(r[0], r[1] + 1.f, r[2], 1.f, th.Get("Border.Bright", {0.78f, 0.78f, 0.78f, 0.77f}), font);
      break;
    case Kind::TextEntry:
      ui.Rect(r[0], r[1], r[2], r[3], th.Get("TextEntry.BgColor", {0, 0, 0, 0.5f}), font);
      Border(ui, r[0], r[1], r[2], r[3], false, th, font);
      ui.Text(font, c.text, r[0] + 3.f, r[1] + (r[3] - lineH) * 0.5f, th.Get("TextEntry.TextColor", text));
      break;
    case Kind::KeyList: {
      // SectionedListPanel: the header row, then the sections and their rows
      ui.Rect(r[0], r[1], r[2], r[3], th.Get("ListPanel.BgColor", {0, 0, 0, 0.5f}), font);
      Border(ui, r[0], r[1], r[2], r[3], false, th, font);
      const float rowH = lineH + 2.f;
      const float keyX = r[0] + r[2] * 0.62f;
      const int rows = (int)((r[3] - 4.f) / rowH);
      for (int i = 0; i < rows && i + d.keyScroll < (int)d.keyRows.size(); i++) {
        const int idx = i + d.keyScroll;
        const Dialog::KeyRow& kr = d.keyRows[(size_t)idx];
        const float ry = r[1] + 2.f + (float)i * rowH;
        if (kr.command.empty()) {  // a section title
          if (kr.label.find("====") == std::string::npos)
            ui.Text(font, kr.label, r[0] + 6.f, ry, th.Get("Label.TextBrightColor", {1, 1, 1, 1}));
          continue;
        }
        const bool sel = idx == d.keyRow;
        if (sel)
          ui.Rect(r[0] + 1.f, ry, r[2] - 2.f, rowH, th.Get("ListPanel.SelectedBgColor", {1.f, 0.61f, 0.f, 1.f}), font);
        const xs::ui::Color rc = sel ? th.Get("ListPanel.SelectedTextColor", {0, 0, 0, 1})
                                     : th.Get("ListPanel.TextColor", text);
        ui.Text(font, kr.label, r[0] + 16.f, ry, rc);
        const std::string k = (sel && d.waitingKey) ? std::string("???") : (keyOf ? keyOf(kr.command) : "");
        ui.Text(font, k, keyX, ry, rc);
      }
      break;
    }
    default:
      break;
  }
}

// paints a whole dialog (frame, tabs, controls, OK/Cancel/Apply, the open combo list)
inline void PaintDialog(xs::ui::Canvas& ui, const Dialog& d, const Theme& th, const Measure& measure,
                        float lineH, int font,
                        const std::function<std::string(const std::string&)>& keyOf,
                        const std::string& okText, const std::string& cancelText,
                        const std::string& applyText, bool showButtons = true) {
  if (!d.open) return;
  // the frame: Frame.BgColor, FrameBorder (raised), the title
  ui.Rect(d.x, d.y, d.w, d.h, th.Get("Frame.BgColor", {0.52f, 0.52f, 0.52f, 0.83f}), font);
  Border(ui, d.x, d.y, d.w, d.h, true, th, font);
  ui.Text(font, d.title, d.x + 16.f, d.y + 8.f, th.Get("FrameTitleBar.TextColor", {1, 1, 1, 1}));
  ui.Text(font, "x", d.x + d.w - 20.f, d.y + 6.f, th.Get("FrameTitleButton.FgColor", {0.78f, 0.78f, 0.78f, 0.77f}));
  // the property sheet: the tabs in a row (the active one raised and joined to
  // the page), the page area framed
  if (!d.tabs.empty()) {
    float tx = d.ClientX();
    const float ty = d.ClientY();
    for (size_t i = 0; i < d.tabs.size(); i++) {
      const float tw = (measure ? measure(d.tabs[i]) : 60.f) + 24.f;
      const bool act = (int)i == d.active;
      const float th0 = act ? 2.f : 4.f;
      Border(ui, tx, ty + th0, tw, Dialog::kTab - th0 + (act ? 1.f : 0.f), true, th, font);
      ui.Text(font, d.tabs[i], tx + 12.f, ty + th0 + (Dialog::kTab - th0 - lineH) * 0.5f,
              act ? th.Get("PropertySheet.SelectedTextColor", {1, 1, 1, 1})
                  : th.Get("PropertySheet.TextColor", {0.87f, 0.87f, 0.87f, 1.f}));
      tx += tw + 1.f;
    }
    Border(ui, d.ClientX(), d.PageY(), d.ClientW(), d.SheetH() - Dialog::kTab, true, th, font);
  }
  const std::vector<Control>& list = d.tabs.empty() ? d.frame : d.pages[(size_t)d.active];
  for (const Control& c : list) PaintControl(ui, d, c, d.tabs.empty(), th, measure, lineH, font, keyOf);
  if (!d.tabs.empty())
    for (const Control& c : d.frame) PaintControl(ui, d, c, true, th, measure, lineH, font, keyOf);
  if (d.okCancelApply && showButtons) {
    float b[3][4];
    PropertyButtons(d, b);
    const std::string names[3] = {okText, cancelText, applyText};
    for (int i = 0; i < 3; i++) {
      Control c;
      c.kind = Kind::Button;
      c.text = names[i];
      c.x = b[i][0] - d.x; c.y = b[i][1] - d.y; c.w = b[i][2]; c.h = b[i][3];
      c.enabled = i != 2 || d.dirty;  // Apply waits for a change
      PaintControl(ui, d, c, true, th, measure, lineH, font, keyOf);
    }
  }
  // the open drop-down: a menu under the combo box
  if (d.comboOpen >= 0) {
    const std::vector<Control>& l = d.comboOnFrame ? d.frame : list;
    if (d.comboOpen < (int)l.size()) {
      const Control& c = l[(size_t)d.comboOpen];
      float r[4];
      Abs(d, c, d.comboOnFrame || d.tabs.empty(), r);
      const float rowH = lineH + 4.f;
      const float my = r[1] + r[3];
      ui.Rect(r[0], my, r[2], rowH * (float)c.items.size(),
              th.Get("Menu.BgColor", {0.63f, 0.63f, 0.63f, 0.25f}), font);
      ui.Rect(r[0], my, r[2], rowH * (float)c.items.size(), {0.f, 0.f, 0.f, 0.6f}, font);
      Border(ui, r[0], my, r[2], rowH * (float)c.items.size(), true, th, font);
      for (size_t i = 0; i < c.items.size(); i++) {
        const float iy = my + rowH * (float)i;
        const float ir[4] = {r[0], iy, r[2], rowH};
        const bool armed = Inside(d.hoverX, d.hoverY, ir);
        if (armed) ui.Rect(r[0] + 1.f, iy, r[2] - 2.f, rowH, th.Get("Menu.ArmedBgColor", {1.f, 0.61f, 0.f, 1.f}), font);
        ui.Text(font, c.items[i], r[0] + 6.f, iy + 2.f,
                armed ? th.Get("Menu.ArmedTextColor", {0, 0, 0, 1}) : th.Get("Menu.TextColor", {1, 1, 1, 1}));
      }
    }
  }
}

// the mouse on a dialog. Returns the command a click produced: a Button's
// "Command", "ok"/"cancel"/"apply", "close" (the title's x), "tab", "changed"
// (a control's value moved), "" for nothing.
inline std::string Mouse(Dialog& d, float mx, float my, bool pressed, bool down, float lineH,
                         float wheel = 0.f) {
  if (!d.open) return "";
  d.hoverX = mx;
  d.hoverY = my;
  // dragging the frame by its caption, or a slider's nob
  if (d.dragging) {
    if (!down) d.dragging = false;
    else { d.x = mx - d.dragDx; d.y = my - d.dragDy; }
    return "";
  }
  std::vector<Control>& list = d.Active();
  const bool listOnFrame = d.tabs.empty();
  if (d.sliderDrag >= 0) {
    if (!down || d.sliderDrag >= (int)list.size()) { d.sliderDrag = -1; return "changed"; }
    Control& c = list[(size_t)d.sliderDrag];
    float r[4];
    Abs(d, c, listOnFrame, r);
    const float f = std::clamp((mx - r[0] - 4.f) / std::max(r[2] - 8.f, 1.f), 0.f, 1.f);
    c.value = c.vmin + (c.vmax - c.vmin) * f;
    return "changed";
  }
  // the wheel scrolls the key list
  if (wheel != 0.f) {
    for (Control& c : list)
      if (c.kind == Kind::KeyList) {
        float r[4];
        Abs(d, c, listOnFrame, r);
        const int rows = (int)((r[3] - 4.f) / (lineH + 2.f));
        d.keyScroll = std::clamp(d.keyScroll - (int)wheel * 3, 0, std::max(0, (int)d.keyRows.size() - rows));
      }
  }
  if (!pressed) return "";
  // an open drop-down takes the click: an item selects, elsewhere closes
  if (d.comboOpen >= 0) {
    std::vector<Control>& l = d.comboOnFrame ? d.frame : list;
    const int idx = d.comboOpen;
    d.comboOpen = -1;
    if (idx < (int)l.size()) {
      Control& c = l[(size_t)idx];
      float r[4];
      Abs(d, c, d.comboOnFrame || listOnFrame, r);
      const float rowH = lineH + 4.f;
      const float rel = my - (r[1] + r[3]);
      if (mx >= r[0] && mx < r[0] + r[2] && rel >= 0.f && rel < rowH * (float)c.items.size()) {
        c.sel = (int)(rel / rowH);
        return "changed";
      }
    }
    return "";
  }
  // the title bar: the close box, else the drag grip
  if (my >= d.y && my < d.y + Dialog::kCaption && mx >= d.x && mx < d.x + d.w) {
    if (mx >= d.x + d.w - 24.f) return "close";
    d.dragging = true;
    d.dragDx = mx - d.x;
    d.dragDy = my - d.y;
    return "";
  }
  // (the tabs are hit by TabHit, which knows the text widths)
  // OK / Cancel / Apply
  if (d.okCancelApply) {
    float b[3][4];
    PropertyButtons(d, b);
    static const char* const kCmd[3] = {"ok", "cancel", "apply"};
    for (int i = 0; i < 3; i++)
      if (Inside(mx, my, b[i])) return (i == 2 && !d.dirty) ? std::string() : std::string(kCmd[i]);
  }
  auto hitList = [&](std::vector<Control>& l, bool onFrame) -> std::string {
    for (size_t i = 0; i < l.size(); i++) {
      Control& c = l[i];
      if (!c.visible || !c.enabled) continue;
      float r[4];
      Abs(d, c, onFrame, r);
      if (!Inside(mx, my, r)) continue;
      switch (c.kind) {
        case Kind::Button: return c.command.empty() ? c.name : c.command;
        case Kind::Check: c.checked = !c.checked; return "changed";
        case Kind::Slider: d.sliderDrag = (int)i; return Mouse(d, mx, my, false, true, lineH);
        case Kind::Combo:
          if (!c.items.empty()) { d.comboOpen = (int)i; d.comboOnFrame = onFrame && !d.tabs.empty(); }
          return "";
        case Kind::KeyList: {
          const int row = (int)((my - r[1] - 2.f) / (lineH + 2.f)) + d.keyScroll;
          if (row >= 0 && row < (int)d.keyRows.size() && !d.keyRows[(size_t)row].command.empty()) {
            if (row == d.keyRow) d.waitingKey = true;  // a second click: wait for the new key
            d.keyRow = row;
          }
          return "";
        }
        default: break;
      }
    }
    return "";
  };
  std::string r = hitList(list, listOnFrame);
  if (!r.empty() || d.tabs.empty()) return r;
  return hitList(d.frame, true);
}

// the tab under the mouse (the tab widths follow the texts)
inline int TabHit(const Dialog& d, float mx, float my, const Measure& measure) {
  if (d.tabs.empty() || my < d.ClientY() || my >= d.ClientY() + Dialog::kTab) return -1;
  float tx = d.ClientX();
  for (size_t i = 0; i < d.tabs.size(); i++) {
    const float tw = (measure ? measure(d.tabs[i]) : 60.f) + 24.f;
    if (mx >= tx && mx < tx + tw) return (int)i;
    tx += tw + 1.f;
  }
  return -1;
}

inline Control* FindControl(std::vector<Control>& l, const std::string& name) {
  for (Control& c : l)
    if (xs::kv::ToLower(c.name) == xs::kv::ToLower(name)) return &c;
  return nullptr;
}

}  // namespace xs::demo::vgui
