// xsource: embedded ZIP reader tests (P4 stage 5). Synthetic archives built in
// memory; the real-map check runs only when XS_HL2_DIR is set.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "xsource/xworld.hpp"
#include "xsource/zip.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

using Bytes = std::vector<uint8_t>;

void P16(Bytes& b, uint16_t v) {
  b.push_back((uint8_t)v);
  b.push_back((uint8_t)(v >> 8));
}
void P32(Bytes& b, uint32_t v) {
  for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i)));
}

struct Item {
  std::string name;
  uint16_t method;
  std::string data;        // stored/compressed bytes
  uint32_t uncompressed;   // size in the ZIP headers
};

// one local header + data per item, then the central directory and EOCD
Bytes BuildZip(const std::vector<Item>& items) {
  Bytes out;
  std::vector<uint32_t> offsets;
  for (const Item& it : items) {
    offsets.push_back((uint32_t)out.size());
    P32(out, 0x04034b50u);
    P16(out, 20);  // version needed
    P16(out, 0);   // flags
    P16(out, it.method);
    P16(out, 0);
    P16(out, 0);
    P32(out, 0);  // crc (not checked by the reader)
    P32(out, (uint32_t)it.data.size());
    P32(out, it.uncompressed);
    P16(out, (uint16_t)it.name.size());
    P16(out, 0);
    out.insert(out.end(), it.name.begin(), it.name.end());
    out.insert(out.end(), it.data.begin(), it.data.end());
  }
  const uint32_t cdStart = (uint32_t)out.size();
  for (size_t i = 0; i < items.size(); i++) {
    const Item& it = items[i];
    P32(out, 0x02014b50u);
    P16(out, 20);
    P16(out, 20);
    P16(out, 0);
    P16(out, it.method);
    P16(out, 0);
    P16(out, 0);
    P32(out, 0);
    P32(out, (uint32_t)it.data.size());
    P32(out, it.uncompressed);
    P16(out, (uint16_t)it.name.size());
    P16(out, 0);  // extra
    P16(out, 0);  // comment
    P16(out, 0);  // disk
    P16(out, 0);  // internal attributes
    P32(out, 0);  // external attributes
    P32(out, offsets[i]);
    out.insert(out.end(), it.name.begin(), it.name.end());
  }
  const uint32_t cdSize = (uint32_t)out.size() - cdStart;
  P32(out, 0x06054b50u);
  P16(out, 0);
  P16(out, 0);
  P16(out, (uint16_t)items.size());
  P16(out, (uint16_t)items.size());
  P32(out, cdSize);
  P32(out, cdStart);
  P16(out, 0);
  return out;
}

}  // namespace

int main() {
  // stored entries, mixed case in the directory, plus one deflated entry
  const Bytes zipBytes = BuildZip({
      {"Maps/D1/Brick/Wall.vmt", 0, "hello vmt", 9},
      {"maps/d1/stored.bin", 0, "xyz", 3},
      // raw DEFLATE of "abc": 0x4b 0x4c 0x4a 0x06 0x00 (no zlib header)
      {"packed.bin", 8, std::string("\x4b\x4c\x4a\x06\x00", 5), 3},
      // ZIP LZMA (method 14): u16 version, u16 props size, 5 properties, raw stream
      {"lzma.bin", 14,
       std::string("\x09\x04\x05\x00\x5d\x00\x00\x80\x00\x00\x36\x1e\x89\xdd\x7d"
                   "\x49\x96\x87\x74\x4b\x4e\x43\xff\xff\x78\x58\x00\x00", 28),
       8},
  });

  xs::zip::Archive z;
  std::string err;
  CHECK(z.Open(zipBytes, &err), "synthetic zip opens");
  CHECK(z.Count() == 4, "four central directory entries");
  CHECK(z.Contains("materials/MAPS/d1/brick/wall.VMT") == false, "unrelated path absent");
  CHECK(z.Contains("maps/d1/brick/wall.vmt") && z.Contains("MAPS/D1/BRICK/WALL.VMT"),
        "lookup is case-insensitive");

  Bytes out;
  CHECK(z.Read("maps/d1/brick/wall.vmt", out, &err), "read stored entry");
  CHECK(std::string(out.begin(), out.end()) == "hello vmt", "stored entry bytes");
  CHECK(z.Read("maps/d1/stored.bin", out, &err) && out.size() == 3, "second stored entry");
  CHECK(z.Read("packed.bin", out, &err), "deflated entry is decoded");
  CHECK(std::string(out.begin(), out.end()) == "abc", "deflate entry bytes");
  CHECK(z.Read("lzma.bin", out, &err), "LZMA zip entry is decoded");
  CHECK(std::string(out.begin(), out.end()) == "lzma zip", "LZMA zip entry bytes");
  CHECK(!z.Read("nope.vmt", out, &err), "missing entry reported");

  // rejects: no end-of-central-directory record, truncated record
  xs::zip::Archive bad;
  Bytes junk(100, 0xAB);
  CHECK(!bad.Open(junk, &err), "garbage rejected");
  Bytes cut = zipBytes;
  cut.resize(cut.size() - 10);
  CHECK(!bad.Open(cut, &err), "truncated central directory rejected");

  // optional: the map-local PAKFILE of a real Half-Life 2 map
  if (const char* hl2 = std::getenv("XS_HL2_DIR")) {
    std::vector<uint8_t> bsp;
    const std::string mapPath = std::string(hl2) + "/maps/d1_town_01.bsp";
    std::FILE* f = std::fopen(mapPath.c_str(), "rb");
    if (!f) {
      std::printf("FAIL cannot open %s\n", mapPath.c_str());
      g_fail++;
    } else {
      std::fseek(f, 0, SEEK_END);
      long n = std::ftell(f);
      std::fseek(f, 0, SEEK_SET);
      bsp.resize((size_t)n);
      std::fread(bsp.data(), 1, bsp.size(), f);
      std::fclose(f);
      std::vector<uint8_t> pak;
      CHECK(xs::ExtractSourcePakLump(bsp, pak), "map has a PAKFILE lump");
      xs::zip::Archive mapZip;
      CHECK(mapZip.Open(pak, &err), "embedded PAKFILE opens");
      CHECK(mapZip.Count() > 500, "d1_town_01 embeds hundreds of materials");
      int read = 0;
      for (const std::string& name : mapZip.List()) {
        std::vector<uint8_t> entry;
        if (mapZip.Read(name, entry, &err)) read++;
        else std::printf("FAIL read PAKFILE entry %s: %s\n", name.c_str(), err.c_str());
      }
      CHECK(read == (int)mapZip.Count(), "every real PAKFILE entry decodes");
      std::printf("d1_town_01 PAKFILE: %zu entries, %d read\n", mapZip.Count(), read);
    }
  } else {
    std::printf("note: real PAKFILE check skipped (set XS_HL2_DIR)\n");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
