// xsource: LZMA/DEFLATE readers for Source BSP lumps and BSP PAKFILE entries.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/compression.hpp"

#include <cstdlib>
#include <cstring>

#include "LzmaDec.h"
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES  // keep namespace xs::compress from the zlib alias
#include "miniz.h"
#include "xsource/io.hpp"

namespace xs::compress {
namespace {

void* SzAlloc(void*, size_t size) { return std::malloc(size); }
void SzFree(void*, void* address) { std::free(address); }
ISzAlloc gAlloc = {SzAlloc, SzFree};

bool Fail(std::string* err, const char* msg) {
  if (err) *err = msg;
  return false;
}

}  // namespace

bool LzmaRaw(const uint8_t* src, size_t size, const uint8_t props[5], size_t expected,
             std::vector<uint8_t>& out, std::string* err) {
  if (!src || !props || expected == 0) return Fail(err, "empty LZMA stream");
  out.resize(expected);
  CLzmaDec state;
  LzmaDec_Construct(&state);
  if (LzmaDec_Allocate(&state, props, 5, &gAlloc) != SZ_OK)
    return Fail(err, "LZMA properties rejected");
  LzmaDec_Init(&state);
  SizeT destLen = expected;
  SizeT srcLen = size;
  ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
  const SRes res = LzmaDec_DecodeToBuf(&state, out.data(), &destLen, src, &srcLen,
                                       LZMA_FINISH_END, &status);
  LzmaDec_Free(&state, &gAlloc);
  if (res != SZ_OK || destLen != expected) {
    out.clear();
    return Fail(err, "LZMA decode failed or the output size differs");
  }
  return true;
}

bool LzmaSource(const uint8_t* src, size_t size, std::vector<uint8_t>& out,
                std::string* err) {
  constexpr size_t kHeader = 17;  // id4 + actual4 + compressed4 + properties5
  if (!src || size < kHeader || std::memcmp(src, "LZMA", 4) != 0)
    return Fail(err, "not a Source LZMA stream");
  const uint32_t actual = io::u32at(src + 4);
  const uint32_t compressed = io::u32at(src + 8);
  if (compressed == 0 || (uint64_t)kHeader + compressed > size)
    return Fail(err, "LZMA stream size out of range");
  return LzmaRaw(src + kHeader, compressed, src + 12, actual, out, err);
}

bool LzmaZip(const uint8_t* src, size_t size, size_t expected, std::vector<uint8_t>& out,
             std::string* err) {
  if (!src || size < 9) return Fail(err, "ZIP LZMA payload too short");
  const uint16_t version = io::u16at(src);
  const uint16_t propsSize = io::u16at(src + 2);
  (void)version;
  if (propsSize != 5 || 4u + propsSize > size)
    return Fail(err, "ZIP LZMA properties are not 5 bytes");
  const size_t start = 4u + propsSize;
  return LzmaRaw(src + start, size - start, src + 4, expected, out, err);
}

bool InflateRaw(const uint8_t* src, size_t size, size_t expected, std::vector<uint8_t>& out,
                std::string* err) {
  if (!src || size == 0 || expected == 0) return Fail(err, "empty DEFLATE stream");
  out.resize(expected);
  const size_t produced = tinfl_decompress_mem_to_mem(out.data(), out.size(), src, size, 0);
  if (produced != expected) {
    out.clear();
    return Fail(err, "DEFLATE decode failed or the output size differs");
  }
  return true;
}

}  // namespace xs::compress
