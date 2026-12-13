// xsource: the two compressed streams Source content uses: the LZMA wrapper of
// compressed BSP lumps / ZIP entries and raw DEFLATE of a ZIP PAKFILE.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xs::compress {

// Source's BSP/LZMA wrapper:
//   'LZMA', u32 actualSize, u32 compressedSize, 5 properties, raw LZMA data
// (the same layout as CLZMA in the engine; the properties are the standard
// LZMA 5-byte lc/lp/pb + dictionary size tuple).
bool LzmaSource(const uint8_t* src, size_t size, std::vector<uint8_t>& out,
                std::string* err = nullptr);

// A raw LZMA stream with the five properties in front (the ZIP LZMA payload and
// the BSP wrapper share this part).
bool LzmaRaw(const uint8_t* src, size_t size, const uint8_t props[5], size_t expected,
             std::vector<uint8_t>& out, std::string* err = nullptr);

// The ZIP LZMA payload: u16 version, u16 propsSize, props, raw LZMA data.
bool LzmaZip(const uint8_t* src, size_t size, size_t expected, std::vector<uint8_t>& out,
             std::string* err = nullptr);

// Raw DEFLATE (no zlib header), as stored by ZIP method 8.
bool InflateRaw(const uint8_t* src, size_t size, size_t expected, std::vector<uint8_t>& out,
                std::string* err = nullptr);

}  // namespace xs::compress
