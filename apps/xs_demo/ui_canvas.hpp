// xs_demo: the UI drawing layer. One Canvas collects the frame's commands
// (solid rects and strings) and paints them in a strict painter's order: the
// commands reach one of the shared glyph hosts (a text renderer per font size)
// grouped into runs, and a host is flushed only when the command stream moves
// to another one — so a rect queued between two strings is ordered correctly
// even when the adjacent strings use a different font. The menu's list
// geometry lives in MenuLayout: the drawing pass and the mouse hover share the
// same numbers instead of each recomputing them.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "text_render.hpp"

namespace xs::ui {

struct Color {
  float r = 1.f, g = 1.f, b = 1.f, a = 1.f;
  // Source's additive blend (Bg_Additive): the glow digits of the HUD
  bool additive = false;
};

class Canvas {
 public:
  // font: the glyph host's index (see Setup/font list of the flush call);
  // textColor default: the drawn strings of the frame are marked with it
  void Rect(float x, float y, float w, float h, Color c, int font = -1) {
    Cmd cmd;
    cmd.kind = Cmd::Rect;
    cmd.font = font;
    cmd.x = x;
    cmd.y = y;
    cmd.w = w;
    cmd.h = h;
    cmd.color = c;
    cmds_.push_back(cmd);
  }
  void Text(int font, const std::string& s, float x, float y, Color c) {
    Cmd cmd;
    cmd.kind = Cmd::Text;
    cmd.font = font;
    cmd.x = x;
    cmd.y = y;
    cmd.color = c;
    cmd.text = s;
    cmds_.push_back(cmd);
  }
  // a string cut to the rows clipTop..clipBottom (screen pixels)
  void TextClipped(int font, const std::string& s, float x, float y, Color c, float clipTop, float clipBottom) {
    Text(font, s, x, y, c);
    cmds_.back().clipTop = clipTop;
    cmds_.back().clipBottom = clipBottom;
  }
  // the HUD panels' background (PaintBackgroundType "2"): the engine draws
  // three strips plus four rounded-corner textures; this geometric stand-in
  // paints the same silhouette — the middle band plus per-row corner rows
  // inset along a quarter circle of the corner radius
  void RoundedRect(float x, float y, float w, float h, Color c, float radius, int font = -1) {
    const float r = std::min(radius, std::min(w, h) * 0.5f);
    if (r < 1.f) {
      Rect(x, y, w, h, c, font);
      return;
    }
    Rect(x, y + r, w, h - 2.f * r, c, font);
    const int rows = std::max(1, (int)r);
    const float step = r / (float)rows;
    for (int i = 0; i < rows; i++) {
      const float dy = r - ((float)i + 0.5f) * step;
      const float inset = r - std::sqrt(std::max(0.f, r * r - dy * dy));
      const float ry0 = y + (float)i * step;
      const float rh = i == rows - 1 ? y + r - ry0 : step;
      Rect(x + inset, ry0, w - 2.f * inset, rh, c, font);
      const float low = (float)(i + 1) * step;
      Rect(x + inset, y + h - low, w - 2.f * inset, low - (float)i * step, c, font);
    }
  }
  // a picture drawn in the painter's order (the queued text and rects before it
  // are flushed first): `draw(screenW, screenH, x, y, w, h)` paints it
  using ImageFn = std::function<void(int, int, float, float, float, float)>;
  void Image(const ImageFn& draw, float x, float y, float w, float h) {
    Cmd cmd;
    cmd.kind = Cmd::Image;
    cmd.font = -1;
    cmd.x = x; cmd.y = y; cmd.w = w; cmd.h = h;
    cmd.image = draw;
    cmds_.push_back(cmd);
  }
  void Clear() { cmds_.clear(); }
  bool Empty() const { return cmds_.empty(); }

  // draws the commands in order on a screenW x screenH window. hosts: the
  // glyph pools by index, all pointing at the same IRenderer; a command's
  // font -1 means "the host of the previous command" (the first defaults to 0).
  // The queue is flushed on a host change OR a blend-mode change (normal
  // transparent vs Source's additive quads), so the painter's order holds.
  void Flush(text::TextRenderer* const* hosts, int hostCount, int screenW, int screenH) {
    int open = -1;  // the host whose queue holds unflushed commands
    bool openAdd = false;
    int rects = 0, texts = 0;
    auto closeOpen = [&]() {
      if (open >= 0) {
        rects = texts = 0;
        hosts[open]->Flush(screenW, screenH, openAdd);
      }
    };
    for (const Cmd& cmd : cmds_) {
      if (cmd.kind == Cmd::Image) {
        closeOpen();
        open = -1;
        if (cmd.image) cmd.image(screenW, screenH, cmd.x, cmd.y, cmd.w, cmd.h);
        continue;
      }
      const int host = cmd.font >= 0 ? cmd.font : (open >= 0 ? open : 0);
      if (host >= hostCount || !hosts[host]) continue;
      if (host != open || cmd.color.additive != openAdd) {
        closeOpen();
        open = host;
        openAdd = cmd.color.additive;
      }
      if (cmd.kind == Cmd::Rect) {
        rects++;
        hosts[open]->AddRect(cmd.x, cmd.y, cmd.w, cmd.h, cmd.color.r, cmd.color.g,
                             cmd.color.b, cmd.color.a);
      } else {
        texts++;
        hosts[open]->Add(cmd.text, cmd.x, cmd.y, cmd.color.r, cmd.color.g,
                         cmd.color.b, cmd.color.a, cmd.clipTop, cmd.clipBottom);
      }
    }
    closeOpen();
    (void)rects;
    (void)texts;
  }

 private:
  struct Cmd {
    enum Kind { Rect, Text, Image } kind = Rect;
    int font = 0;  // -1: keep the previous host
    float x = 0, y = 0, w = 0, h = 0;
    Color color;
    std::string text;
    float clipTop = -1e9f, clipBottom = 1e9f;
    ImageFn image;
  };
  std::vector<Cmd> cmds_;
};

// the menu list's shared geometry. From the game's own scheme: the GameUI
// menu reads "Main.Menu.X"/"Main.Menu.Y" and "Main.BottomBorder" out of the
// client scheme and scales them proportionally (the height over a 480-tall
// screen); the logo of the game sits bottom-aligned right above the list.
struct MenuLayout {
  float left = 0;    // the column's left edge
  float top = 0;     // the first visible row's y
  float rowH = 0;    // one row's height (a text line plus a gap)
  float panelW = 0;  // how far right a row keeps accepting the cursor
  int maxRows = 0;   // the rows fitting on the screen

  static MenuLayout Make(float W, float H, float lineH, bool headerRow = false) {
    MenuLayout lay;
    const float s = H / 480.f;  // the scheme's proportional unit
    lay.left = 76.f * s;        // "Main.Menu.X"
    lay.top = 240.f * s;        // "Main.Menu.Y"
    lay.rowH = lineH + 6.f;
    if (headerRow) {
      // a subpage's header occupies the row right above the list
      lay.top += lay.rowH;
    }
    lay.panelW = W * 0.5f;
    // the rows fit above the "Main.BottomBorder" strip at the screen's bottom
    lay.maxRows = lay.rowH > 0 ? (int)((H - 32.f * s - lay.top) / lay.rowH) : 0;
    if (lay.maxRows < 3) lay.maxRows = 3;
    return lay;
  }

  // the index of the scrolled top row so the selection stays visible
  int FirstRow(int itemCount, int selected) const {
    if (selected >= maxRows)
      return std::min(selected - maxRows + 1, std::max(itemCount - maxRows, 0));
    return 0;
  }

  // the hover hit test: a horizontal window that starts before the marker bar
  // (the marker sits left of the text) and reaches to mid screen
  int RowAt(float mx, float my, int itemCount, int first) const {
    if (mx < left - 28.f || mx >= left + panelW || rowH <= 0) return -1;
    for (int i = std::max(first, 0); i < itemCount; i++) {
      const float ry = top + (float)(i - first) * rowH;
      if (my >= ry && my < ry + rowH) return i;
    }
    return -1;
  }

  // a row rectangle's y (the i-th item of the scrolled list)
  float RowY(int first, int i) const { return top + (float)(i - first) * rowH; }
};

}  // namespace xs::ui
