// xsource: ZIP reader for the archive embedded in Source BSP files (PAKFILE
// lump). Stored (0), DEFLATE (8) and LZMA (14, the Source ZIP header) entries
// are read. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace xs::zip {

class Archive {
 public:
  // takes ownership of the bytes and reads the central directory
  bool Open(std::vector<uint8_t> data, std::string* err = nullptr);

  // paths are normalised like VPK paths (lowercase, '/' separators)
  bool Contains(const std::string& path) const;
  bool Read(const std::string& path, std::vector<uint8_t>& out,
            std::string* err = nullptr) const;
  size_t Count() const { return entries_.size(); }
  std::vector<std::string> List() const;

 private:
  struct Entry {
    uint16_t method = 0;
    uint32_t localOffset = 0;
    uint32_t compSize = 0;
    uint32_t uncompSize = 0;
  };
  std::vector<uint8_t> data_;
  std::map<std::string, Entry> entries_;
};

}  // namespace xs::zip
