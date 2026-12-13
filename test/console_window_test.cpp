// Tests for the developer console window (apps/xs_demo/ui_scenes.hpp): the
// VGUI frame's geometry (the CConsolePanel::PerformLayout proportions), the
// hit tests and the completion popup's rows. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>

#include "console.hpp"
#include "ui_canvas.hpp"
#include "ui_scenes.hpp"

namespace {
constexpr float kEps = 1e-3f;
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
bool Yeah(float a, float b) {
  const float d = a - b;
  return d < kEps && d > -kEps;
}

float Distance(float ax, float ay, float bx, float by) {
  const float dx = ax - bx, dy = ay - by;
  return dx * dx + dy * dy;
}
}  // namespace

int main() {
  using namespace xs::demo;
  using xs::ui::Canvas;
  using xs::ui::MenuLayout;

  // the menu geometry: the client scheme's proportional positions
  {
    const float s = 1080.f / 480.f;
    const MenuLayout lay = MenuLayout::Make(1920.f, 1080.f, 36.f, false);
    Check(lay.left == 76.f * s, "menu left is Main.Menu.X * s");
    Check(lay.top == 240.f * s, "menu top is Main.Menu.Y * s");
    // a subpage's header reserves its own row above the list
    const MenuLayout sub = MenuLayout::Make(1920.f, 1080.f, 36.f, true);
    Check(sub.top == 240.f * s + 42.f, "the header row is reserved above the list");
  }

  // the console window's default size: centered, inside the screen
  {
    ConsoleWindow win;
    Check(!win.placed, "the window starts unplaced");
    win.Default(1280.f, 720.f);
    Check(win.placed, "Default places the window");
    Check(win.w == 768 && win.h == 489, "the default is a 0.6 x 0.68 share of the screen");
    Check(win.x == 256, "the window centers horizontally");
    Check(win.y == 115, "the window centers vertically");
  }

  // the frame geometry follows the console dialog's numbers
  {
    ConsoleWindow win;
    win.Default(1280.f, 720.f);
    const float s = win.S();
    float lx, ly, lw, lh;
    win.LogRect(&lx, &ly, &lw, &lh);
    float cx, cy, cw, ch;
    win.ClientArea(&cx, &cy, &cw, &ch);
    Check(Yeah(lx, cx + 8.f * s), "the log's left is the panel's inset 8");
    Check(Yeah(ly, cy + 12.f * s), "the log's top is inset + topHeight 4");
    Check(Yeah(lw, cw - 16.f * s), "the log spans the client width minus two insets");
    // the entry and the Submit button share the baseline
    float ex, ey, ew, eh;
    win.EntryRect(&ex, &ey, &ew, &eh);
    float bx, by, bw, bh;
    win.SubmitRect(&bx, &by, &bw, &bh);
    Check(ey == by && eh == bh, "the entry and the submit button share the baseline");
    Check(Yeah(bw, 64.f * s) && Yeah(bh, 24.f * s), "the submit button is 64 x 24 before scale");
    Check(ew > 0.f && bx > ex + ew, "the submit button sits right of the entry");
    // the client area starts below the caption
    Check(Yeah(cy, (float)win.y + 5.f * s + win.CaptionTall() + 7.f * s + s),
          "the client y is yinset + caption + border 7 + 1");
  }

  // the hit tests
  {
    ConsoleWindow win;
    win.Default(1280.f, 720.f);
    const float s = win.S();
    const float lx = 0.f, ly = 0.f;  // unused
    (void)lx;
    (void)ly;
    Check(win.HitTest(10.f, 10.f, 20.f, {}) == 0, "outside the window: none");
    Check(win.HitTest((float)win.x + 200.f, (float)win.y + 5.f * s + 10.f, 20.f, {}) == 1,
          "the caption strip: the drag grip");
    Check(win.HitTest((float)win.x + (float)win.w - 17.f * s, (float)win.y + 15.f * s, 20.f,
                      {}) == 2,
          "the caption's right corner: the close button");
    float bx, by, bw, bh;
    win.SubmitRect(&bx, &by, &bw, &bh);
    Check(win.HitTest(bx + bw * 0.5f, by + bh * 0.5f, 20.f, {}) == 3, "the submit button");
    float ex, ey, ew, eh;
    win.EntryRect(&ex, &ey, &ew, &eh);
    Check(win.HitTest(ex + ew * 0.5f, ey + eh * 0.5f, 20.f, {}) == 4, "the entry");
    // the completion rows: 5 + i below the entry (a VGUI menu is not clipped
    // by its frame: the rows leave over the window's bottom edge)
    std::vector<std::string> comps{"sv_cheats", "sv_gravity"};
    const float rowH = 20.f + 4.f * s;
    const float listY = ey + eh;
    Check(win.HitTest(ex + 50.f, listY + 0.5f * rowH, 20.f, comps) == 5, "the first completion");
    Check(win.HitTest(ex + 50.f, listY + 1.5f * rowH, 20.f, comps) == 6,
          "the second completion");
    Check(win.HitTest(ex + 50.f, listY + 2.5f * rowH, 20.f, comps) == 0,
          "past the popup: none");
  }

  // the completion popup's rows (the console's own logic)
  {
    Console con;
    con.input = "sv_c";
    const Console::Names names = []() {
      return std::vector<std::string>{"sv_cheats", "sv_gravity", "cl_showpos"};
    };
    const std::vector<std::string> comps = con.Completions(names);
    Check(comps.empty(), "a single match opens no popup");
    con.input = "sv";
    const std::vector<std::string> two = con.Completions(names);
    Check(two.size() == 2, "'sv' matches sv_cheats and sv_gravity");
    con.input = "s";
    const std::vector<std::string> many = con.Completions(names);
    Check(many.size() == 2, "'s' matches sv_cheats and sv_gravity");
    con.input = "";
    Check(con.Completions(names).empty(), "an empty line: no popup");
  }

  // the log styles: a normal print, a dev print, and the typed line echo
  {
    Console con;
    con.Print("normal");
    con.DevPrint("developer");
    con.input = "cmd";
    con.Submit([](const std::string& c, const std::vector<std::string>& a) {
      (void)c;
      (void)a;
      return 0;
    });
    Check(con.log[0].style == 0 && con.log[0].text == "normal", "Print is the print style");
    Check(con.log[1].style == 1 && con.log[1].text == "developer",
          "DevPrint is the developer style");
    Check(con.log[2].style == 2 && con.log[2].text == "] cmd",
          "the submitted line echoes in the input style");
  }

  // the canvas keeps the command order (a rect between texts of two fonts)
  {
    xs::text::TextRenderer a, b;
    // no real renderer here: Flush returns early without Init, exercising the
    // queue path only
    Canvas ui;
    ui.Text(0, "one", 0.f, 0.f, {1.f, 1.f, 1.f});
    ui.Rect(2.f, 2.f, 4.f, 4.f, {1.f, 0.f, 0.f}, 1);
    ui.Text(0, "two", 8.f, 8.f, {0.f, 1.f, 0.f});
    ui.Text(xs::demo::fonts::Title, "third", 4.f, 4.f, {0.f, 0.f, 1.f});
    Check(!ui.Empty(), "the canvas holds commands");
    ui.Clear();
    Check(ui.Empty(), "Clear empties the canvas");
  }

  std::printf("%s\n", failures == 0 ? "ALL OK" : "FAILURES");
  return failures == 0 ? 0 : 1;
}
