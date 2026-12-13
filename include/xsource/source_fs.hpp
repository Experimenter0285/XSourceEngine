// xsource: Source game file system built from <game>/gameinfo.txt (P5 prep).
// Mounts the SearchPaths block in the order the game lists them: VPK
// directories (<name>_dir.vpk) and loose folders. Understands the tokens
// |all_source_engine_paths| (install root = parent of the game folder) and
// |gameinfo_path| (the game folder). Lookups inside loose folders ignore case,
// because shipped content mixes cases (e.g. "linux_fonts/DejaVuSans.ttf").
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "xsource/vpk.hpp"
#include "xsource/zip.hpp"

namespace xs::source {

class GameFileSystem {
 public:
  // gameDir: folder holding gameinfo.txt (e.g. ".../Half-Life 2/hl2").
  // Entries that do not exist are skipped; `*` mod wildcards are not expanded yet.
  bool OpenGame(const std::string& gameDir, std::string* err = nullptr);

  // a map's embedded PAKFILE (ZIP): always searched first
  bool AddEmbeddedPak(std::vector<uint8_t> zipBytes, std::string* err = nullptr);

  // An extra content folder mounted after the game's own search paths (a
  // Garry's Mod install for weapon_physgun, a mounted addon, ...). Its loose
  // folders and every *_dir.vpk next to them are added; the game's files keep
  // precedence. Returns true when at least one path was mounted.
  bool AddContentDir(const std::string& dir, std::string* err = nullptr);

  // reads a file by its game-relative path, e.g. "materials/brick/x.vmt"
  bool ReadFile(const std::string& path, std::vector<uint8_t>& out,
                std::string* err = nullptr) const;
  bool Exists(const std::string& path) const;
  // all mounted files matching a normalized prefix, for map/resource discovery
  std::vector<std::string> ListFiles(const std::string& prefix = std::string()) const;
  const std::string& GameDir() const { return gameDir_; }
  const std::string& InstallRoot() const { return installRoot_; }
  // the display name the game's gameinfo.txt gives: Source puts "game" in the
  // window title (xash3d prefers "title" and falls back to "game"). Empty when
  // the game has no gameinfo.txt.
  const std::string& GameName() const { return gameName_; }
  // the icon path gameinfo names (xash3d's "icon"); empty when absent. The
  // engine also looks for the standard resource/game.ico when this is empty.
  const std::string& GameIconName() const { return gameIcon_; }

  // human-readable mounts in search order ("vpk ..." / "dir ..." / "embedded")
  std::vector<std::string> Mounts() const;

  // path under `root` matching `rel` with case-insensitive components; on
  // success `found` is the real path of a regular file
  static bool FindCaseInsensitive(const std::string& root, const std::string& rel,
                                  std::string& found);

 private:
  enum class Kind { Embedded, Vpk, Dir };
  struct Mount {
    Kind kind = Kind::Dir;
    std::string path;
    vpk::Archive vpk;
    zip::Archive zip;
  };

  bool MountVpk(const std::string& dirFile);
  bool MountDir(const std::string& dir);

  std::string gameDir_;
  std::string installRoot_;
  std::string gameName_;
  std::string gameIcon_;
  std::vector<Mount> mounts_;
};

}  // namespace xs::source
