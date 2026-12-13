// xsource: byte cursor + little-endian readers (endianness-safe)
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace xs::io {

// portable little-endian readers (no host-endianness assumptions)
inline uint16_t u16at(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
inline uint32_t u32at(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline int16_t s16at(const uint8_t* p) { return (int16_t)u16at(p); }
inline int32_t s32at(const uint8_t* p) { return (int32_t)u32at(p); }
inline float f32at(const uint8_t* p) {
  uint32_t u = u32at(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

struct Cursor {
  const uint8_t* base = nullptr;
  size_t size = 0;
  size_t off = 0;
  explicit Cursor(const std::vector<uint8_t>& data) : base(data.data()), size(data.size()) {}

  bool seek(size_t pos) {
    if (pos > size) return false;
    off = pos;
    return true;
  }
  bool skip(size_t n) { return off + n <= size ? (off += n, true) : false; }
  // pointer to n bytes at current offset, advancing
  const uint8_t* take(size_t n) {
    if (off + n > size || off + n < off) return nullptr;
    const uint8_t* r = base + off;
    off += n;
    return r;
  }
  const uint8_t* at(size_t pos, size_t n) const {
    if (pos + n > size) return nullptr;
    return base + pos;
  }
  size_t left() const { return size - off; }
};

} // namespace xs::io
