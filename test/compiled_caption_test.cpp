// Compiled closecaption .dat tests: header/version, the CRC-32 token
// dictionary, fixed UTF-16LE blocks, malformed/truncated files and the
// text/compiled unified lookup.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "subtitles.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

constexpr uint32_t kMagic = 0x44434356u;  // VCCD
constexpr uint32_t kBlock = 256;

void Put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
  b[off] = (uint8_t)v;
  b[off + 1] = (uint8_t)(v >> 8);
  b[off + 2] = (uint8_t)(v >> 16);
  b[off + 3] = (uint8_t)(v >> 24);
}
void Put16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
  b[off] = (uint8_t)v;
  b[off + 1] = (uint8_t)(v >> 8);
}

struct Entry {
  std::string token;
  std::u16string text;
};

std::vector<uint8_t> BuildDat(const std::vector<Entry>& entries, uint32_t version = 1,
                              uint32_t magic = kMagic, uint32_t blockSize = kBlock,
                              uint32_t dataOffset = 512) {
  std::vector<uint8_t> data;
  struct Dir {
    uint32_t hash = 0;
    uint32_t block = 0;
    uint16_t off = 0, len = 0;
  };
  std::vector<Dir> dir;
  for (const Entry& e : entries) {
    Dir d;
    d.hash = xs::demo::CompiledCaptionTable::TokenHash(e.token);
    d.block = 0;
    d.off = (uint16_t)data.size();
    d.len = (uint16_t)((e.text.size() + 1) * 2);
    for (char16_t c : e.text) {
      data.push_back((uint8_t)((uint16_t)c & 0xFF));
      data.push_back((uint8_t)((uint16_t)c >> 8));
    }
    data.push_back(0);
    data.push_back(0);
    dir.push_back(d);
  }
  std::vector<uint8_t> b(dataOffset + blockSize, 0);
  Put32(b, 0, magic);
  Put32(b, 4, version);
  Put32(b, 8, 1);  // one block
  Put32(b, 12, blockSize);
  Put32(b, 16, (uint32_t)dir.size());
  Put32(b, 20, dataOffset);
  for (size_t i = 0; i < dir.size(); i++) {
    const size_t off = 24 + i * 12;
    Put32(b, off, dir[i].hash);
    Put32(b, off + 4, dir[i].block);
    Put16(b, off + 8, dir[i].off);
    Put16(b, off + 10, dir[i].len);
  }
  for (size_t i = 0; i < data.size(); i++) b[dataOffset + i] = data[i];
  return b;
}

void TestHashVectors() {
  // standard reflected CRC-32 of the lower-case ASCII token
  CHECK(xs::demo::CompiledCaptionTable::TokenHash("hello") == 0x3610a686u, "hello CRC");
  CHECK(xs::demo::CompiledCaptionTable::TokenHash("NPC_Combine.Death") == 0x51d55717u,
        "NPC_Combine.Death CRC (lower-case token)");
  CHECK(xs::demo::CompiledCaptionTable::TokenHash("NPC_COMBINE.DEATH") ==
            xs::demo::CompiledCaptionTable::TokenHash("npc_combine.death"),
        "token hashing is case-insensitive");
}

void TestValidCompiled() {
  // the directory order is deliberately not hash order, as the compiler writes
  // it in localization-string order; the loader sorts it for lookup
  const std::vector<Entry> entries = {
      {"NPC_Combine.Death", u"Combined death"},
      {"hello", u"Hello <clr:255,0,0>world<cr>"},
      {"unicode", u"\u041F\u0440\u0438\u0432\u0435\u0442"},
  };
  xs::demo::CompiledCaptionTable t;
  const std::vector<uint8_t> file = BuildDat(entries);
  CHECK(t.Load(file), "valid compiled caption file loads");
  CHECK(t.Size() == 3, "three dictionary entries");
  CHECK(!t.Empty(), "table is not empty");
  CHECK(t.Has("hello"), "hello present");
  CHECK(t.Get("hello") == "Hello <clr:255,0,0>world<cr>", "UTF-16 caption decoded");
  CHECK(t.Get("HELLO") == "Hello <clr:255,0,0>world<cr>", "lookup is case-insensitive");
  CHECK(t.Get("npc_combine.death") == "Combined death", "second token");
  CHECK(t.Get("unicode") == "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", "non-ASCII UTF-16 -> UTF-8");
  CHECK(!t.Has("missing"), "unknown token absent");
  CHECK(t.Get("missing").empty(), "unknown token has no text");
}

void TestUnifiedTable() {
  xs::demo::CloseCaptionTable caps;
  const std::vector<uint8_t> file =
      BuildDat({{"hello", u"Hello"}, {"bye", u"Bye"}, {"tagged", u"<sfx><norepeat:5><clr:255,0,0>*Bang*"}});
  CHECK(caps.LoadCompiled(file), "unified table accepts a compiled file");
  CHECK(caps.Compiled(), "unified table reports the compiled source");
  CHECK(caps.Size() == 3, "compiled size");
  CHECK(caps.Get("HELLO") == "Hello", "compiled lookup through the unified table");
  CHECK(caps.Has("bye"), "compiled Has through the unified table");
  CHECK(caps.Get("tagged") == "*Bang*", "compiled HUD text strips closecaption tags");
  // loading a text table replaces the compiled dictionary
  const std::string text =
      "\"lang\"\n{\n\"Tokens\"\n{\n\"hello\" \"Text hello\"\n}\n}\n";
  CHECK(caps.Load(std::vector<uint8_t>(text.begin(), text.end())), "text table still loads");
  CHECK(!caps.Compiled(), "text load clears the compiled source");
  CHECK(caps.Get("hello") == "Text hello", "text lookup after the switch");
}

void TestMalformed() {
  const std::vector<Entry> entries = {{"hello", u"Hello"}, {"bye", u"Bye"}};
  const std::vector<uint8_t> good = BuildDat(entries);
  xs::demo::CompiledCaptionTable t;

  CHECK(!t.Load({}), "empty file rejected");
  CHECK(!t.Load(std::vector<uint8_t>(10, 0)), "short header rejected");
  {
    std::vector<uint8_t> b = good;
    Put32(b, 0, 0x12345678u);
    CHECK(!t.Load(b), "bad magic rejected");
  }
  {
    std::vector<uint8_t> b = good;
    b.resize(20);
    CHECK(!t.Load(b), "truncated header rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put32(b, 8, 0);  // numblocks
    CHECK(!t.Load(b), "zero block count rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put32(b, 12, 13);  // odd UTF-16 block size
    CHECK(!t.Load(b), "odd block size rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put32(b, 16, 1000000);  // directory larger than the file
    CHECK(!t.Load(b), "impossible directory rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put32(b, 20, 0);  // data before the directory
    CHECK(!t.Load(b), "data offset inside the header rejected");
  }
  {
    std::vector<uint8_t> b = good;
    b.pop_back();
    CHECK(!t.Load(b), "truncated final block rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put32(b, 24 + 4, 5);  // entry blockNum beyond numblocks
    CHECK(!t.Load(b), "out-of-range block number rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put16(b, 24 + 10, 4000);  // entry length beyond the block
    CHECK(!t.Load(b), "entry beyond the block rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put16(b, 24 + 10, 3);  // UTF-16 length must be even
    CHECK(!t.Load(b), "odd UTF-16 string length rejected");
  }
  {
    std::vector<uint8_t> b = good;
    Put32(b, 24 + 12, xs::demo::CompiledCaptionTable::TokenHash("hello"));
    CHECK(!t.Load(b), "duplicate token hashes rejected");
  }
}

void TestVersioning() {
  const std::vector<Entry> entries = {{"hello", u"Hello"}};
  xs::demo::CompiledCaptionTable t;
  CHECK(t.Load(BuildDat(entries, 1)), "version 1 accepted");
  CHECK(!t.Load(BuildDat(entries, 0)), "version 0 rejected");
  CHECK(!t.Load(BuildDat(entries, 2)), "version 2 rejected");
  CHECK(!t.Load(BuildDat(entries, 1, 0x44434357u)), "wrong magic with the right version rejected");
}

}  // namespace

int main() {
  TestHashVectors();
  TestValidCompiled();
  TestUnifiedTable();
  TestMalformed();
  TestVersioning();
  if (g_fail == 0) std::printf("compiled caption tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
