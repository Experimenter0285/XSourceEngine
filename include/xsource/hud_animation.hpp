// xsource: the HUD animation scripts of Source games (scripts/HudAnimations.txt):
// named events of timed commands that animate panel variables (Position, Size,
// Alpha, BgColor, FgColor, Blur, AuxPowerColor, ...). Semantics follow the
// VGUI AnimationController of the Source SDK (facts checked, code written anew):
//  - Animate <panel> <var> <value> <interpolator [param]> <start> <duration>;
//    the animation starts from the variable's value at its start time;
//  - RunEvent/StopEvent <event> <delay>, StopAnimation <panel> <var> <delay>,
//    StopPanelAnimations <panel> <delay>, SetVisible <panel> <0|1> <delay>,
//    FireCommand <delay> <command>, PlaySound <delay> <sound>;
//  - starting an event first removes that event's queued commands and running
//    animations; interpolators Linear, Accel, Deaccel, Spline, Pulse, Bias,
//    Gain, Flicker, Bounce;
//  - a command line may end in a condition ([$WIN32], [!$DECK], ...).
// Positions and sizes are in proportional units (480-tall design) scaled to the
// screen at parse time; "r"/"c" positions hang off the right edge / the centre.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace xs::ui {

struct AnimValue {
  float a = 0.f, b = 0.f, c = 0.f, d = 0.f;
};

class HudAnimationController {
 public:
  // colour names of the scheme ("BgColor" -> 0..255 RGBA); false when unknown
  using ColorLookup = std::function<bool(const std::string& name, AnimValue& out)>;
  // evaluates a [$COND] tag; nullptr: the Source PC defaults ($WIN32, $LINUX, $POSIX)
  using Condition = std::function<bool(const std::string& tag)>;

  // parses the script; screenW/H and the proportional scale (screenH / 480)
  // fix the positions and sizes. False (and *err) on a broken file.
  bool Parse(const std::string& text, int screenW, int screenH, const ColorLookup& colors,
             const Condition& cond = nullptr, std::string* err = nullptr);
  bool HasEvent(const std::string& name) const;
  size_t EventCount() const { return events_.size(); }

  // starts an event at time `now` (seconds)
  void RunEvent(const std::string& name, double now);
  // advances to `now`: due commands run, animations write their variables
  void Update(double now);

  // the variables: the panel's own value (set by the caller from its layout
  // and scheme before any animation) and what the animations made of it
  void SetValue(const std::string& panel, const std::string& var, const AnimValue& v);
  bool GetValue(const std::string& panel, const std::string& var, AnimValue& out) const;
  // SetVisible commands: the panel's visibility (true when never set)
  bool Visible(const std::string& panel) const;

  // what FireCommand / PlaySound asked for since the last call (cleared on read)
  std::vector<std::string> TakeCommands();
  std::vector<std::string> TakeSounds();

 private:
  enum class Interp { Linear, Accel, Deaccel, Spline, Pulse, Bias, Gain, Flicker, Bounce };
  enum class Kind { Animate, RunEvent, StopEvent, StopAnimation, StopPanelAnimations,
                    SetVisible, FireCommand, PlaySound };
  struct Command {
    Kind kind = Kind::Animate;
    std::string panel, var, event, text;  // lower-case panel/var/event names
    AnimValue target;
    Interp interp = Interp::Linear;
    float param = 0.f;
    float start = 0.f, duration = 0.f;  // Animate; the delay of the others
    int flag = 0;                        // SetVisible's 0/1
  };
  struct Active {
    std::string seq, panel, var;
    double startTime = 0, endTime = 0;
    AnimValue from, to;
    Interp interp = Interp::Linear;
    float param = 0.f;
    bool started = false;
  };
  struct Posted {
    std::string seq;
    Command cmd;
    double time = 0;
  };

  static float Shape(Interp f, float param, float pos);
  void Exec(const std::string& seq, const Command& c, double now);
  void RemoveSequence(const std::string& seq);

  std::map<std::string, std::vector<Command>> events_;  // lower-case event name
  std::vector<Active> active_;
  std::vector<Posted> posted_;
  std::map<std::string, std::map<std::string, AnimValue>> values_;
  std::map<std::string, bool> visible_;
  std::vector<std::string> commands_, sounds_;
  double now_ = 0;
};

}  // namespace xs::ui
