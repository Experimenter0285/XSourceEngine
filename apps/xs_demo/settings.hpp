// xs_demo: the options pages (game, video, audio) as data. A page is a list of
// rows; each row edits one console variable (cvars.hpp) or runs an action. The
// menu draws the rows and passes Left, Right and Enter to ApplyRow.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "cvars.hpp"

namespace xs::demo {

struct SettingRow {
  enum class Kind { Number, Toggle, Choice, Resolution, Page, Action };
  Kind kind = Kind::Toggle;
  std::string label;
  std::string cvar;                  // Number, Toggle, Choice: the variable edited
  float step = 1.f;                  // Number: change per Left or Right
  int decimals = 0;                  // Number: digits shown
  bool zeroIsUnlimited = false;      // Number: 0 is shown as UNLIMITED
  std::vector<std::string> values;   // Choice: the variable's values, in order
  std::vector<std::string> names;    // Choice: the text shown for each value
  std::string target;                // Page: the page it opens; Action: the action name
};

// the window sizes the video page cycles through
inline const std::vector<std::string>& ResolutionList() {
  static const std::vector<std::string> kList = {"800x600",  "1024x640",  "1280x720",
                                                 "1280x800", "1366x768",  "1600x900",
                                                 "1920x1080"};
  return kList;
}

// the rows of one page: "options", "game", "video" or "audio". Vulkan is listed
// only when the build and the machine can actually create it (Vulkan 1.1+).
inline std::vector<SettingRow> SettingsPage(const std::string& page, bool vulkanAvailable = true) {
  using K = SettingRow::Kind;
  std::vector<SettingRow> rows;
  auto number = [&](const char* label, const char* cvar, float step, int decimals) {
    SettingRow r;
    r.kind = K::Number;
    r.label = label;
    r.cvar = cvar;
    r.step = step;
    r.decimals = decimals;
    rows.push_back(r);
  };
  auto toggle = [&](const char* label, const char* cvar) {
    SettingRow r;
    r.kind = K::Toggle;
    r.label = label;
    r.cvar = cvar;
    rows.push_back(r);
  };
  auto page_ = [&](const char* label, const char* target) {
    SettingRow r;
    r.kind = K::Page;
    r.label = label;
    r.target = target;
    rows.push_back(r);
  };
  auto action = [&](const char* label, const char* name) {
    SettingRow r;
    r.kind = K::Action;
    r.label = label;
    r.target = name;
    rows.push_back(r);
  };

  if (page == "options") {
    page_("GAME SETTINGS", "game");
    page_("VIDEO SETTINGS", "video");
    page_("AUDIO SETTINGS", "audio");
    action("SAVE SETTINGS", "save");
  } else if (page == "game") {
    number("MOUSE SENSITIVITY", "sensitivity", 0.1f, 2);
    number("FIELD OF VIEW", "fov", 5.f, 0);
    number("GRAVITY", "sv_gravity", 100.f, 0);
    toggle("SHOW FPS", "cl_showfps");
    toggle("INVERT MOUSE", "m_invert");
  } else if (page == "video") {
    SettingRow renderer;
    renderer.kind = K::Choice;
    renderer.label = "RENDERER";
    renderer.cvar = "r_api";
    renderer.values = {"opengl"};
    renderer.names = {"OPENGL"};
    if (vulkanAvailable) {
      renderer.values.push_back("vulkan");
      renderer.names.push_back("VULKAN");
    }
    rows.push_back(renderer);
    SettingRow display;
    display.kind = K::Choice;
    display.label = "DISPLAY";
    display.cvar = "r_fullscreen";
    display.values = {"0", "1"};
    display.names = {"WINDOWED", "FULLSCREEN"};
    rows.push_back(display);
    SettingRow res;
    res.kind = K::Resolution;
    res.label = "RESOLUTION";
    rows.push_back(res);
    toggle("VSYNC", "r_vsync");
    number("MAX FPS", "fps_max", 30.f, 0);
    rows.back().zeroIsUnlimited = true;
    toggle("TEMPORAL AA", "r_taa");
    number("TAA BLEND", "r_taa_blend", 0.05f, 2);
    number("TAA CLAMP", "r_taa_clamp", 0.25f, 1);
  } else if (page == "audio") {
    number("MASTER VOLUME", "snd_volume", 10.f, 0);
    toggle("MUTE", "snd_mute");
    // Source's three closed-caption modes; 0 really stops dialogue captions
    SettingRow cc;
    cc.kind = K::Choice;
    cc.label = "SUBTITLES";
    cc.cvar = "cc_subtitles";
    cc.values = {"0", "1", "2"};
    cc.names = {"OFF", "SOUND + SUBTITLES", "SUBTITLES"};
    rows.push_back(cc);
    action("TEST SOUND", "testsound");
  }
  return rows;
}

// the row's text, with the current value
inline std::string RowText(const SettingRow& row, const CVars& cvars) {
  char buf[96];
  switch (row.kind) {
    case SettingRow::Kind::Number: {
      const float v = cvars.Float(row.cvar);
      if (row.zeroIsUnlimited && v <= 0.f) return row.label + ": UNLIMITED";
      std::snprintf(buf, sizeof buf, "%.*f", row.decimals, (double)v);
      return row.label + ": " + buf;
    }
    case SettingRow::Kind::Toggle:
      return row.label + (cvars.Int(row.cvar) ? ": ON" : ": OFF");
    case SettingRow::Kind::Choice: {
      const CVar* var = cvars.Find(row.cvar);
      const std::string cur = var ? var->value : std::string();
      for (size_t i = 0; i < row.values.size(); i++)
        if (row.values[i] == cur) return row.label + ": " + row.names[i];
      return row.label + ": ?";
    }
    case SettingRow::Kind::Resolution:
      std::snprintf(buf, sizeof buf, "%dx%d", cvars.Int("r_width"), cvars.Int("r_height"));
      return row.label + ": " + buf;
    case SettingRow::Kind::Page:
    case SettingRow::Kind::Action:
      return row.label;
  }
  return row.label;
}

// Left (dir -1), Right (+1) or Enter (0) on a row. Pages and actions do not change
// a variable: their name is returned in *action ("page:game", "save", "testsound").
inline void ApplyRow(const SettingRow& row, CVars& cvars, int dir, std::string* action) {
  using K = SettingRow::Kind;
  if (action) action->clear();
  switch (row.kind) {
    case K::Number: {
      const float d = dir < 0 ? -row.step : row.step;
      cvars.SetClamped(row.cvar, cvars.Float(row.cvar) + d);
      break;
    }
    case K::Toggle:
      cvars.SetClamped(row.cvar, cvars.Int(row.cvar) ? 0.f : 1.f);
      break;
    case K::Choice: {
      const CVar* var = cvars.Find(row.cvar);
      const std::string cur = var ? var->value : std::string();
      size_t i = 0;
      while (i < row.values.size() && row.values[i] != cur) i++;
      if (row.values.empty()) break;
      const size_t n = row.values.size();
      i = dir < 0 ? (i + n - 1) % n : (i + 1) % n;
      cvars.Set(row.cvar, row.values[i]);
      break;
    }
    case K::Resolution: {
      const std::string cur = std::to_string(cvars.Int("r_width")) + "x" +
                              std::to_string(cvars.Int("r_height"));
      const auto& list = ResolutionList();
      size_t i = 0;
      while (i < list.size() && list[i] != cur) i++;
      const size_t n = list.size();
      i = dir < 0 ? (i + n - 1) % n : (i + 1) % n;
      const size_t x = list[i].find('x');
      cvars.SetClamped("r_width", (float)std::atoi(list[i].substr(0, x).c_str()));
      cvars.SetClamped("r_height", (float)std::atoi(list[i].substr(x + 1).c_str()));
      break;
    }
    case K::Page:
      if (action) *action = "page:" + row.target;
      break;
    case K::Action:
      if (action) *action = row.target;
      break;
  }
}

}  // namespace xs::demo
