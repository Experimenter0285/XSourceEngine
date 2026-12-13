// Tests for the console variables (apps/xs_demo/cvars.hpp): ranges, the cheat
// rule, aliases, and the archive file. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <fstream>
#include <string>

#include "cvars.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
}  // namespace

int main() {
  using xs::demo::CVars;
  using xs::demo::kCvarArchive;
  using xs::demo::kCvarCheat;

  CVars c;
  c.Register("sv_cheats", "0", "cheats");
  c.Register("sv_gravity", "800", "gravity", kCvarArchive);
  c.SetRange("sv_gravity", 0.f, 5000.f);
  c.Register("noclip_speed", "320", "cheat test", kCvarCheat);
  c.Alias("gravity", "sv_gravity");

  Check(c.Float("sv_gravity") == 800.f, "default value is read");
  Check(c.Set("sv_gravity", "600").empty() && c.Int("sv_gravity") == 600, "set a value");
  Check(c.Set("gravity", "700").empty() && c.Int("sv_gravity") == 700, "GoldSrc alias sets the same variable");
  // ConVar::SetValue: a bounded variable clamps quietly, a text reads as atof
  Check(c.Set("sv_gravity", "9000").empty() && c.Int("sv_gravity") == 5000, "out of range clamps to the bound");
  Check(c.Set("sv_gravity", "fast").empty() && c.Int("sv_gravity") == 0, "a text sets the number atof reads");
  Check(!c.Set("noclip_speed", "1").empty() && c.Int("noclip_speed") == 320, "cheat variable is locked");
  c.Set("sv_cheats", "1");
  Check(c.Set("noclip_speed", "1").empty() && c.Int("noclip_speed") == 1, "cheat variable opens with sv_cheats 1");
  Check(!c.Set("no_such_variable", "1").empty(), "unknown name is reported");

  c.SetClamped("sv_gravity", 99999.f);
  Check(c.Int("sv_gravity") == 5000, "SetClamped clamps to the range");

  // the archive: only archived variables, one per line
  const std::string path = "cvars_test_config.cfg";
  Check(c.WriteArchive(path), "archive is written");
  std::ifstream in(path);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  Check(text.find("sv_gravity \"5000\"") != std::string::npos, "archived variable is written with its value");
  Check(text.find("noclip_speed") == std::string::npos, "unarchived variable is not written");
  std::remove(path.c_str());

  std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
