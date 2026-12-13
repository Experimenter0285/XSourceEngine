// xsource: HUD animation scripts, see hud_animation.hpp. Written from the
// behaviour described there (checked against the Source SDK's semantics).
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include "xsource/hud_animation.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace xs::ui {

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// one line of the script split into tokens: quoted strings, bare words, braces;
// // comments end the line. Lines are kept apart because a trailing [$COND]
// belongs to its own command.
std::vector<std::vector<std::string>> Lines(const std::string& text) {
  std::vector<std::vector<std::string>> out;
  std::vector<std::string> cur;
  size_t i = 0;
  auto endLine = [&]() {
    if (!cur.empty()) out.push_back(cur);
    cur.clear();
  };
  while (i < text.size()) {
    const char c = text[i];
    if (c == '\n') { endLine(); i++; continue; }
    if (std::isspace((unsigned char)c)) { i++; continue; }
    if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
      while (i < text.size() && text[i] != '\n') i++;
      continue;
    }
    if (c == '{' || c == '}') {
      endLine();
      cur.push_back(std::string(1, c));
      endLine();
      i++;
      continue;
    }
    std::string tok;
    if (c == '"') {
      i++;
      while (i < text.size() && text[i] != '"' && text[i] != '\n') tok.push_back(text[i++]);
      if (i < text.size() && text[i] == '"') i++;
      cur.push_back(tok);
      cur.back().insert(0, "\x01");  // marks a quoted token (a value, not a tag)
      continue;
    }
    while (i < text.size() && !std::isspace((unsigned char)text[i]) && text[i] != '{' &&
           text[i] != '}' && text[i] != '"')
      tok.push_back(text[i++]);
    cur.push_back(tok);
  }
  endLine();
  return out;
}

std::string Unquote(const std::string& t) { return (!t.empty() && t[0] == '\x01') ? t.substr(1) : t; }

bool DefaultCondition(const std::string& tag) {
  // the Source PC defines on Linux: $WIN32 (means "PC"), $LINUX, $POSIX
  std::string t = tag;
  bool negate = false;
  if (!t.empty() && t.front() == '[') t.erase(0, 1);
  if (!t.empty() && t.back() == ']') t.pop_back();
  if (!t.empty() && t[0] == '!') { negate = true; t.erase(0, 1); }
  t = Lower(t);
  const bool on = t == "$win32" || t == "$linux" || t == "$posix";
  return on != negate;
}

// a position token: [r|c]<number>, proportional, from the right edge / centre
float Position(const std::string& tok, int screenDim, float scale) {
  std::string s = tok;
  bool r = false, c = false;
  if (!s.empty() && (s[0] == 'r' || s[0] == 'R')) { r = true; s.erase(0, 1); }
  else if (!s.empty() && (s[0] == 'c' || s[0] == 'C')) { c = true; s.erase(0, 1); }
  int pos = (int)((float)std::atoi(s.c_str()) * scale);
  if (r) pos = screenDim - pos;
  if (c) pos = screenDim / 2 + pos;
  return (float)pos;
}

}  // namespace

bool HudAnimationController::Parse(const std::string& text, int screenW, int screenH,
                                   const ColorLookup& colors, const Condition& cond,
                                   std::string* err) {
  events_.clear();
  const float scale = (float)screenH / 480.f;
  const auto lines = Lines(text);
  auto condOk = [&](const std::string& tag) { return cond ? cond(tag) : DefaultCondition(tag); };
  for (size_t li = 0; li < lines.size(); li++) {
    const auto& ln = lines[li];
    if (Lower(Unquote(ln[0])) != "event" || ln.size() < 2) continue;
    const std::string name = Lower(Unquote(ln[1]));
    // "event Name [$COND]": an event of another platform is skipped whole
    const bool wanted = ln.size() < 3 || ln[2].size() < 2 || ln[2][0] != '[' || condOk(ln[2]);
    if (li + 1 >= lines.size() || lines[li + 1][0] != "{") {
      if (err) *err = "event " + name + " without a block";
      return false;
    }
    std::vector<Command> cmds;
    size_t k = li + 2;
    for (; k < lines.size() && lines[k][0] != "}"; k++) {
      std::vector<std::string> t = lines[k];
      // a trailing condition belongs to this command
      if (!t.empty() && t.back().size() > 1 && t.back()[0] == '[') {
        if (!condOk(t.back())) continue;
        t.pop_back();
      }
      if (t.empty()) continue;
      const std::string op = Lower(Unquote(t[0]));
      auto at = [&](size_t i) { return i < t.size() ? Unquote(t[i]) : std::string(); };
      Command c;
      if (op == "animate" && t.size() >= 6) {
        c.kind = Kind::Animate;
        c.panel = Lower(at(1));
        c.var = Lower(at(2));
        const std::string val = at(3);
        if (c.var == "position") {
          char a[64] = {0}, b[64] = {0};
          std::sscanf(val.c_str(), "%63s %63s", a, b);
          c.target.a = Position(a, screenW, scale);
          c.target.b = Position(b, screenH, scale);
        } else if (c.var == "xpos") {
          c.target.a = Position(val, screenW, scale);
        } else if (c.var == "ypos") {
          c.target.a = Position(val, screenH, scale);
        } else if (std::sscanf(val.c_str(), "%f %f %f %f", &c.target.a, &c.target.b, &c.target.c,
                               &c.target.d) == 0) {
          // a colour name of the scheme (unknown names: invisible black)
          AnimValue col;
          if (colors && colors(val, col)) c.target = col;
        }
        if (c.var == "size") {
          c.target.a = (float)(int)(c.target.a * scale);
          c.target.b = (float)(int)(c.target.b * scale);
        } else if (c.var == "wide" || c.var == "tall") {
          c.target.a = (float)(int)(c.target.a * scale);
        }
        size_t i = 4;
        const std::string f = Lower(at(i++));
        if (f == "accel") c.interp = Interp::Accel;
        else if (f == "deaccel") c.interp = Interp::Deaccel;
        else if (f == "spline") c.interp = Interp::Spline;
        else if (f == "bounce") c.interp = Interp::Bounce;
        else if (f == "pulse" || f == "bias" || f == "gain" || f == "flicker") {
          c.interp = f == "pulse" ? Interp::Pulse : f == "bias" ? Interp::Bias
                   : f == "gain" ? Interp::Gain : Interp::Flicker;
          c.param = (float)std::atof(at(i++).c_str());
        } else c.interp = Interp::Linear;
        c.start = (float)std::atof(at(i++).c_str());
        c.duration = (float)std::atof(at(i++).c_str());
      } else if (op == "runevent" || op == "stopevent") {
        c.kind = op == "runevent" ? Kind::RunEvent : Kind::StopEvent;
        c.event = Lower(at(1));
        c.start = (float)std::atof(at(2).c_str());
      } else if (op == "stopanimation") {
        c.kind = Kind::StopAnimation;
        c.panel = Lower(at(1));
        c.var = Lower(at(2));
        c.start = (float)std::atof(at(3).c_str());
      } else if (op == "stoppanelanimations") {
        c.kind = Kind::StopPanelAnimations;
        c.panel = Lower(at(1));
        c.start = (float)std::atof(at(2).c_str());
      } else if (op == "setvisible") {
        c.kind = Kind::SetVisible;
        c.panel = Lower(at(1));
        c.flag = std::atoi(at(2).c_str());
        c.start = (float)std::atof(at(3).c_str());
      } else if (op == "firecommand" || op == "playsound") {
        c.kind = op == "firecommand" ? Kind::FireCommand : Kind::PlaySound;
        c.start = (float)std::atof(at(1).c_str());
        c.text = at(2);
      } else {
        continue;  // SetFont/SetTexture/SetString/... : not used by the HUD here
      }
      cmds.push_back(c);
    }
    if (wanted) events_[name] = std::move(cmds);
    li = k;
  }
  return true;
}

bool HudAnimationController::HasEvent(const std::string& name) const {
  return events_.count(Lower(name)) != 0;
}

void HudAnimationController::RemoveSequence(const std::string& seq) {
  posted_.erase(std::remove_if(posted_.begin(), posted_.end(),
                               [&](const Posted& p) { return p.seq == seq; }),
                posted_.end());
  active_.erase(std::remove_if(active_.begin(), active_.end(),
                               [&](const Active& a) { return a.seq == seq; }),
                active_.end());
}

void HudAnimationController::RunEvent(const std::string& name, double now) {
  const std::string seq = Lower(name);
  auto it = events_.find(seq);
  if (it == events_.end()) return;
  now_ = now;
  RemoveSequence(seq);
  for (const Command& c : it->second) Exec(seq, c, now);
}

void HudAnimationController::Exec(const std::string& seq, const Command& c, double now) {
  if (c.kind == Kind::Animate) {
    Active a;
    a.seq = seq;
    a.panel = c.panel;
    a.var = c.var;
    a.startTime = now + c.start;
    a.endTime = a.startTime + c.duration;
    a.to = c.target;
    a.interp = c.interp;
    a.param = c.param;
    active_.push_back(a);
  } else {
    posted_.push_back({seq, c, now + c.start});
  }
}

float HudAnimationController::Shape(Interp f, float param, float pos) {
  constexpr float kPi = 3.14159265358979f;
  auto bias = [](float x, float b) { return std::pow(x, std::log(b) / std::log(0.5f)); };
  switch (f) {
    case Interp::Accel: return pos * pos;
    case Interp::Deaccel: return std::sqrt(pos);
    case Interp::Spline: return pos * pos * (3.f - 2.f * pos);
    case Interp::Pulse: return 0.5f + 0.5f * std::cos(pos * 2.f * kPi * param);
    case Interp::Bias: return bias(pos, param);
    case Interp::Gain:
      return pos < 0.5f ? bias(2.f * pos, 1.f - param) * 0.5f
                        : 1.f - bias(2.f - 2.f * pos, 1.f - param) * 0.5f;
    case Interp::Flicker: {
      static std::mt19937 rng(12345);
      return std::uniform_real_distribution<float>(0.f, 1.f)(rng) < param ? 1.f : 0.f;
    }
    case Interp::Bounce: {
      const float h1 = 0.33f, h2 = 0.67f, h3 = 1.f;
      if (pos < h1) return 1.f - std::sin(kPi * pos / h1);
      if (pos < h2) return 0.5f + 0.5f * (1.f - std::sin(kPi * (pos - h1) / (h2 - h1)));
      return 0.8f + 0.2f * (1.f - std::sin(kPi * (pos - h2) / (h3 - h2)));
    }
    case Interp::Linear:
    default: return pos;
  }
}

void HudAnimationController::Update(double now) {
  now_ = now;
  // posted commands first, in time order; a command may post or remove others,
  // so the queue is rescanned after each one (as the SDK does)
  for (bool again = true; again;) {
    again = false;
    for (size_t i = 0; i < posted_.size(); i++) {
      if (posted_[i].time > now) continue;
      const Posted p = posted_[i];
      posted_.erase(posted_.begin() + (long)i);
      const Command& c = p.cmd;
      switch (c.kind) {
        case Kind::RunEvent: RunEvent(c.event, now); break;
        case Kind::StopEvent: RemoveSequence(c.event); break;
        case Kind::StopAnimation:
          active_.erase(std::remove_if(active_.begin(), active_.end(),
                                       [&](const Active& a) {
                                         return a.panel == c.panel && a.var == c.var &&
                                                a.seq != p.seq;
                                       }),
                        active_.end());
          break;
        case Kind::StopPanelAnimations:
          active_.erase(std::remove_if(active_.begin(), active_.end(),
                                       [&](const Active& a) {
                                         return a.panel == c.panel && a.seq != p.seq;
                                       }),
                        active_.end());
          break;
        case Kind::SetVisible: visible_[c.panel] = c.flag == 1; break;
        case Kind::FireCommand: commands_.push_back(c.text); break;
        case Kind::PlaySound: sounds_.push_back(c.text); break;
        default: break;
      }
      again = true;
      break;
    }
  }
  // the animations in list order (a later one on the same variable wins)
  for (size_t i = 0; i < active_.size(); i++) {
    Active& a = active_[i];
    if (now < a.startTime) continue;
    if (!a.started) {
      AnimValue cur;
      GetValue(a.panel, a.var, cur);
      a.from = cur;
      a.started = true;
    }
    AnimValue v;
    const bool done = now >= a.endTime;
    if (done) {
      v = a.to;
    } else {
      const float pos = Shape(a.interp, a.param,
                              (float)((now - a.startTime) / std::max(a.endTime - a.startTime, 1e-6)));
      v.a = a.from.a + (a.to.a - a.from.a) * pos;
      v.b = a.from.b + (a.to.b - a.from.b) * pos;
      v.c = a.from.c + (a.to.c - a.from.c) * pos;
      v.d = a.from.d + (a.to.d - a.from.d) * pos;
    }
    values_[a.panel][a.var] = v;
    if (done) {
      active_.erase(active_.begin() + (long)i);
      i--;
    }
  }
}

void HudAnimationController::SetValue(const std::string& panel, const std::string& var,
                                      const AnimValue& v) {
  values_[Lower(panel)][Lower(var)] = v;
}

bool HudAnimationController::GetValue(const std::string& panel, const std::string& var,
                                      AnimValue& out) const {
  auto p = values_.find(Lower(panel));
  if (p == values_.end()) return false;
  auto v = p->second.find(Lower(var));
  if (v == p->second.end()) return false;
  out = v->second;
  return true;
}

bool HudAnimationController::Visible(const std::string& panel) const {
  auto it = visible_.find(Lower(panel));
  return it == visible_.end() || it->second;
}

std::vector<std::string> HudAnimationController::TakeCommands() {
  std::vector<std::string> out;
  out.swap(commands_);
  return out;
}

std::vector<std::string> HudAnimationController::TakeSounds() {
  std::vector<std::string> out;
  out.swap(sounds_);
  return out;
}

}  // namespace xs::ui
