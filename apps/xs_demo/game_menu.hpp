// xs_demo: the game's own menu. The entries come from the game's GameMenu.res
// (Half-Life) or gamemenu.res (Half-Life 2), the labels from gameui_<lang>.txt,
// and the title from gameinfo.txt or liblist.gam. So each game gets its own menu.
// Read-only: the files are the user's installed game data, nothing is copied.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <string>
#include <vector>

#include "xsource/source_fs.hpp"

namespace xs::demo {

struct GameMenuEntry {
  std::string label;    // display text (English, from the game's tokens)
  std::string command;  // the game's command name, e.g. "OpenNewGameDialog"
  bool inGame = false;  // "OnlyInGame": shown in the in-game menu only
  bool mainOnly = false;  // "NotInGame": shown in the main menu only
  bool hiddenInSingleplayer = false;  // "notsingle": hidden while a singleplayer game runs
  int order = 0;        // "InGameOrder", else the entry's own number
};

struct GameMenuInfo {
  std::string title;                    // the game's name, e.g. "HALF-LIFE 2"
  std::vector<GameMenuEntry> entries;   // sorted, only the entries this build can show
};

// One installed game for the "Change Game" list. A Source game folder is a
// folder holding gameinfo.txt; the older liblist.gam is accepted as well
// (facts checked against the SDK's gameinfo rules and xash3d-fwgs' scan).
struct InstalledGame {
  std::string dir;    // absolute folder path, passed to the next process as -game
  std::string label;  // title2/game from gameinfo.txt, else the folder name
  bool current = false;
};

// Scans `rootDir` (normally the folder holding the executable) for game
// folders and adds `currentDir` when it lies elsewhere. Known HL2 games keep
// the order hl2, episodic, ep2, lostcoast; other folders follow by name.
std::vector<InstalledGame> DiscoverGames(const std::string& rootDir,
                                         const std::string& currentDir);

// gameDir: the game folder (e.g. ".../Half-Life 2/hl2"). Returns false when the
// game has no readable menu file; the caller then uses its fallback menu.
// language: the Source short name of the selected language; its token table is
// loaded first, English second (the same fallback the engine's localizer uses).
bool LoadGameMenu(const std::string& gameDir, GameMenuInfo& out,
                  const std::string& language = "english");
bool LoadGameMenu(const xs::source::GameFileSystem& files, const std::string& gameDir,
                  GameMenuInfo& out, const std::string& language = "english");

}  // namespace xs::demo
