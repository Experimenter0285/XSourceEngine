// xsource: game file system tests (gameinfo.txt search paths). A synthetic game
// tree is built under the working directory; the real HL2 check runs only when
// XS_HL2_DIR points at the hl2 folder.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "xsource/source_fs.hpp"

namespace fs = std::filesystem;

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

void WriteText(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

std::string ReadText(const xs::source::GameFileSystem& f, const std::string& path) {
  std::vector<uint8_t> d;
  if (!f.ReadFile(path, d)) return "<missing>";
  return std::string(d.begin(), d.end());
}

}  // namespace

int main() {
  // --- synthetic install: <root>/game (gameinfo) and <root>/extra ----------
  const fs::path root = fs::absolute("xs_fs_test_root");
  fs::remove_all(root);
  WriteText(root / "game" / "gameinfo.txt",
            "\"GameInfo\"\n{\n\tFileSystem\n\t{\n\t\tSearchPaths\n\t\t{\n"
            "\t\t\tgame+mod\t\tcustom/*\n"                                 // wildcard: skipped
            "\t\t\tgame\t\tmissing_dir_dir.vpk\n"                          // absent: skipped
            "\t\t\tgame\t\t|gameinfo_path|.\n"                             // loose, game dir
            "\t\t\tgame\t\t|all_source_engine_paths|extra\n"               // loose, install root
            "\t\t}\n\t}\n}\n");
  WriteText(root / "game" / "top.txt", "game-top");
  WriteText(root / "game" / "shared.txt", "from game");
  WriteText(root / "extra" / "Resource" / "MixedCase.TXT", "mixed");
  WriteText(root / "extra" / "shared.txt", "from extra");

  xs::source::GameFileSystem f;
  std::string err;
  CHECK(f.OpenGame((root / "game").string(), &err), "synthetic game opens");
  CHECK(f.Mounts().size() == 2, "wildcard and missing entries skipped, two dirs mounted");
  CHECK(ReadText(f, "top.txt") == "game-top", "file in the game folder");
  CHECK(ReadText(f, "resource/mixedcase.txt") == "mixed",
        "lookup through the install root ignores case");
  CHECK(ReadText(f, "RESOURCE/MIXEDCASE.TXT") == "mixed", "upper-case request also works");
  CHECK(ReadText(f, "shared.txt") == "from game", "earlier search path wins");
  CHECK(!f.Exists("nothing/here.vmt"), "missing file reported");
  CHECK(!f.OpenGame((root / "no_such_game").string(), &err), "missing game folder fails");

  // embedded archives go first, ahead of loose folders
  xs::source::GameFileSystem g;
  CHECK(g.OpenGame((root / "game").string(), &err), "reopen for embedded test");
  CHECK(!g.AddEmbeddedPak({1, 2, 3}, &err), "garbage embedded pak rejected");

  // --- Source Linux depot layout: hl2/ and platform/ without a local GameInfo
  fs::create_directories(root / "hl2" / "maps");
  fs::create_directories(root / "platform" / "resource");
  WriteText(root / "hl2" / "resource" / "clientscheme.res", "hl2-content");
  WriteText(root / "platform" / "resource" / "SourceScheme.res", "platform-content");
  xs::source::GameFileSystem depot;
  CHECK(depot.OpenGame((root / "hl2").string(), &err),
        "base HL2 depot layout opens without hl2/gameinfo.txt");
  CHECK(depot.Exists("resource/clientscheme.res"), "implicit profile sees hl2 loose content");
  CHECK(depot.Exists("resource/sourcescheme.res"), "implicit profile sees platform loose content");

  fs::remove_all(root);

  // --- real HL2 install (optional) -------------------------------------------
  if (const char* hl2 = std::getenv("XS_HL2_DIR")) {
    const std::string dir = hl2;
    xs::source::GameFileSystem h;
    std::string herr;
    CHECK(h.OpenGame(dir, &herr), "HL2 gameinfo.txt mounts");
    bool hasPlatform = false, hasTextures = false;
    for (const auto& m : h.Mounts()) {
      if (m.find("/platform") != std::string::npos) hasPlatform = true;
      if (m.find("hl2_textures_dir.vpk") != std::string::npos) hasTextures = true;
    }
    std::printf("HL2 mounts (%zu):\n", h.Mounts().size());
    for (const auto& m : h.Mounts()) std::printf("  %s\n", m.c_str());
    CHECK(hasPlatform, "platform folder is a search path (as in gameinfo.txt)");
    CHECK(hasTextures, "textures VPK mounted via its *_dir.vpk file");

    CHECK(h.Exists("resource/clientscheme.res"), "HUD scheme found in hl2/resource");
    CHECK(h.Exists("scripts/hudlayout.res"), "HUD layout found in hl2/scripts");
    CHECK(h.Exists("resource/linux_fonts/DejaVuSans.ttf"),
          "HUD font (linux_fonts) found: needs the platform folder");
    CHECK(h.Exists("resource/sourceschemebase.res"),
          "base scheme found: lives in platform/resource");
    CHECK(h.Exists("materials/brick/brickfloor001a.vtf"), "texture found in textures VPK");

    // the point of the check: hl2/ alone does not contain the HUD fonts
    std::string dummy;
    CHECK(!xs::source::GameFileSystem::FindCaseInsensitive(
              dir, "resource/linux_fonts/DejaVuSans.ttf", dummy),
          "HUD fonts are not inside hl2/ itself");
  } else {
    std::printf("note: real HL2 file-system check skipped (set XS_HL2_DIR)\n");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
