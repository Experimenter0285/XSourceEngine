// xs_demo: console variables (cvars) with Source-style flags. A variable has a
// default, a help text, an optional numeric range, and flags:
//   archive - saved to the config file (host_writeconfig, "Save settings")
//   cheat   - can only be changed while sv_cheats is 1 (the Source rule)
// Aliases give the older console names of the same variables (default_fov -> fov).
// Written for this engine. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace xs::demo {

enum CVarFlags : unsigned { kCvarArchive = 1u, kCvarCheat = 2u, kCvarNotify = 4u };

struct CVar {
  std::string name;
  std::string value;
  std::string def;
  std::string help;
  unsigned flags = 0;
  bool hasRange = false;
  float min = 0.f, max = 0.f;
};

class CVars {
 public:
  // registers a variable; the name is stored lower-case
  CVar& Register(const std::string& name, const std::string& def, const std::string& help,
                 unsigned flags = 0) {
    CVar& v = vars_[Lower(name)];
    v.name = Lower(name);
    v.value = v.def = def;
    v.help = help;
    v.flags = flags;
    return v;
  }

  void SetRange(const std::string& name, float min, float max) {
    if (CVar* v = Find(name)) {
      v->hasRange = true;
      v->min = min;
      v->max = max;
    }
  }

  void Alias(const std::string& alias, const std::string& target) { aliases_[Lower(alias)] = Lower(target); }

  // the variable behind a name or an alias, or nullptr
  CVar* Find(const std::string& name) {
    std::string key = Lower(name);
    auto a = aliases_.find(key);
    if (a != aliases_.end()) key = a->second;
    auto it = vars_.find(key);
    return it == vars_.end() ? nullptr : &it->second;
  }
  const CVar* Find(const std::string& name) const {
    return const_cast<CVars*>(this)->Find(name);
  }

  float Float(const std::string& name) const {
    const CVar* v = Find(name);
    return v ? (float)std::atof(v->value.c_str()) : 0.f;
  }
  int Int(const std::string& name) const { return (int)Float(name); }

  // Sets a variable from the console. Returns "" on success, else the reason.
  std::string Set(const std::string& name, const std::string& value) {
    CVar* v = Find(name);
    if (!v) return "unknown variable: " + name;
    if ((v->flags & kCvarCheat) && Int("sv_cheats") == 0)
      return "Can't use cheat cvar " + v->name +
             " in multiplayer, unless the server has sv_cheats set to 1.";
    return SetRaw(*v, value);
  }

  // Sets a variable from the game (menus, config files): no cheat check, the
  // range is applied by clamping. Returns false for an unknown name.
  bool SetClamped(const std::string& name, float value) {
    CVar* v = Find(name);
    if (!v) return false;
    if (v->hasRange) value = std::min(std::max(value, v->min), v->max);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", value);
    v->value = buf;
    return true;
  }

  // every variable, sorted by name
  std::vector<const CVar*> All() const {
    std::vector<const CVar*> out;
    for (const auto& kv : vars_) out.push_back(&kv.second);
    return out;
  }

  // the variable names that start with the text (for Tab completion and find)
  std::vector<std::string> Names() const {
    std::vector<std::string> out;
    for (const auto& kv : vars_) out.push_back(kv.first);
    for (const auto& kv : aliases_) out.push_back(kv.first);
    return out;
  }

  // "name \"value\"" lines of the archived variables
  bool WriteArchive(const std::string& path) const {
    std::ofstream out(path);
    if (!out) return false;
    out << "// XSource config: written by host_writeconfig\n";
    for (const auto& kv : vars_)
      if (kv.second.flags & kCvarArchive)
        out << kv.second.name << " \"" << kv.second.value << "\"\n";
    return (bool)out;
  }

 private:
  // ConVar::SetValue: a bounded variable is clamped into its range quietly
  // (the text "abc" reads as 0, as atof does)
  std::string SetRaw(CVar& v, const std::string& value) {
    if (v.hasRange) {
      const float f = (float)std::atof(value.c_str());
      if (f < v.min || f > v.max) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%g", std::min(std::max(f, v.min), v.max));
        v.value = buf;
        return "";
      }
    }
    v.value = value;
    return "";
  }

  static std::string Lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
  }

  std::map<std::string, CVar> vars_;
  std::map<std::string, std::string> aliases_;
};

}  // namespace xs::demo
