// xsource: VPK (Valve package) reader - versions 1 and 2, multi-part archives.
// Written from the public VPK format description. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace xs::vpk {

// lowercase, '/' separators; used as the key for every lookup
std::string NormalizePath(const std::string& path);

class Archive {
 public:
  // dirPath: the "<name>_dir.vpk" file; data archives "<name>_NNN.vpk" are
  // found next to it. Loads the directory tree only, not the file data.
  bool Open(const std::string& dirPath, std::string* err = nullptr);

  bool Contains(const std::string& path) const;
  // `out` receives the whole file: preload bytes followed by the archive chunk
  bool Read(const std::string& path, std::vector<uint8_t>& out,
            std::string* err = nullptr) const;

  size_t Count() const { return entries_.size(); }
  // all normalized paths in sorted order (for listings and tests)
  std::vector<std::string> List() const;

 private:
  struct Part {
    uint16_t archive = 0;  // 0x7FFF = stored in the directory file itself
    uint32_t offset = 0;
    uint32_t length = 0;
  };
  struct Entry {
    uint16_t archive = 0;  // 0x7FFF = stored in the directory file itself
    uint32_t offset = 0;
    uint32_t length = 0;
    uint32_t crc = 0;
    // The preload/metadata bytes: Source stores small file prefixes in the
    // directory itself. The packed-store v2 tree calls the same bytes metadata.
    std::vector<uint8_t> preload;
    // The packed-store v2 ("nillerusr"/new Source) tree can split a file into
    // several archive parts; the classic tree and the tests use one part, so
    // this stays empty there and the archive/offset/length fields above apply.
    std::vector<Part> parts;
  };
  std::string ArchivePath(uint16_t index) const;

  std::string dirPath_;
  uint32_t headerSize_ = 0;
  uint32_t treeSize_ = 0;
  std::map<std::string, Entry> entries_;
};

}  // namespace xs::vpk
