// xsource: search-path filesystem (bare files + Quake/HL .pak archives)
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "xsource/pixels.hpp"

namespace xs {

// A pak archive entry
struct PakEntry {
  uint32_t offset = 0;
  uint32_t length = 0;
  std::string pakPath; // which pak contains it
};

// Filesystem with ordered roots. Roots are directories; any *.pak in a root
// is scanned and its entries are visible as "<pakname>/<entry>" paths
// (the convention of older engines; also matches bare lookups).
class SearchFs {
 public:
  // dirs searched in order added
  void AddRoot(const std::string& dir);
  // true if path resolves; fills data (whole file)
  bool ReadFile(const std::string& path, std::vector<uint8_t>& out) const;
  // stats
  size_t PakCount() const { return paks_.size(); }
  const std::string* FindPakEntry(const std::string& path) const;

 private:
  std::vector<std::string> roots_;
  std::vector<std::string> paks_;
  std::map<std::string, PakEntry> pakEntries_; // lowercase path -> entry
};

// generic file read helper (used by tools/tests too)
bool ReadWholeFile(const std::string& path, std::vector<uint8_t>& out);

// WAD3 archive (Half-Life texture and font containers; kept for the menu fonts)
class WadArchive {
 public:
  WadArchive() = default;
  explicit WadArchive(const std::string& path) { Open(path); }
  bool Open(const std::string& path);   // loads the whole wad file
  bool Find(const std::string& name, ImageRgba& out) const;
  size_t LumpCount() const { return index_.size(); }
  const std::string& Path() const { return path_; }

 private:
  std::string path_;
  std::vector<uint8_t> data_;
  struct Lump {
    uint32_t offset = 0, size = 0;
  };
  std::map<std::string, Lump> index_;
};

} // namespace xs
