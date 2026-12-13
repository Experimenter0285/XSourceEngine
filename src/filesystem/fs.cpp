// xsource: filesystem + .pak archive reading
// Written from scratch (Quake pak format, documented publicly). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/fs.hpp"

#include <cstdio>
#include <cctype>
#include <cstring>
#include <map>

namespace xs {

bool ReadWholeFile(const std::string& path, std::vector<uint8_t>& out) {
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = false;
    if (sz >= 0) {
      out.resize((size_t)sz);
      ok = sz == 0 || std::fread(out.data(), 1, (size_t)sz, f) == (size_t)sz;
    }
    std::fclose(f);
    return ok;
  }
  return false;
}

namespace {

#pragma pack(push, 1)
struct PakHeader {
  char magic[4];   // "PACK"
  int32_t dirofs;  // byte offset of directory in pak
  int32_t dirlen;  // byte length of directory
};
struct PakDirEntry {
  char name[56];
  int32_t filepos;
  int32_t filelen;
};
#pragma pack(pop)

std::string NormalizePath(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
  }
  return s;
}

bool ScanPak(const std::string& pakPath, const std::vector<uint8_t>& data,
             std::map<std::string, PakEntry>& out) {
  if (data.size() < sizeof(PakHeader)) return false;
  PakHeader h;
  std::memcpy(&h, data.data(), sizeof(PakHeader));
  if (h.magic[0] != 'P' || h.magic[1] != 'A' || h.magic[2] != 'C' || h.magic[3] != 'K')
    return false;
  if (h.dirofs < 0 || h.dirlen < 0) return false;
  if ((int32_t)h.dirlen % (int32_t)sizeof(PakDirEntry) != 0) return false;
  uint32_t count = (uint32_t)h.dirlen / sizeof(PakDirEntry);
  if (count > 1000000) return false;
  if ((size_t)h.dirofs + (size_t)h.dirlen > data.size()) return false;

  for (uint32_t i = 0; i < count; i++) {
    const uint8_t* p = data.data() + h.dirofs + i * sizeof(PakDirEntry);
    PakDirEntry e;
    std::memcpy(&e, p, sizeof(PakDirEntry));
    size_t pos = (size_t)e.filepos;
    if (e.filelen < 0 || pos + (size_t)e.filelen > data.size()) continue;
    std::string name;
    for (int k = 0; k < 56 && e.name[k]; k++) name.push_back(e.name[k]);
    if (name.empty()) continue;
    PakEntry pe;
    pe.pakPath = pakPath;
    pe.offset = (uint32_t)e.filepos;
    pe.length = (uint32_t)e.filelen;
    out.insert({NormalizePath(name), pe});
  }
  return true;
}

} // namespace

void SearchFs::AddRoot(const std::string& dir) {
  roots_.push_back(dir);

}

bool SearchFs::ReadFile(const std::string& pathIn, std::vector<uint8_t>& out) const {
  std::string path = NormalizePath(pathIn);

  // 1) pak archives
  if (auto it = pakEntries_.find(path); it != pakEntries_.end()) {
    std::vector<uint8_t> pak;
    if (ReadWholeFile(it->second.pakPath, pak) &&
        (size_t)it->second.offset + it->second.length <= pak.size()) {
      out.assign(pak.begin() + it->second.offset, pak.begin() + it->second.offset + it->second.length);
      return true;
    }
  }

  // 2) explicit roots
  for (const auto& root : roots_) {
    std::string full = root + (root.empty() ? "" : "/") + pathIn;
    if (ReadWholeFile(full, out)) return true;
  }
  // 3) bare relative path
  return ReadWholeFile(pathIn, out);
}

// ---------------- WAD3 -------------------------------------------------

bool WadArchive::Open(const std::string& path) {
  path_ = path;
  if (!ReadWholeFile(path, data_)) return false;
  if (data_.size() < 12) return false;
  // magic: "WAD2" (quake) or "WAD3" (half-life); both share the layout we need
  const uint8_t* p = data_.data();
  if (std::memcmp(p, "WAD", 3) != 0) return false;
  auto i32at = [&](size_t pos) -> int32_t {
    return (int32_t)((uint32_t)p[pos] | ((uint32_t)p[pos + 1] << 8) |
                     ((uint32_t)p[pos + 2] << 16) | ((uint32_t)p[pos + 3] << 24));
  };
  int32_t dirEntryCount = i32at(4);
  int32_t dirOffset = i32at(8);
  if (dirEntryCount <= 0 || dirEntryCount > 200000) return false;
  size_t dirEnd = (size_t)dirOffset + (size_t)dirEntryCount * 32;
  if (dirEnd > data_.size()) return false;
  for (int32_t i = 0; i < dirEntryCount; i++) {
    const uint8_t* e = p + dirOffset + i * 32;
    int32_t filePos = (int32_t)((uint32_t)e[0] | ((uint32_t)e[1] << 8) |
                                ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24));
    uint8_t type = e[12];
    std::string name;
    for (int k = 0; k < 16 && e[16 + k]; k++) name.push_back((char)e[16 + k]);
    // miptex types: 0x43 in WAD3 (Half-Life; 0x42 is qpic there), 0x44 in
    // WAD2 (Quake). Both share the miptex data layout we decode.
    if (type != 0x43 && type != 0x44) continue;
    std::string lower;
    for (char c : name)
      lower.push_back(c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c);
    index_[lower] = {(uint32_t)filePos, 0u};
  }
  return true;
}

bool WadArchive::Find(const std::string& name, ImageRgba& out) const {
  std::string lower;
  for (char c : name)
    lower.push_back(c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c);
  auto it = index_.find(lower);
  if (it == index_.end()) return false;
  return MipTexToRgba(data_.data(), data_.size(), it->second.offset, out);
}

} // namespace xs
