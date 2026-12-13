// xsource: ZIP reader (stored entries only), see zip.hpp. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/zip.hpp"

#include "xsource/compression.hpp"
#include "xsource/io.hpp"
#include "xsource/vpk.hpp"

namespace xs::zip {

namespace {
constexpr uint32_t kEocdSig = 0x06054b50u;
constexpr uint32_t kCentralSig = 0x02014b50u;
constexpr uint32_t kLocalSig = 0x04034b50u;
constexpr size_t kEocdMinSize = 22;
constexpr size_t kEocdMaxSearch = 22 + 65535;  // maximum comment length
}  // namespace

bool Archive::Open(std::vector<uint8_t> data, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err) *err = msg;
    return false;
  };
  data_ = std::move(data);
  entries_.clear();
  const size_t n = data_.size();
  if (n < kEocdMinSize) return fail("zip too small");

  // end-of-central-directory record: scan backwards over a possible comment
  size_t eocd = n;
  const size_t lowest = n > kEocdMaxSearch ? n - kEocdMaxSearch : 0;
  for (size_t p = n - kEocdMinSize + 1; p-- > lowest;) {
    if (io::u32at(data_.data() + p) == kEocdSig) {
      eocd = p;
      break;
    }
  }
  if (eocd == n) return fail("zip end-of-central-directory not found");

  const uint16_t total = io::u16at(data_.data() + eocd + 10);
  const uint32_t cdSize = io::u32at(data_.data() + eocd + 12);
  const uint32_t cdOffset = io::u32at(data_.data() + eocd + 16);
  if ((uint64_t)cdOffset + cdSize > n) return fail("zip central directory out of range");

  size_t p = cdOffset;
  for (uint16_t i = 0; i < total; i++) {
    if (p + 46 > n || io::u32at(data_.data() + p) != kCentralSig)
      return fail("bad zip central directory entry");
    const uint8_t* h = data_.data() + p;
    Entry e;
    e.method = io::u16at(h + 10);
    e.compSize = io::u32at(h + 20);
    e.uncompSize = io::u32at(h + 24);
    const uint16_t nameLen = io::u16at(h + 28);
    const uint16_t extraLen = io::u16at(h + 30);
    const uint16_t commentLen = io::u16at(h + 32);
    e.localOffset = io::u32at(h + 42);
    if (p + 46 + nameLen > n) return fail("zip name out of range");
    std::string name(reinterpret_cast<const char*>(h + 46), nameLen);
    entries_[vpk::NormalizePath(name)] = e;
    p += 46 + (size_t)nameLen + extraLen + commentLen;
  }
  return true;
}

bool Archive::Contains(const std::string& path) const {
  return entries_.count(vpk::NormalizePath(path)) != 0;
}

std::vector<std::string> Archive::List() const {
  std::vector<std::string> names;
  names.reserve(entries_.size());
  for (const auto& kv : entries_) names.push_back(kv.first);
  return names;
}

bool Archive::Read(const std::string& path, std::vector<uint8_t>& out,
                   std::string* err) const {
  auto fail = [&](const char* msg) {
    if (err) *err = msg;
    return false;
  };
  auto it = entries_.find(vpk::NormalizePath(path));
  if (it == entries_.end()) return fail("no such entry in embedded zip");
  const Entry& e = it->second;
  if (e.method != 0 && e.method != 8 && e.method != 14)
    return fail("zip entry uses an unsupported compression method");

  const size_t n = data_.size();
  if ((size_t)e.localOffset + 30 > n) return fail("zip local header out of range");
  const uint8_t* l = data_.data() + e.localOffset;
  if (io::u32at(l) != kLocalSig) return fail("bad zip local header");
  const size_t start = (size_t)e.localOffset + 30 + io::u16at(l + 26) + io::u16at(l + 28);
  if (start + e.compSize > n) return fail("zip entry data out of range");
  const uint8_t* src = data_.data() + start;
  if (e.method == 0) {
    out.assign(data_.begin() + (std::ptrdiff_t)start,
               data_.begin() + (std::ptrdiff_t)(start + e.compSize));
    return true;
  }
  if (e.uncompSize == 0) return fail("compressed zip entry has no uncompressed size");
  if (e.method == 8)
    return compress::InflateRaw(src, e.compSize, e.uncompSize, out, err);
  return compress::LzmaZip(src, e.compSize, e.uncompSize, out, err);
}

}  // namespace xs::zip
