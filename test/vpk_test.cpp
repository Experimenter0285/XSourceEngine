// xsource: VPK reader tests (P4 stage 2). Synthetic VPK v1 and v2 archives are
// written into the working directory. Optional real-content check runs only
// when XS_HL2_DIR points at a Half-Life 2 install; no Valve data is committed.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "xsource/vpk.hpp"
#include "xsource/vtf.hpp"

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

void Append16(Bytes& b, uint16_t v) {
  b.push_back((uint8_t)v);
  b.push_back((uint8_t)(v >> 8));
}
void Append32(Bytes& b, uint32_t v) {
  for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i)));
}
void AppendStr(Bytes& b, const std::string& s) {
  b.insert(b.end(), s.begin(), s.end());
  b.push_back(0);
}
void AppendEntry(Bytes& b, uint32_t crc, uint16_t preload, uint16_t archive,
                 uint32_t offset, uint32_t length) {
  Append32(b, crc);
  Append16(b, preload);
  Append16(b, archive);
  Append32(b, offset);
  Append32(b, length);
  Append16(b, 0xFFFF);
}

bool WriteFile(const std::string& path, const Bytes& data) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f.write(reinterpret_cast<const char*>(data.data()), (std::streamsize)data.size());
  return (bool)f;
}

// Tree: materials/x/tex.vtf (preload "AB" + archive 0 bytes "0123456789")
//       root.txt (stored in the directory file itself, bytes "xyz")
Bytes BuildTree() {
  Bytes t;
  AppendStr(t, "vtf");
  AppendStr(t, "materials/x");
  AppendStr(t, "tex");
  AppendEntry(t, 0, 2, 0, 0, 10);
  t.push_back('A');
  t.push_back('B');
  AppendStr(t, "");  // end of names
  AppendStr(t, "");  // end of directories
  AppendStr(t, "txt");
  AppendStr(t, " ");  // archive root
  AppendStr(t, "root");
  AppendEntry(t, 0, 0, 0x7FFF, 0, 3);
  AppendStr(t, "");
  AppendStr(t, "");
  AppendStr(t, "");  // end of extensions
  return t;
}

bool MakeVpk(const std::string& dirName, uint32_t version) {
  Bytes tree = BuildTree();
  Bytes dir;
  Append32(dir, 0x55AA1234u);
  Append32(dir, version);
  Append32(dir, (uint32_t)tree.size());
  if (version == 2) {
    for (int i = 0; i < 4; i++) Append32(dir, 0);  // section sizes (unused here)
  }
  dir.insert(dir.end(), tree.begin(), tree.end());
  dir.push_back('x');
  dir.push_back('y');
  dir.push_back('z');  // data for root.txt lives in the directory file
  if (!WriteFile(dirName, dir)) return false;
  return WriteFile(dirName.substr(0, dirName.size() - 8) + "_000.vpk",
                   Bytes{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'});
}

// the packed-store v2 tree (Garry's Mod / nillerusr): extension, then for each
// directory every file as <name> <crc/meta/parts/metadata>. A file can span
// several archives. This is not the classic Valve grouped tree at all.
Bytes BuildPackedTree() {
  Bytes t;
  AppendStr(t, "vtf");
  AppendStr(t, "materials/x");
  AppendStr(t, "tex");
  Append32(t, 0);              // crc
  Append16(t, 2);              // metadata ("AB")
  Append16(t, 0);              // part: archive 0
  Append32(t, 0);              // offset
  Append32(t, 10);             // length
  Append16(t, 0xFFFF);         // end of parts
  t.push_back('A');
  t.push_back('B');
  AppendStr(t, "");  // end of names
  AppendStr(t, "");  // end of directories
  AppendStr(t, "txt");
  AppendStr(t, " ");  // archive root
  AppendStr(t, "root");
  Append32(t, 0);
  Append16(t, 0);
  Append16(t, 0x7FFF);  // in the directory file itself
  Append32(t, 0);
  Append32(t, 3);
  Append16(t, 0xFFFF);
  AppendStr(t, "");
  AppendStr(t, "");
  AppendStr(t, "mdl");
  AppendStr(t, "models");
  AppendStr(t, "box");
  Append32(t, 0);
  Append16(t, 1);  // metadata "H"
  Append16(t, 0);
  Append32(t, 8);  // archive 0, bytes "89"
  Append32(t, 2);
  Append16(t, 1);
  Append32(t, 0);  // archive 1, bytes "XYZ"
  Append32(t, 3);
  Append16(t, 0xFFFF);
  t.push_back('H');
  AppendStr(t, "");
  AppendStr(t, "");
  AppendStr(t, "");  // end of extensions
  return t;
}

bool MakePackedVpk(const std::string& dirName) {
  Bytes tree = BuildPackedTree();
  Bytes dir;
  Append32(dir, 0x55AA1234u);
  Append32(dir, 2);
  Append32(dir, (uint32_t)tree.size());
  for (int i = 0; i < 4; i++) Append32(dir, 0);
  dir.insert(dir.end(), tree.begin(), tree.end());
  dir.push_back('x');
  dir.push_back('y');
  dir.push_back('z');  // root.txt, stored in the directory file
  if (!WriteFile(dirName, dir)) return false;
  const std::string stem = dirName.substr(0, dirName.size() - 8);
  if (!WriteFile(stem + "_000.vpk", Bytes{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'}))
    return false;
  return WriteFile(stem + "_001.vpk", Bytes{'X', 'Y', 'Z'});
}

void TestSynthetic(const char* dirName, uint32_t version) {
  CHECK(MakeVpk(dirName, version), "write synthetic VPK");
  xs::vpk::Archive a;
  std::string err;
  CHECK(a.Open(dirName, &err), "open synthetic VPK");
  CHECK(a.Count() == 2, "two entries in tree");
  CHECK(a.Contains("MATERIALS/X/TEX.VTF"), "lookup is case-insensitive");
  CHECK(a.Contains("materials\\x\\tex.vtf"), "backslash paths normalise");

  std::vector<uint8_t> data;
  CHECK(a.Read("materials/x/tex.vtf", data, &err), "read archived file");
  CHECK(data.size() == 12 && std::memcmp(data.data(), "AB0123456789", 12) == 0,
        "preload bytes precede archive chunk");
  CHECK(a.Read("root.txt", data, &err), "read directory-embedded file");
  CHECK(data.size() == 3 && std::memcmp(data.data(), "xyz", 3) == 0,
        "directory-embedded data at the right offset");
  CHECK(!a.Read("nope.vtf", data, &err), "missing file reports failure");
}

void TestPackedStore(const char* dirName) {
  CHECK(MakePackedVpk(dirName), "write packed-store VPK");
  xs::vpk::Archive a;
  std::string err;
  if (!a.Open(dirName, &err)) std::printf("packed-store open error: %s\n", err.c_str());
  CHECK(a.Count() == 3, "packed-store tree has three files");
  CHECK(a.Contains("MATERIALS/X/TEX.VTF"), "packed-store lookup normalises");
  std::vector<uint8_t> data;
  CHECK(a.Read("materials/x/tex.vtf", data, &err), "read packed-store file");
  CHECK(data.size() == 12 && std::memcmp(data.data(), "AB0123456789", 12) == 0,
        "metadata precedes the archive data");
  CHECK(a.Read("root.txt", data, &err), "read directory-embedded packed file");
  CHECK(data.size() == 3 && std::memcmp(data.data(), "xyz", 3) == 0,
        "directory-embedded data uses the tree end");
  CHECK(a.Read("models/box.mdl", data, &err), "read multi-part packed file");
  CHECK(data.size() == 6 && std::memcmp(data.data(), "H89XYZ", 6) == 0,
        "parts append in stored order");
}

// optional: the real GMod packed-store tree (XS_GMOD_DIR=.../garrysmod)
int CheckGmod(const char* gmodDir) {
  const std::string dir = std::string(gmodDir) + "/garrysmod_dir.vpk";
  xs::vpk::Archive a;
  std::string err;
  if (!a.Open(dir, &err)) {
    std::printf("FAIL GMod VPK: %s (%s)\n", err.c_str(), dir.c_str());
    return 1;
  }
  int phys = 0;
  std::string physModel = "models/weapons/v_physgun.mdl";
  for (const std::string& n : a.List())
    if (n.find("physgun") != std::string::npos) {
      if (phys++ < 6) std::printf("GMod physgun entry: %s\n", n.c_str());
    }
  std::printf("GMod VPK: %zu entries, %d physgun paths\n", a.Count(), phys);
  if (a.Count() < 1000 || phys == 0) {
    std::printf("FAIL GMod VPK: too few entries or no physgun content\n");
    return 1;
  }
  std::vector<uint8_t> data;
  if (a.Contains(physModel)) {
    if (!a.Read(physModel, data, &err) || data.size() < 16) {
      std::printf("FAIL GMod physgun model: %s\n", err.c_str());
      return 1;
    }
    std::printf("GMod physgun model: %zu bytes, id %s\n", data.size(),
                std::string((const char*)data.data(), 4) == "IDST" ? "IDST" : "?");
  } else {
    std::printf("note: %s is not in the directory VPK\n", physModel.c_str());
  }
  return 0;
}

// optional: decode the real VTF headers in a Half-Life 2 install
int CheckRealContent(const char* hl2Dir) {
  std::string dir = std::string(hl2Dir) + "/hl2_textures_dir.vpk";
  xs::vpk::Archive a;
  std::string err;
  if (!a.Open(dir, &err)) {
    std::printf("FAIL real content: %s (%s)\n", err.c_str(), dir.c_str());
    return 1;
  }
  int fails = 0, checked = 0;
  for (const std::string& name : a.List()) {
    if (name.size() < 4 || name.compare(name.size() - 4, 4, ".vtf") != 0) continue;
    std::vector<uint8_t> data;
    if (!a.Read(name, data, &err)) {
      std::printf("FAIL read %s: %s\n", name.c_str(), err.c_str());
      fails++;
      continue;
    }
    xs::vtf::Info info;
    if (!xs::vtf::ParseHeader(data.data(), data.size(), info, &err)) {
      std::printf("FAIL parse %s: %s\n", name.c_str(), err.c_str());
      fails++;
    } else if (info.totalSize != data.size()) {
      // layout check: header + low-res + every mip must account for the file
      std::printf("FAIL layout %s: computed %zu bytes, file has %zu\n", name.c_str(),
                  info.totalSize, data.size());
      fails++;
    } else {
      std::printf("vtf %s: %dx%d v%u.%u fmt=%d mips=%d low=%dx%d frames=%d faces=%d "
                  "size=%zu/%zu\n",
                  name.c_str(), info.width, info.height, info.versionMajor,
                  info.versionMinor, (int)info.highFormat, info.mipCount,
                  info.lowWidth, info.lowHeight, info.frames, info.faces,
                  info.totalSize, data.size());
    }
    // decode the largest mip: the pixel buffer must match the header dimensions
    if (info.totalSize == data.size()) {
      xs::ImageRgba img;
      if (!xs::vtf::DecodeHighResMip(data.data(), data.size(), info, 0, 0, 0, img, &err) ||
          img.pixels.size() != (size_t)info.width * (size_t)info.height * 4) {
        std::printf("FAIL decode %s: %s\n", name.c_str(), err.c_str());
        fails++;
      }
    }
    if (++checked == 8) break;
  }
  if (checked == 0) {
    std::printf("FAIL real content: no .vtf entries in hl2_textures\n");
    fails++;
  }
  return fails;
}

}  // namespace

int main() {
  TestSynthetic("xs_vpk_t1_dir.vpk", 1);
  TestSynthetic("xs_vpk_t2_dir.vpk", 2);
  TestPackedStore("xs_vpk_t3_dir.vpk");

  if (const char* gmod = std::getenv("XS_GMOD_DIR"))
    g_fail += CheckGmod(gmod);
  else
    std::printf("note: real GMod packed-store check skipped (set XS_GMOD_DIR)\n");

  if (const char* hl2 = std::getenv("XS_HL2_DIR")) {
    g_fail += CheckRealContent(hl2);
  } else {
    std::printf("note: real-content VTF check skipped (set XS_HL2_DIR)\n");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
