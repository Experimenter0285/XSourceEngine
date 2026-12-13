// xsource: Source game file system (see source_fs.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/source_fs.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

#include "xsource/keyvalues.hpp"
#include "xsource/vpk.hpp"

namespace fs = std::filesystem;

namespace xs::source {

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

bool ReadBytes(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  std::streamoff n = f.tellg();
  if (n < 0) return false;
  f.seekg(0);
  out.resize((size_t)n);
  return n == 0 || (bool)f.read(reinterpret_cast<char*>(out.data()), n);
}

std::string ReplaceAll(std::string s, const std::string& from, const std::string& to) {
  size_t p = 0;
  while ((p = s.find(from, p)) != std::string::npos) {
    s.replace(p, from.size(), to);
    p += to.size();
  }
  return s;
}

}  // namespace

bool GameFileSystem::FindCaseInsensitive(const std::string& root, const std::string& rel,
                                         std::string& found) {
  fs::path cur = root;
  std::string r = vpk::NormalizePath(rel);
  size_t start = 0;
  while (start <= r.size()) {
    size_t slash = r.find('/', start);
    std::string comp = r.substr(start, slash == std::string::npos ? std::string::npos
                                                                 : slash - start);
    start = slash == std::string::npos ? r.size() + 1 : slash + 1;
    if (comp.empty() || comp == ".") continue;
    fs::path exact = cur / comp;
    std::error_code ec;
    if (fs::exists(exact, ec)) {
      cur = exact;
      continue;
    }
    bool matched = false;
    const std::string want = Lower(comp);
    for (const auto& e : fs::directory_iterator(cur, ec)) {
      if (Lower(e.path().filename().string()) == want) {
        cur = e.path();
        matched = true;
        break;
      }
    }
    if (!matched) return false;
  }
  std::error_code ec;
  if (!fs::is_regular_file(cur, ec)) return false;
  found = cur.string();
  return true;
}

bool GameFileSystem::MountVpk(const std::string& dirFile) {
  // "hl2_textures.vpk" in gameinfo means the directory file "hl2_textures_dir.vpk"
  vpk::Archive a;
  if (!a.Open(dirFile)) return false;
  Mount m;
  m.kind = Kind::Vpk;
  m.path = dirFile;
  m.vpk = std::move(a);
  mounts_.push_back(std::move(m));
  return true;
}

bool GameFileSystem::MountDir(const std::string& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return false;
  // gameinfo often lists the game folder several times; mount each folder once
  const fs::path canon = fs::weakly_canonical(dir, ec);
  for (const Mount& m : mounts_) {
    if (m.kind == Kind::Dir && fs::weakly_canonical(m.path, ec) == canon) return true;
  }
  Mount m;
  m.kind = Kind::Dir;
  m.path = dir;
  mounts_.push_back(std::move(m));
  return true;
}

bool GameFileSystem::OpenGame(const std::string& gameDir, std::string* err) {
  auto fail = [&](const std::string& msg) {
    if (err) *err = msg;
    return false;
  };
  gameDir_ = gameDir;
  gameName_.clear();
  gameIcon_.clear();
  while (gameDir_.size() > 1 && (gameDir_.back() == '/' || gameDir_.back() == '\\'))
    gameDir_.pop_back();
  std::error_code canonicalError;
  const fs::path canonicalGame = fs::weakly_canonical(fs::path(gameDir_), canonicalError);
  if (!canonicalError) gameDir_ = canonicalGame.string();
  installRoot_ = fs::path(gameDir_).parent_path().string();
  if (installRoot_.empty()) installRoot_ = ".";
  // re-opening replaces the game's search paths but keeps embedded map archives
  mounts_.erase(std::remove_if(mounts_.begin(), mounts_.end(),
                               [](const Mount& m) { return m.kind != Kind::Embedded; }),
                mounts_.end());

  std::string infoPath;
  bool implicitHl2Profile = false;
  if (!FindCaseInsensitive(gameDir_, "gameinfo.txt", infoPath)) {
    // XSource's default deployment accepts the standard base content folders
    // without requiring a copied GameInfo. Never substitute the aggregate
    // hl2_complete profile: that would silently mount episode content.
    std::error_code ec;
    const fs::path requested(gameDir_);
    implicitHl2Profile = Lower(requested.filename().string()) == "hl2" &&
                         fs::is_directory(requested, ec);
    if (infoPath.empty() && !implicitHl2Profile) return fail("no gameinfo.txt in " + gameDir);
  }
  if (implicitHl2Profile) {
    // Fixed base-HL2 priority; do not enumerate arbitrary archives (notably
    // hl2_lv, which is optional low-violence content). Explicit GameInfo paths
    // continue to be authoritative when supplied.
    for (const char* archive : {"hl2_sound_vo_english", "hl2_pak", "hl2_textures",
                                "hl2_sound_misc", "hl2_misc"})
      MountVpk((fs::path(gameDir_) / (std::string(archive) + "_dir.vpk")).string());
    MountVpk((fs::path(installRoot_) / "platform/platform_misc_dir.vpk").string());
    MountDir(gameDir_);
    MountDir((fs::path(installRoot_) / "platform").string());
    if (mounts_.empty()) return fail("no platform or hl2 content under " + installRoot_);
    return true;
  }
  std::vector<uint8_t> raw;
  if (!ReadBytes(infoPath, raw)) return fail("cannot read " + infoPath);
  std::vector<kv::Node> top;
  std::string perr;
  if (!kv::Parse(std::string(raw.begin(), raw.end()), top, &perr))
    return fail("gameinfo.txt: " + perr);

  const kv::Node* gi = kv::Find(top, "GameInfo");
  // the name the original engine shows in the window: gameinfo "game" (Source)
  // or "title", its menu name (xash3d); the icon path is xash3d's "icon"
  if (gi) {
    const kv::Node* name = kv::Find(gi->children, "game");
    if (!name || name->value.empty()) name = kv::Find(gi->children, "title");
    if (name) gameName_ = name->value;
    if (const kv::Node* icon = kv::Find(gi->children, "icon")) gameIcon_ = icon->value;
  }
  const kv::Node* fsNode = gi ? kv::Find(gi->children, "FileSystem") : nullptr;
  const kv::Node* search = fsNode ? kv::Find(fsNode->children, "SearchPaths") : nullptr;
  if (!search) return fail("gameinfo.txt has no FileSystem/SearchPaths block");

  // search paths in the order listed; the first mount wins on lookup
  for (const kv::Node& entry : search->children) {
    if (entry.isBlock) continue;
    const std::string& v = entry.value;
    if (v.find('*') != std::string::npos) continue;  // mod wildcard: not expanded yet

    std::string full;
    if (v.find("|all_source_engine_paths|") != std::string::npos)
      full = ReplaceAll(v, "|all_source_engine_paths|", installRoot_ + "/");
    else if (v.find("|gameinfo_path|") != std::string::npos)
      full = ReplaceAll(v, "|gameinfo_path|", gameDir_ + "/");
    else
      full = installRoot_ + "/" + v;  // plain paths are relative to the install root

    if (full.size() > 4 && Lower(full.substr(full.size() - 4)) == ".vpk") {
      std::string stem = full.substr(0, full.size() - 4);
      std::error_code ec;
      if (stem.size() > 4 && Lower(stem.substr(stem.size() - 4)) == "_dir") {
        if (fs::exists(full, ec)) MountVpk(full);
      } else if (fs::exists(stem + "_dir.vpk", ec)) {
        MountVpk(stem + "_dir.vpk");
      }
      // a missing archive (e.g. hl2_lv.vpk) is skipped silently, as the engine does
    } else {
      MountDir(full);
    }
  }
  // The engine binaries/loose runtime files are shared from the installation
  // root. Add the standard Source shared content roots even for a minimal
  // gameinfo which only declares its own game directory; explicit GameInfo
  // search paths remain earlier and therefore keep precedence.
  MountDir((fs::path(installRoot_) / "platform").string());
  MountDir((fs::path(installRoot_) / "hl2").string());
  if (mounts_.empty()) return fail("no search path could be mounted");
  return true;
}

bool GameFileSystem::AddContentDir(const std::string& dir, std::string* err) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    if (err) *err = "not a directory";
    return false;
  }
  bool mounted = false;
  // the folder's own archive first ("garrysmod/garrysmod_dir.vpk")
  const fs::path base(dir);
  const std::string own = (base / (base.filename().string() + "_dir.vpk")).string();
  if (fs::is_regular_file(own, ec)) mounted |= MountVpk(own);
  // then any addon/archive directory files in the folder
  for (fs::directory_iterator it(base, ec), end; !ec && it != end; ++it) {
    const std::string name = it->path().filename().string();
    if (name.size() < 8 || name.compare(name.size() - 8, 8, "_dir.vpk") != 0) continue;
    if (it->path().string() == own) continue;
    mounted |= MountVpk(it->path().string());
  }
  mounted |= MountDir(dir);
  if (!mounted && err) *err = "nothing mounted";
  return mounted;
}

bool GameFileSystem::AddEmbeddedPak(std::vector<uint8_t> zipBytes, std::string* err) {
  Mount m;
  m.kind = Kind::Embedded;
  m.path = "embedded PAKFILE";
  if (!m.zip.Open(std::move(zipBytes), err)) return false;
  mounts_.insert(mounts_.begin(), std::move(m));
  return true;
}

bool GameFileSystem::ReadFile(const std::string& path, std::vector<uint8_t>& out,
                              std::string* err) const {
  for (const Mount& m : mounts_) {
    switch (m.kind) {
      case Kind::Embedded:
        if (m.zip.Contains(path)) return m.zip.Read(path, out, err);
        break;
      case Kind::Vpk:
        if (m.vpk.Contains(path)) return m.vpk.Read(path, out, err);
        break;
      case Kind::Dir: {
        std::string file;
        if (FindCaseInsensitive(m.path, path, file)) {
          if (ReadBytes(file, out)) return true;
          if (err) *err = "cannot read " + file;
          return false;
        }
        break;
      }
    }
  }
  if (err) *err = "not found in any search path: " + path;
  return false;
}

bool GameFileSystem::Exists(const std::string& path) const {
  std::vector<uint8_t> unused;
  return ReadFile(path, unused, nullptr);
}

std::vector<std::string> GameFileSystem::ListFiles(const std::string& prefix) const {
  std::vector<std::string> out;
  const std::string want = vpk::NormalizePath(prefix);
  auto add = [&](const std::string& path) {
    const std::string n = vpk::NormalizePath(path);
    if ((want.empty() || n.rfind(want, 0) == 0) &&
        std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
  };
  for (const Mount& m : mounts_) {
    if (m.kind == Kind::Vpk) {
      for (const std::string& n : m.vpk.List()) add(n);
    } else if (m.kind == Kind::Dir) {
      std::error_code ec;
      const fs::path root = m.path;
      if (!fs::exists(root, ec)) continue;
      for (const auto& e : fs::recursive_directory_iterator(root, ec))
        if (e.is_regular_file(ec)) add(fs::relative(e.path(), root, ec).string());
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<std::string> GameFileSystem::Mounts() const {
  std::vector<std::string> out;
  for (const Mount& m : mounts_) {
    switch (m.kind) {
      case Kind::Embedded: out.push_back("embedded " + m.path); break;
      case Kind::Vpk: out.push_back("vpk " + m.path); break;
      case Kind::Dir: out.push_back("dir " + m.path); break;
    }
  }
  return out;
}

}  // namespace xs::source
