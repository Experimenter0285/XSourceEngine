// Tests for the console key bindings (apps/xs_demo/console.hpp): key names,
// name lookups and the bind map. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>

#include "console.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
}  // namespace

int main() {
  // key names and back-lookup round-trip
  Check(xs::demo::KeyName('w') == "w", "letter key name");
  Check(xs::demo::KeyName(32) == "SPACE", "space key name");
  Check(xs::demo::KeyName(27) == "ESCAPE", "escape key name");
  Check(xs::demo::KeyName(304) == "SHIFT", "shift key name");
  Check(xs::demo::KeyName(600).empty(), "unknown code has no name");

  Check(xs::demo::KeyFromName("W") == 'w', "name lookup is case-insensitive");
  Check(xs::demo::KeyFromName("space") == 32, "space name lookup");
  Check(xs::demo::KeyFromName("Escape") == 27, "escape name lookup");
  Check(xs::demo::KeyFromName("shift") == 304, "shift name lookup");
  Check(xs::demo::KeyFromName("uparrow") == 200, "Source uparrow name");
  Check(xs::demo::KeyFromName("f12") == xs::demo::keys::kF1 + 11, "function keys (Source F1..F12)");
  Check(xs::demo::KeyFromName("MOUSE1") == xs::demo::keys::kMouse1, "mouse buttons are keys");
  Check(xs::demo::KeyFromName("MWHEELDOWN") == xs::demo::keys::kWheelDown, "the wheel is a key");
  Check(xs::demo::EngineKeyFromSdl(0x40000000 | 225) == 304, "SDL left shift is SHIFT");
  Check(xs::demo::EngineKeyFromSdl(0x40000000 | 226) == xs::demo::keys::kAlt, "SDL left alt is ALT");
  Check(xs::demo::SplitCommands("+jump; +duck").size() == 2, "a binding splits on ';'");

  for (int k = 'a'; k <= 'z'; k++)
    if (xs::demo::KeyFromName(xs::demo::KeyName(k)) != k) {
      Check(false, "letter round-trip");
      break;
    }

  // the bind map
  xs::demo::KeyBinds binds;
  binds.Bind('p', "screenshot");
  binds.Bind(xs::demo::KeyFromName("space"), "noclip");
  Check(*binds.Find('p') == "screenshot", "bound command is stored");
  Check(binds.Find('q') == nullptr, "unbound key returns nothing");
  binds.Bind('p', "god");
  Check(*binds.Find('p') == "god", "rebind replaces");
  Check(binds.Unbind('p'), "unbind reports success");
  Check(!binds.Unbind('p'), "unbind again reports nothing");
  binds.UnbindAll();
  Check(binds.ConfigLines().empty(), "unbindall clears everything");

  binds.Bind('w', "throw ball");
  binds.Bind(32, "noclip");
  const std::vector<std::string> lines = binds.ConfigLines();
  bool sawBind = false, sawSpace = false;
  for (const std::string& l : lines) {
    if (l == "bind \"w\" \"throw ball\"") sawBind = true;
    if (l == "bind \"SPACE\" \"noclip\"") sawSpace = true;
  }
  Check(sawBind && sawSpace, "config lines carry names and commands");
  // exec must accept a round trip: ParseLine splits every generated line into
  // bind + key name + command
  std::string cmd;
  std::vector<std::string> args;
  bool roundTrip = !lines.empty();
  for (const std::string& l : lines) {
    xs::demo::ParseLine(l, cmd, args);
    if (cmd != "bind" || args.size() != 2 || args[1].empty()) roundTrip = false;
  }
  Check(roundTrip, "every config line re-parses through the console");
  xs::demo::ParseLine("bind \"w\" \"throw ball\"", cmd, args);
  Check(cmd == "bind" && args.size() == 2 && args[0] == "w" &&
            args[1] == "throw ball",
        "a quoted argument keeps its spaces in ParseLine");

  binds.UnbindAll();
  binds.Bind('r', "cl_showpos 1");
  binds.Bind(303, "nothing");  // without a name: dropped from the lists
  bool sawR = false, sawNameless = false;
  for (const std::string& l : binds.List()) {
    if (l.find('r') == 0) sawR = true;
    if (l.find('nothing') != std::string::npos) sawNameless = true;
  }
  Check(sawR && !sawNameless, "bindlist skips keys without names");

  std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
