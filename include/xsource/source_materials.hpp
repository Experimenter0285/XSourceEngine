// xsource: Source material resolver (P4 stage 5). Maps a material name from a
// BSP (e.g. "BRICK/BRICKWALL031D") to its VMT, follows patch includes, and
// decodes the $basetexture VTF to RGBA8. All reads go through a GameFileSystem
// (gameinfo search paths, embedded map archive). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <string>
#include <vector>

#include "xsource/pixels.hpp"
#include "xsource/source_fs.hpp"
#include "xsource/vmt.hpp"

namespace xs::source {

class MaterialResolver {
 public:
  // mounts the game's search paths (gameinfo.txt order)
  bool OpenGame(const std::string& gameDir, std::string* err = nullptr);
  // a map's embedded PAKFILE: searched before everything else
  bool AddEmbeddedPak(std::vector<uint8_t> zipBytes, std::string* err = nullptr);
  // extra content after the game's search paths (Garry's Mod / an addon)
  bool AddContentDir(const std::string& dir, std::string* err = nullptr) {
    return fs_.AddContentDir(dir, err);
  }

  // material description by BSP name; patch includes are merged in
  bool LoadMaterial(const std::string& materialName, vmt::Material& out,
                    std::string* err = nullptr) const;
  // decoded $basetexture (mip 0) for a material name
  bool LoadTexture(const std::string& materialName, ImageRgba& out,
                   std::string* err = nullptr) const;

  const GameFileSystem& Files() const { return fs_; }

 private:
  bool LoadMaterialFile(const std::string& vmtPath, vmt::Material& out, int depth,
                        std::string* err) const;

  GameFileSystem fs_;
};

}  // namespace xs::source
