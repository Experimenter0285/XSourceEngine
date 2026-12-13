// Source .sav container tests: JSAV/VALV headers, positional token table,
// ETABLE field blocks and typed field records. Synthetic saves are serialized
// and parsed back; a real HL2 save is parsed when one is present.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "source_sav.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                          \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);   \
      g_fail++;                                                   \
    }                                                             \
  } while (0)

using xs::demo::sav::FieldBlock;
using xs::demo::sav::GameHeader;
using xs::demo::sav::SourceEntity;
using xs::demo::sav::SourceSaveGame;
using xs::demo::sav::TokenTable;

SourceSaveGame MakeSave() {
  SourceSaveGame s;
  s.header.mapName = "testroom_v20";
  s.header.comment = "synthetic round trip";
  s.header.originMapName = "testroom_v20";
  s.header.landmark = "start";
  s.header.mapCount = 1;
  s.header.skillLevel = 2;
  s.header.buildNumber = 70;
  s.header.time = 12.5f;
  s.globals.SetInt("skillLevel", 2);
  s.globals.SetFloat("time", 12.5f);
  s.globals.SetString("globalstate", "on");

  SourceEntity world;
  world.table.id = 0;
  world.table.edictindex = 0;
  world.table.classname = "worldspawn";
  world.table.flags = 0;
  world.data.SetVector("origin", xs::Vec3(0, 0, 0));
  world.data.SetInt("spawnflags", 1);
  s.entities.push_back(world);

  SourceEntity prop;
  prop.table.id = 7;
  prop.table.edictindex = 7;
  prop.table.saveentityindex = 7;
  prop.table.classname = "prop_physics";
  prop.table.globalname = "crate_01";
  prop.table.modelname = "models/props_junk/wood_crate001a.mdl";
  prop.table.flags = 0x20000000;
  prop.table.landmark = xs::Vec3(1, 2, 3);
  prop.data.SetVector("origin", xs::Vec3(-29.f, 11.f, 110.f));
  prop.data.SetFloat("health", 57.5f);
  prop.data.SetString("targetname", "crate");
  prop.data.SetBool("solid", true);
  prop.data.SetInt("spawnflags", 4);
  prop.data.AddRaw("xsource_blob", {0xDE, 0xAD, 0xBE, 0xEF});
  s.entities.push_back(prop);
  return s;
}

void TestTokenTable() {
  TokenTable t;
  CHECK(t.Add("mapName") == 0, "first token index");
  CHECK(t.Add("classname") == 1, "second token index");
  CHECK(t.Add("mapName") == 0, "Add deduplicates");
  CHECK(t.Append("mapName") == 2, "Append keeps positional slot");
  CHECK(t.Size() == 3, "positional size");
  CHECK(t.Get(2) == "mapName" && t.Get(1) == "classname", "positional lookup");
}

void TestSyntheticRoundTrip() {
  const SourceSaveGame in = MakeSave();
  std::vector<uint8_t> bytes;
  std::string err;
  CHECK(xs::demo::sav::WriteSaveGame(in, bytes, &err), "serialize synthetic save");
  if (!err.empty()) std::printf("serialize error: %s\n", err.c_str());
  CHECK(bytes.size() > 64, "save has data");
  CHECK(bytes.size() >= 4 && std::memcmp(bytes.data(), "JSAV", 4) == 0, "JSAV magic");
  CHECK(xs::demo::sav::ReadLE32(bytes.data() + 4) == 0x73, "save version 0x73");
  CHECK(bytes.size() > 20 && std::memcmp(bytes.data() + 20, "VALV", 4) != 0,
        "outer token table precedes VALV payload");

  SourceSaveGame out;
  CHECK(xs::demo::sav::ParseSaveGame(bytes, out, &err), "parse synthetic save");
  if (!err.empty()) std::printf("parse error: %s\n", err.c_str());
  CHECK(out.header.mapName == "testroom_v20", "map round-trip");
  CHECK(out.header.comment == "synthetic round trip", "comment round-trip");
  CHECK(out.header.landmark == "start", "landmark round-trip");
  CHECK(out.header.skillLevel == 2 && out.globals.Int("skillLevel") == 2, "int field round-trip");
  CHECK(std::fabs(out.header.time - 12.5f) < 0.001f, "float header round-trip");
  CHECK(out.globals.String("globalstate") == "on", "string global round-trip");
  CHECK(out.tableEntries == 2, "two ETABLE entries");
  CHECK(out.entities.size() == 2, "two non-empty entities");
  if (out.entities.size() == 2) {
    CHECK(out.entities[0].table.classname == "worldspawn", "worldspawn classname");
    CHECK(out.entities[1].table.classname == "prop_physics", "prop classname");
    CHECK(out.entities[1].table.id == 7 && out.entities[1].table.edictindex == 7, "ETABLE ids");
    CHECK((out.entities[1].table.landmark - xs::Vec3(1, 2, 3)).Length() < 0.001f,
          "ETABLE landmark vector");
    CHECK(out.entities[1].data.String("targetname") == "crate", "entity string field");
    CHECK(std::fabs(out.entities[1].data.Float("health") - 57.5f) < 0.001f,
          "entity float field");
    CHECK(out.entities[1].data.Bool("solid"), "entity bool field");
    CHECK(out.entities[1].data.Int("spawnflags") == 4, "entity int field");
    const xs::Vec3 origin = out.entities[1].data.Vector("origin");
    CHECK(std::fabs(origin.x + 29.f) < 0.001f && std::fabs(origin.z - 110.f) < 0.001f,
          "entity vector field");
    const auto* blob = out.entities[1].data.Find("xsource_blob");
    CHECK(blob && blob->data.size() == 4 && blob->data[0] == 0xDE, "unknown raw field");
  }
  CHECK(out.fromSourceFile, "VALV payload marked");
}

void TestMalformed() {
  const SourceSaveGame in = MakeSave();
  std::vector<uint8_t> good;
  CHECK(xs::demo::sav::WriteSaveGame(in, good), "build good save");
  SourceSaveGame out;
  CHECK(!xs::demo::sav::ParseSaveGame({}, out), "empty save rejected");
  CHECK(!xs::demo::sav::ParseSaveGame(std::vector<uint8_t>(10, 0), out), "short save rejected");

  std::vector<uint8_t> bad = good;
  bad[0] = 'X';
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "bad JSAV magic rejected");

  bad = good;
  bad[4] = 0x72;
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "old version rejected");

  bad = good;
  bad.resize(12);
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "truncated header rejected");

  bad = good;
  // outer tokenCount is at offset 12
  bad[12] = 0xFF;
  bad[13] = 0xFF;
  bad[14] = 0xFF;
  bad[15] = 0x7F;
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "impossible token count rejected");

  bad = good;
  // outer data size is at offset 8
  bad[8] = 0xFF;
  bad[9] = 0xFF;
  bad[10] = 0xFF;
  bad[11] = 0x7F;
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "impossible data size rejected");

  bad = good;
  for (size_t i = 0; i + 4 <= bad.size(); i++)
    if (std::memcmp(bad.data() + i, "VALV", 4) == 0) {
      bad[i] = 'X';
      break;
    }
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "bad VALV magic rejected");

  bad = good;
  bad.resize(bad.size() - 10);
  CHECK(!xs::demo::sav::ParseSaveGame(bad, out), "truncated payload rejected");
}

void TestRealSaveIfPresent() {
  const char* paths[] = {"ep2/save/autosave.sav", "../ep2/save/autosave.sav",
                         "build-waf/ep2/save/autosave.sav"};
  std::ifstream f;
  for (const char* p : paths) {
    f.open(p, std::ios::binary);
    if (f) break;
  }
  if (!f) {
    std::printf("real .sav sample not present; skipping\n");
    return;
  }
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  SourceSaveGame save;
  std::string err;
  CHECK(xs::demo::sav::ParseSaveGame(bytes, save, &err), "real HL2 .sav parses");
  if (!err.empty()) std::printf("real save error: %s\n", err.c_str());
  CHECK(!save.header.mapName.empty(), "real save map name");
  CHECK(save.tableEntries >= 500, "real save ETABLE entries");
  CHECK(!save.entities.empty(), "real save has named entities");
  bool world = false, prop = false;
  for (const SourceEntity& e : save.entities) {
    if (e.table.classname == "worldspawn") world = true;
    if (e.table.classname == "prop_physics") prop = true;
  }
  CHECK(world, "real save worldspawn");
  CHECK(prop, "real save prop_physics");
  std::printf("real .sav: map=%s tableEntries=%zu named=%zu\n", save.header.mapName.c_str(),
              save.tableEntries, save.entities.size());
}

}  // namespace

int main() {
  TestTokenTable();
  TestSyntheticRoundTrip();
  TestMalformed();
  TestRealSaveIfPresent();
  if (g_fail == 0) std::printf("source sav tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
