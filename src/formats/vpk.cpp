// xsource: VPK reader (see vpk.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/vpk.hpp"

#include <cstdio>
#include <fstream>

#include "xsource/io.hpp"

namespace xs::vpk {

namespace {
constexpr uint32_t kSignature = 0x55AA1234u;
constexpr uint16_t kInDirFile = 0x7FFF;  // archive index: data lives in the dir file
constexpr uint16_t kEntryTerminator = 0xFFFF;
constexpr size_t kEntryFixedBytes = 18;  // crc4 preload2 archive2 offset4 length4 term2

bool ReadAll(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) return false;
  std::streamsize n = f.tellg();
  if (n < 0) return false;
  out.resize((size_t)n);
  f.seekg(0);
  return (bool)f.read(reinterpret_cast<char*>(out.data()), n);
}

void SetErr(std::string* err, const char* msg) {
  if (err) *err = msg;
}
}  // namespace

std::string NormalizePath(const std::string& path) {
  std::string s = path;
  for (char& c : s) {
    if (c == '\\') c = '/';
    else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
  }
  return s;
}

std::string Archive::ArchivePath(uint16_t index) const {
  // "hl2_misc_dir.vpk" -> "hl2_misc_000.vpk"
  const std::string suffix = "_dir.vpk";
  std::string stem = dirPath_;
  if (stem.size() >= suffix.size() &&
      stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0)
    stem.resize(stem.size() - suffix.size());
  char buf[16];
  std::snprintf(buf, sizeof buf, "_%03u.vpk", (unsigned)index);
  return stem + buf;
}

bool Archive::Open(const std::string& dirPath, std::string* err) {
  entries_.clear();
  dirPath_ = dirPath;
  std::vector<uint8_t> data;
  if (!ReadAll(dirPath, data)) {
    SetErr(err, "cannot read VPK directory file");
    return false;
  }
  if (data.size() < 12 || io::u32at(data.data()) != kSignature) {
    SetErr(err, "missing VPK signature");
    return false;
  }
  const uint32_t version = io::u32at(data.data() + 4);
  if (version == 1) headerSize_ = 12;
  else if (version == 2) headerSize_ = 28;  // adds four section sizes
  else {
    SetErr(err, "unsupported VPK version");
    return false;
  }
  treeSize_ = io::u32at(data.data() + 8);
  if (data.size() < (size_t)headerSize_ + treeSize_) {
    SetErr(err, "VPK directory truncated");
    return false;
  }

  const uint8_t* const base = data.data() + headerSize_;
  const uint8_t* const end = base + treeSize_;

  // zero-terminated string; false if the tree ends mid-string
  auto readStr = [](const uint8_t*& p, const uint8_t* e, std::string& s) {
    s.clear();
    while (p < e && *p) s.push_back((char)*p++);
    if (p >= e) return false;
    p++;  // skip the terminator
    return true;
  };
  // names in a correct tree are printable path fragments (UTF-8 is allowed);
  // binary bytes are the signature of a parser trying the wrong tree layout
  auto printable = [](const std::string& s) {
    for (unsigned char c : s)
      if (c < 0x20 || c == 0x7f) return false;
    return true;
  };
  auto validExt = [&](const std::string& s) {
    return printable(s) && s.find('/') == std::string::npos &&
           s.find('\\') == std::string::npos;
  };
  auto validName = [&](const std::string& s) {
    return printable(s) && s.find('/') == std::string::npos &&
           s.find('\\') == std::string::npos;
  };
  auto add = [&](std::map<std::string, Entry>& out, const std::string& dir,
                 const std::string& name, const std::string& ext, Entry e) {
    std::string full = (dir == " " ? name : dir + "/" + name);
    if (ext != " ") full += "." + ext;
    out[NormalizePath(full)] = std::move(e);
  };

  // ---- classic Valve tree: extension / directory / file name ----
  auto parseClassic = [&](std::map<std::string, Entry>& out) {
    const uint8_t* p = base;
    while (true) {
      std::string ext;
      if (!readStr(p, end, ext)) return false;
      if (ext.empty()) break;
      if (!validExt(ext)) return false;
      while (true) {
        std::string dir;
        if (!readStr(p, end, dir)) return false;
        if (dir.empty()) break;
        if (!printable(dir)) return false;
        while (true) {
          std::string name;
          if (!readStr(p, end, name)) return false;
          if (name.empty()) break;
          if (!validName(name)) return false;
          if ((size_t)(end - p) < kEntryFixedBytes) return false;
          Entry e;
          e.crc = io::u32at(p);
          const uint16_t preloadBytes = io::u16at(p + 4);
          e.archive = io::u16at(p + 6);
          e.offset = io::u32at(p + 8);
          e.length = io::u32at(p + 12);
          if (io::u16at(p + 16) != kEntryTerminator) return false;
          p += kEntryFixedBytes;
          if ((size_t)(end - p) < preloadBytes) return false;
          e.preload.assign(p, p + preloadBytes);
          p += preloadBytes;
          add(out, dir, name, ext, std::move(e));
        }
      }
    }
    return p == end;
  };

  // ---- new Source packed store v2, used by Garry's Mod and nillerusr ----
  // extension: <ext>; then per directory: <dir>; then per file: <name>,
  // u32 crc, u16 metadata size, (u16 part file, u32 offset, u32 size)*,
  // u16 0xFFFF, metadata bytes. A file may have several archive parts.
  auto parsePackedStore = [&](std::map<std::string, Entry>& out) {
    const uint8_t* p = base;
    while (true) {
      std::string ext;
      if (!readStr(p, end, ext)) return false;
      if (ext.empty()) break;
      if (!validExt(ext)) return false;
      while (true) {
        std::string dir;
        if (!readStr(p, end, dir)) return false;
        if (dir.empty()) break;
        if (!printable(dir)) return false;
        while (true) {
          std::string name;
          if (!readStr(p, end, name)) return false;
          if (name.empty()) break;
          if (!validName(name)) return false;
          if ((size_t)(end - p) < 6) return false;
          Entry e;
          e.crc = io::u32at(p);
          const uint16_t metaBytes = io::u16at(p + 4);
          p += 6;
          int guard = 0;
          while (true) {
            if ((size_t)(end - p) < 2 || ++guard > 4096) return false;
            const uint16_t file = io::u16at(p);
            p += 2;
            if (file == kEntryTerminator) break;
            if ((size_t)(end - p) < 8) return false;
            const uint32_t offset = io::u32at(p);
            const uint32_t length = io::u32at(p + 4);
            p += 8;
            e.parts.push_back(Part{file, offset, length});
          }
          if ((size_t)(end - p) < metaBytes) return false;
          e.preload.assign(p, p + metaBytes);
          p += metaBytes;
          if (e.parts.size() == 1) {
            e.archive = e.parts[0].archive;
            e.offset = e.parts[0].offset;
            e.length = e.parts[0].length;
          }
          add(out, dir, name, ext, std::move(e));
        }
      }
    }
    return p == end;
  };

  // Version 1 is always the classic tree. Version 2 is used both by Valve
  // (classic tree) and by the newer packed-store builds (Garry's Mod,
  // nillerusr/source-engine): try both, prefer the one that parses to the end.
  std::map<std::string, Entry> classic, packed;
  const bool classicOk = parseClassic(classic);
  const bool packedOk = parsePackedStore(packed);
  if (!classicOk && !packedOk) {
    SetErr(err, version == 1 ? "VPK tree truncated" : "VPK tree is neither classic nor packed-store");
    return false;
  }
  if (classicOk && (!packedOk || classic.size() >= packed.size()))
    entries_ = std::move(classic);
  else
    entries_ = std::move(packed);
  if (entries_.empty()) {
    SetErr(err, "VPK tree has no files");
    return false;
  }
  return true;
}

bool Archive::Contains(const std::string& path) const {
  return entries_.count(NormalizePath(path)) != 0;
}

bool Archive::Read(const std::string& path, std::vector<uint8_t>& out,
                   std::string* err) const {
  auto it = entries_.find(NormalizePath(path));
  if (it == entries_.end()) {
    SetErr(err, "no such file in VPK");
    return false;
  }
  const Entry& e = it->second;
  out = e.preload;
  if (e.parts.empty() && e.length == 0) return true;

  // one read helper per archive file; parts are appended in their stored order
  auto readParts = [&](const Entry& ent) -> bool {
    auto readAt = [&](uint16_t archive, uint32_t offset, uint32_t length) -> bool {
      if (!length) return true;
      std::string file = dirPath_;
      uint64_t base = (uint64_t)headerSize_ + treeSize_;
      if (archive != kInDirFile) {
        file = ArchivePath(archive);
        base = 0;
      }
      std::ifstream f(file, std::ios::binary);
      if (!f) {
        SetErr(err, "cannot open VPK data archive");
        return false;
      }
      f.seekg((std::streamoff)(base + offset));
      const size_t old = out.size();
      out.resize(old + length);
      f.read(reinterpret_cast<char*>(out.data() + old), (std::streamsize)length);
      if ((uint32_t)f.gcount() != length) {
        out.resize(old);
        SetErr(err, "VPK data archive truncated");
        return false;
      }
      return true;
    };
    if (!ent.parts.empty()) {
      for (const Part& part : ent.parts)
        if (!readAt(part.archive, part.offset, part.length)) return false;
      return true;
    }
    return readAt(ent.archive, ent.offset, ent.length);
  };
  return readParts(e);
}

std::vector<std::string> Archive::List() const {
  std::vector<std::string> names;
  names.reserve(entries_.size());
  for (const auto& kv : entries_) names.push_back(kv.first);
  return names;
}

}  // namespace xs::vpk
