// xsource: the installed-game scan behind the main menu's CHANGE GAME page.
// The test builds synthetic game folders only; no Valve content is used.
// Facts checked against the SDK's gameinfo rules and xash3d-fwgs' scan:
// a folder with gameinfo.txt (or liblist.gam) is a game, the current game is
// marked, and the known HL2 games keep their order.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "game_menu.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

namespace fs = std::filesystem;

void Write(const fs::path& file, const std::string& text) {
  fs::create_directories(file.parent_path());
  std::ofstream out(file, std::ios::binary);
  out << text;
}

struct Fixture {
  fs::path root;
  Fixture() {
    root = fs::temp_directory_path() / ("xs_game_menu_test_" + std::to_string((long)getpid()));
    fs::remove_all(root);
    Write(root / "hl2" / "gameinfo.txt",
          "\"GameInfo\"\n{\n\tgame \"HALF-LIFE 2\"\n}\n");
    Write(root / "episodic" / "gameinfo.txt",
          "\"GameInfo\"\n{\n\tgame \"HALF-LIFE 2\"\n\ttitle2 \"== episode one==\"\n}\n");
    Write(root / "ep2" / "gameinfo.txt",
          "\"GameInfo\"\n{\n\tgame \"HALF-LIFE 2\"\n\ttitle2 \"== episode two ==\"\n}\n");
    Write(root / "lostcoast" / "liblist.gam", "game \"Half-Life 2: Lost Coast\"\n");
    Write(root / "aaa" / "gameinfo.txt", "\"GameInfo\"\n{\n\tgame \"AAA Mod\"\n}\n");
    Write(root / "notagame" / "readme.txt", "not a game\n");
  }
  ~Fixture() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
};

void TestOrderAndLabels() {
  Fixture f;
  const auto games = xs::demo::DiscoverGames(f.root.string(), (f.root / "ep2").string());
  CHECK(games.size() == 5, "five game folders are found");
  if (games.size() != 5) return;
  CHECK(fs::path(games[0].dir).filename() == "hl2", "hl2 is first");
  CHECK(fs::path(games[1].dir).filename() == "episodic", "episodic is second");
  CHECK(fs::path(games[2].dir).filename() == "ep2", "ep2 is third");
  CHECK(fs::path(games[3].dir).filename() == "lostcoast", "lostcoast is fourth");
  CHECK(fs::path(games[4].dir).filename() == "aaa", "other games follow by name");
  CHECK(games[0].label == "HALF-LIFE 2", "the gameinfo game key is the label");
  CHECK(games[1].label == "EPISODE ONE", "title2 is trimmed of '==' and upper-cased");
  CHECK(games[2].label == "EPISODE TWO", "title2 of ep2 is normalized");
  CHECK(games[3].label == "HALF-LIFE 2: LOST COAST", "liblist.gam is the fallback profile");
  CHECK(games[2].current, "the current game is marked");
  CHECK(!games[0].current && !games[1].current && !games[3].current && !games[4].current,
        "only the current game is marked");
  CHECK(games[4].label == "AAA MOD", "an unknown game uses its own title");
}

void TestCurrentOutsideRoot() {
  Fixture f;
  const fs::path outside = f.root / "outside" / "ep3";
  Write(outside / "gameinfo.txt", "\"GameInfo\"\n{\n\tgame \"Episode Three\"\n}\n");
  const auto games = xs::demo::DiscoverGames(f.root.string(), outside.string());
  CHECK(games.size() == 6, "a game outside the install folder is added");
  bool current = false;
  for (const auto& g : games) current = current || (g.current && g.label == "EPISODE THREE");
  CHECK(current, "the outside current game is marked");
}

void TestMissingRoot() {
  const fs::path none = fs::temp_directory_path() / "xs_game_menu_missing_root";
  std::error_code ec;
  fs::remove_all(none, ec);
  const auto games = xs::demo::DiscoverGames(none.string(), none.string());
  CHECK(games.empty(), "a missing root yields no games");
}

}  // namespace

int main() {
  TestOrderAndLabels();
  TestCurrentOutsideRoot();
  TestMissingRoot();
  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
