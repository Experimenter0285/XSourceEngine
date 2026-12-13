// xs_demo: reads the game's menu, labels and title (see game_menu.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "game_menu.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "xsource/keyvalues.hpp"

namespace xs::demo {

namespace {

namespace fs = std::filesystem;

bool ReadText(const fs::path& p, std::string& out) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

// The game's UI token files are UTF-16 with a byte-order mark. Output is UTF-8.
std::string DecodeText(const std::string& raw) {
  if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
    std::string out;
    for (size_t i = 2; i + 1 < raw.size(); i += 2) {
      const unsigned c = (unsigned char)raw[i] | ((unsigned)(unsigned char)raw[i + 1] << 8);
      if (c < 0x80) {
        out.push_back((char)c);
      } else if (c < 0x800) {
        out.push_back((char)(0xC0 | (c >> 6)));
        out.push_back((char)(0x80 | (c & 0x3F)));
      } else {
        out.push_back((char)(0xE0 | (c >> 12)));
        out.push_back((char)(0x80 | ((c >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (c & 0x3F)));
      }
    }
    return out;
  }
  return raw;
}

// the first existing file among the game folder and the install's hl2 folder
bool FindFile(const fs::path& gameDir, const fs::path& rel, fs::path& found) {
  const fs::path cands[] = {gameDir / rel, gameDir.parent_path() / "hl2" / rel,
                            gameDir.parent_path() / "valve" / rel};
  for (const fs::path& c : cands) {
    std::error_code ec;
    if (fs::exists(c, ec)) {
      found = c;
      return true;
    }
  }
  return false;
}

// "#GameUI_Foo" -> the English text of GameUI_Foo; unknown tokens are kept readable
std::string Resolve(const std::map<std::string, std::string>& tokens, const std::string& label) {
  if (label.empty() || label[0] != '#') return label;
  const std::string key = label.substr(1);
  auto it = tokens.find(key);
  return it != tokens.end() ? it->second : key;
}

// the game's display name: gameinfo.txt "GameInfo { game ... }", or liblist.gam "game"
std::string ReadTitle(const fs::path& gameDir) {
  fs::path p;
  std::string text;
  if (FindFile(gameDir, "gameinfo.txt", p) && ReadText(p, text)) {
    std::vector<xs::kv::Node> top;
    if (xs::kv::Parse(text, top)) {
      if (const xs::kv::Node* info = xs::kv::Find(top, "GameInfo"))
        if (const xs::kv::Node* g = xs::kv::Find(info->children, "game"))
          if (!g->value.empty()) return g->value;
    }
  }
  if (FindFile(gameDir, "liblist.gam", p) && ReadText(p, text)) {
    std::vector<xs::kv::Node> top;
    if (xs::kv::Parse(text, top))
      if (const xs::kv::Node* g = xs::kv::Find(top, "game"))
        if (!g->value.empty()) return g->value;
  }
  return gameDir.filename().string();
}

std::map<std::string, std::string> ReadTokenFile(const fs::path& gameDir,
                                                 const std::string& file,
                                                 std::map<std::string, std::string>& tokens) {
  fs::path p;
  std::string raw;
  if (!FindFile(gameDir, file, p) || !ReadText(p, raw)) return tokens;
  std::vector<xs::kv::Node> top;
  if (!xs::kv::Parse(DecodeText(raw), top)) return tokens;
  const xs::kv::Node* lang = xs::kv::Find(top, "lang");
  if (!lang) return tokens;
  const xs::kv::Node* t = xs::kv::Find(lang->children, "Tokens");
  if (!t) return tokens;
  for (const xs::kv::Node& n : t->children)
    if (!n.isBlock) tokens.emplace(n.key, n.value);  // the first file wins
  return tokens;
}

std::map<std::string, std::string> ReadTokens(const fs::path& gameDir,
                                              const std::string& language) {
  std::map<std::string, std::string> tokens;
  ReadTokenFile(gameDir, "resource/gameui_" + language + ".txt", tokens);
  if (language != "english") ReadTokenFile(gameDir, "resource/gameui_english.txt", tokens);
  return tokens;
}

}  // namespace

namespace {

bool ReadMountedText(const xs::source::GameFileSystem& files, const std::string& path,
                     std::string& out) {
  std::vector<uint8_t> bytes;
  if (!files.ReadFile(path, bytes)) return false;
  out.assign(bytes.begin(), bytes.end());
  return true;
}

bool ParseMountedMenu(const xs::source::GameFileSystem& files, const std::string& gameDirStr,
                      GameMenuInfo& out, const std::string& language) {
  out = GameMenuInfo();
  std::string raw;
  if (!ReadMountedText(files, "resource/gamemenu.res", raw) &&
      !ReadMountedText(files, "resource/GameMenu.res", raw)) return false;
  std::vector<xs::kv::Node> top;
  if (!xs::kv::Parse(raw, top)) return false;
  const xs::kv::Node* menu = xs::kv::Find(top, "GameMenu");
  if (!menu) return false;
  std::map<std::string, std::string> tokens;
  auto loadTokens = [&](const std::string& path) {
    if (!ReadMountedText(files, path, raw)) return;
    if (!xs::kv::Parse(DecodeText(raw), top)) return;
    if (const xs::kv::Node* lang = xs::kv::Find(top, "lang"))
      if (const xs::kv::Node* t = xs::kv::Find(lang->children, "Tokens"))
        for (const xs::kv::Node& n : t->children)
          if (!n.isBlock) tokens.emplace(n.key, n.value);  // the first file wins
  };
  loadTokens("resource/gameui_" + language + ".txt");
  if (language != "english") loadTokens("resource/gameui_english.txt");
  out.title = std::filesystem::path(gameDirStr).filename().string();
  if (ReadMountedText(files, "gameinfo.txt", raw) && xs::kv::Parse(raw, top))
    if (const xs::kv::Node* info = xs::kv::Find(top, "GameInfo"))
      if (const xs::kv::Node* g = xs::kv::Find(info->children, "game")) out.title = g->value;
  for (const xs::kv::Node& item : menu->children) {
    if (!item.isBlock) continue;
    auto flag = [&](const char* k) {
      const xs::kv::Node* n = xs::kv::Find(item.children, k);
      return n && n->value == "1";
    };
    auto text = [&](const char* k) {
      const xs::kv::Node* n = xs::kv::Find(item.children, k);
      return n ? n->value : std::string();
    };
    if (flag("ConsoleOnly") || flag("OnlyWhenVREnabled") || flag("OnlyWhenVRActive") ||
        flag("OnlyWhenVRInactive")) continue;
    GameMenuEntry e;
    e.label = Resolve(tokens, text("label"));
    e.command = text("command");
    if (e.label.empty() || e.command.empty()) continue;
    e.inGame = flag("OnlyInGame");
    e.mainOnly = flag("NotInGame");
    e.hiddenInSingleplayer = flag("notsingle") && !flag("notmulti");
    const std::string order = text("InGameOrder");
    e.order = order.empty() ? std::atoi(item.key.c_str()) : std::atoi(order.c_str());
    out.entries.push_back(std::move(e));
  }
  std::stable_sort(out.entries.begin(), out.entries.end(),
                   [](const GameMenuEntry& a, const GameMenuEntry& b) { return a.order < b.order; });
  return !out.entries.empty();
}

}  // namespace

bool LoadGameMenu(const std::string& gameDirStr, GameMenuInfo& out,
                  const std::string& language) {
  out = GameMenuInfo();
  if (gameDirStr.empty()) return false;
  const fs::path gameDir(gameDirStr);
  fs::path menuFile;
  std::string raw;
  // Half-Life 2 ships gamemenu.res, Half-Life ships GameMenu.res
  bool found = FindFile(gameDir, "resource/gamemenu.res", menuFile) ||
               FindFile(gameDir, "resource/GameMenu.res", menuFile);
  if (!found || !ReadText(menuFile, raw)) return false;

  std::vector<xs::kv::Node> top;
  if (!xs::kv::Parse(raw, top)) return false;
  const xs::kv::Node* menu = xs::kv::Find(top, "GameMenu");
  if (!menu) return false;

  const std::map<std::string, std::string> tokens = ReadTokens(gameDir, language);
  out.title = ReadTitle(gameDir);

  for (const xs::kv::Node& item : menu->children) {
    if (!item.isBlock) continue;
    auto flag = [&](const char* k) {
      const xs::kv::Node* n = xs::kv::Find(item.children, k);
      return n && n->value == "1";
    };
    auto text = [&](const char* k) {
      const xs::kv::Node* n = xs::kv::Find(item.children, k);
      return n ? n->value : std::string();
    };
    // entries this build cannot show: console-only, VR-only
    if (flag("ConsoleOnly") || flag("OnlyWhenVREnabled") || flag("OnlyWhenVRActive") ||
        flag("OnlyWhenVRInactive"))
      continue;
    GameMenuEntry e;
    e.label = Resolve(tokens, text("label"));
    e.command = text("command");
    if (e.label.empty() || e.command.empty()) continue;
    e.inGame = flag("OnlyInGame");
    e.mainOnly = flag("NotInGame");
    // "notsingle" without "notmulti" marks multiplayer-only entries (find or create a server)
    e.hiddenInSingleplayer = flag("notsingle") && !flag("notmulti");
    const std::string order = text("InGameOrder");
    e.order = order.empty() ? std::atoi(item.key.c_str()) : std::atoi(order.c_str());
    out.entries.push_back(e);
  }
  std::stable_sort(out.entries.begin(), out.entries.end(),
                   [](const GameMenuEntry& a, const GameMenuEntry& b) { return a.order < b.order; });
  return !out.entries.empty();
}

bool LoadGameMenu(const xs::source::GameFileSystem& files, const std::string& gameDir,
                  GameMenuInfo& out, const std::string& language) {
  return ParseMountedMenu(files, gameDir, out, language);
}

namespace {

// The GameUI labels are upper case; title2 in HL2's episode gameinfo files is
// decorated as "== episode one ==", so trim spaces and '=' and flatten runs of
// spaces. Facts checked against the shipped gameinfo.txt files.
std::string NormalizeLabel(std::string s) {
  auto trim = [](char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '=';
  };
  size_t a = 0, b = s.size();
  while (a < b && trim(s[a])) a++;
  while (b > a && trim(s[b - 1])) b--;
  std::string out;
  bool space = false;
  for (size_t i = a; i < b; i++) {
    const char c = s[i];
    if (c == ' ' || c == '\t') { space = !out.empty(); continue; }
    if (space) { out.push_back(' '); space = false; }
    out.push_back((char)std::toupper((unsigned char)c));
  }
  return out;
}

std::string LabelFromFile(const std::filesystem::path& file) {
  std::string text;
  if (!ReadText(file, text)) return std::string();
  std::vector<xs::kv::Node> top;
  if (!xs::kv::Parse(text, top)) return std::string();
  std::string label;
  if (file.filename() == "gameinfo.txt") {
    const xs::kv::Node* info = xs::kv::Find(top, "GameInfo");
    if (!info) return std::string();
    auto get = [&](const char* key) {
      const xs::kv::Node* n = xs::kv::Find(info->children, key);
      return n ? NormalizeLabel(n->value) : std::string();
    };
    label = get("title2");  // "== episode one ==" etc.
    if (label.empty()) label = get("game");
    if (label.empty()) label = get("title");
  } else {  // liblist.gam (the older GoldSrc-style profile)
    if (const xs::kv::Node* g = xs::kv::Find(top, "game"))
      label = NormalizeLabel(g->value);
  }
  return label;
}

bool LooksLikeGameDir(const std::filesystem::path& dir) {
  std::error_code ec;
  if (std::filesystem::is_regular_file(dir / "gameinfo.txt", ec) ||
      std::filesystem::is_regular_file(dir / "liblist.gam", ec))
    return true;
  // the implicit HL2 profile may omit gameinfo.txt: maps/ is enough for it
  const std::string name = dir.filename().string();
  return name == "hl2" && std::filesystem::is_directory(dir / "maps", ec);
}

std::string GameLabel(const std::filesystem::path& dir) {
  std::string label = LabelFromFile(dir / "gameinfo.txt");
  if (label.empty()) label = LabelFromFile(dir / "liblist.gam");
  if (label.empty()) label = dir.filename().string();
  return label;
}

int KnownOrder(const std::string& dir) {
  std::string name = std::filesystem::path(dir).filename().string();
  for (char& c : name) c = (char)std::tolower((unsigned char)c);
  if (name == "hl2") return 0;
  if (name == "episodic") return 1;
  if (name == "ep2") return 2;
  if (name == "lostcoast") return 3;
  return 10;
}

}  // namespace

std::vector<InstalledGame> DiscoverGames(const std::string& rootDir,
                                         const std::string& currentDir) {
  namespace fs = std::filesystem;
  std::error_code ec;
  std::vector<InstalledGame> out;
  const fs::path root = fs::absolute(rootDir.empty() ? std::string(".") : rootDir, ec);
  if (fs::is_directory(root, ec)) {
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
      if (!it->is_directory(ec)) continue;
      const fs::path dir = it->path();
      if (!LooksLikeGameDir(dir)) continue;
      InstalledGame game;
      game.dir = fs::absolute(dir, ec).string();
      game.label = GameLabel(dir);
      out.push_back(std::move(game));
    }
  }
  const fs::path current = fs::absolute(currentDir.empty() ? std::string(".") : currentDir, ec);
  bool haveCurrent = false;
  for (const InstalledGame& game : out) {
    std::error_code sameEc;
    if (fs::equivalent(game.dir, current, sameEc)) { haveCurrent = true; break; }
  }
  if (!haveCurrent && fs::is_directory(current, ec) && LooksLikeGameDir(current)) {
    InstalledGame game;
    game.dir = fs::absolute(current, ec).string();
    game.label = GameLabel(current);
    out.push_back(std::move(game));
  }
  for (InstalledGame& game : out) {
    std::error_code sameEc;
    game.current = fs::equivalent(game.dir, current, sameEc);
  }
  std::stable_sort(out.begin(), out.end(), [](const InstalledGame& a, const InstalledGame& b) {
    const int ra = KnownOrder(a.dir), rb = KnownOrder(b.dir);
    if (ra != rb) return ra < rb;
    return a.label < b.label;
  });
  return out;
}

}  // namespace xs::demo
