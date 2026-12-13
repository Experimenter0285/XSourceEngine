// xsource: the game's own window icon (Windows .ico and Source's game-icon.bmp).
//
// The original Source engine takes the window name from gameinfo.txt ("game")
// and the icon from the game's shipped resource (hl2/resource/game.ico); xash3d
// reads the GameInfo "icon" path (default "game.ico"). This module decodes those
// files from scratch so xs_demo shows the game itself, not a generic engine
// name and an empty window icon.
//
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "xsource/pixels.hpp"

namespace xs {

// A Windows icon (.ico): its BMP/DIB entries (1, 4, 8, 24 and 32 bits per
// pixel). An entry stored as PNG (a newer .ico may hold one) is skipped; the
// best DIB entry is chosen. `wantSize` <= 0: the largest entry, then the one
// with the most bits per pixel. The result is RGBA8, top-down.
bool DecodeIco(const uint8_t* bytes, size_t size, int wantSize, ImageRgba& out,
               std::string* err = nullptr);

// A BMP (Source's resource/game-icon.bmp): 1/4/8/24/32 bits per pixel, BI_RGB.
bool DecodeBmp(const uint8_t* bytes, size_t size, ImageRgba& out, std::string* err = nullptr);

// Either format, chosen by the signature ("MB" / the ICO directory header).
bool DecodeGameIcon(const uint8_t* bytes, size_t size, ImageRgba& out,
                    std::string* err = nullptr);

}  // namespace xs
