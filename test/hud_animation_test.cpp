// HUD animation scripts (HudAnimations.txt semantics): parsing, conditions,
// interpolation from the current value, delayed events, sequence restarts.
// Synthetic data only. SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>

#include "xsource/hud_animation.hpp"

using xs::ui::AnimValue;
using xs::ui::HudAnimationController;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
bool Near(float a, float b, float e = 0.01f) { return std::fabs(a - b) <= e; }
}  // namespace

int main() {
  const char* script = R"(
// comment
event Show
{
	Animate HudSuitPower BgColor "BgColor" Linear 0.0 1.0
	Animate HudSuitPower Size "102 36" Linear 0.0 0.0 [!$DECK]
	Animate HudSuitPower Size "112 44" Linear 0.0 0.0 [$DECK]
	Animate HudSuitPower Position "r16 c10" Linear 0.0 0.0
	RunEvent Later 0.5
}
event Later
{
	Animate HudHealth Blur "3" Deaccel 0.0 1.0
	SetVisible HudAmmo 0 0.0
}
event Hide
{
	Animate HudSuitPower Alpha "0" Accel 0.0 2.0
}
)";
  HudAnimationController c;
  auto colors = [](const std::string& n, AnimValue& out) {
    if (n == "BgColor") { out = {0, 0, 0, 76}; return true; }
    return false;
  };
  std::string err;
  Check(c.Parse(script, 1280, 720, colors, nullptr, &err), "the script parses");
  Check(c.EventCount() == 3 && c.HasEvent("show") && c.HasEvent("LATER"), "events by name, any case");

  c.SetValue("HudSuitPower", "BgColor", {0, 0, 0, 0});
  c.SetValue("HudSuitPower", "Alpha", {255, 0, 0, 0});
  c.SetValue("HudHealth", "Blur", {0, 0, 0, 0});
  c.RunEvent("Show", 10.0);
  c.Update(10.5);
  AnimValue v;
  Check(c.GetValue("hudsuitpower", "bgcolor", v) && Near(v.d, 38.f), "a colour name halfway: alpha 38 of 76");
  Check(c.GetValue("HudSuitPower", "Size", v) && Near(v.a, 153.f) && Near(v.b, 54.f),
        "the PC size line (proportional x1.5), the Deck line skipped");
  Check(c.GetValue("HudSuitPower", "Position", v) && Near(v.a, 1280.f - 24.f) && Near(v.b, 360.f + 15.f),
        "r/c positions from the right edge and the centre, scaled");
  Check(!c.GetValue("HudHealth", "Blur", v) || Near(v.a, 0.f), "a delayed event waits");
  c.Update(11.0);  // Later runs at 10.5 (posted), its animation starts now
  c.Update(11.25);
  c.GetValue("HudHealth", "Blur", v);
  std::printf("      blur %.3f\n", v.a);
  Check(Near(v.a, 3.f * std::sqrt(0.75f)), "Deaccel is sqrt(t) (the event ran at 10.5)");
  Check(!c.Visible("HudAmmo") && c.Visible("HudHealth"), "SetVisible hides one panel");
  c.Update(12.0);
  Check(c.GetValue("HudSuitPower", "BgColor", v) && Near(v.d, 76.f), "an animation ends on its target");

  // Accel from the current value; a restart of the event starts from where it is
  c.RunEvent("Hide", 20.0);
  c.Update(21.0);
  Check(c.GetValue("HudSuitPower", "Alpha", v) && Near(v.a, 255.f * (1.f - 0.25f)), "Accel is t^2");
  c.RunEvent("Hide", 21.0);  // restarted: from 191.25 to 0 over 2 s
  c.Update(22.0);
  Check(c.GetValue("HudSuitPower", "Alpha", v) && Near(v.a, 191.25f * 0.75f, 0.05f),
        "a restarted event animates from the current value");

  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
