// xs_demo: developer console. The tilde key opens it. A line is typed, Enter runs
// it; Up and Down walk the history, Tab completes a command or variable name.
// The commands themselves are the demo's (see main.cpp); the console parses the
// line and reports the result. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace xs::demo {

// command names typed on a Russian (JCUKEN) layout map to the same key positions
// in Latin: "зощ" -> "pos". Only the command word is converted, not the arguments.
inline std::string LatinCommandName(const std::string& word) {
  static const std::pair<const char*, const char*> kMap[] = {
      {"й", "q"}, {"ц", "w"}, {"у", "e"}, {"к", "r"}, {"е", "t"}, {"н", "y"}, {"г", "u"},
      {"ш", "i"}, {"щ", "o"}, {"з", "p"}, {"х", "["}, {"ъ", "]"}, {"ф", "a"}, {"ы", "s"},
      {"в", "d"}, {"а", "f"}, {"п", "g"}, {"р", "h"}, {"о", "j"}, {"л", "k"}, {"д", "l"},
      {"я", "z"}, {"ч", "x"}, {"с", "c"}, {"м", "v"}, {"и", "b"}, {"т", "n"}, {"ь", "m"}};
  std::string out;
  for (size_t i = 0; i < word.size();) {
    const unsigned char c = (unsigned char)word[i];
    const size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : 1;
    const std::string ch = word.substr(i, n);
    bool mapped = false;
    for (const auto& kv : kMap) {
      if (ch == kv.first) {
        out += kv.second;
        mapped = true;
        break;
      }
    }
    if (!mapped) out += ch;
    i += n;
  }
  return out;
}

// splits a line into the command word and its arguments; double quotes keep
// spaces inside one argument (bind "w" "throw ball")
// splits "a; b" into its commands (a ';' inside quotes stays), as the Source
// command buffer does
inline std::vector<std::string> SplitCommands(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  bool quoted = false;
  for (char c : line) {
    if (c == '"') quoted = !quoted;
    if (c == ';' && !quoted) {
      out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  out.push_back(cur);
  return out;
}

inline void ParseLine(const std::string& line, std::string& cmd, std::vector<std::string>& args) {
  cmd.clear();
  args.clear();
  std::vector<std::string> tokens;
  for (size_t i = 0; i < line.size();) {
    while (i < line.size() && std::isspace((unsigned char)line[i])) i++;
    if (i >= line.size()) break;
    std::string tok;
    if (line[i] == '"') {
      i++;
      while (i < line.size() && line[i] != '"') tok += line[i++];
      if (i < line.size()) i++;  // the closing quote
    } else {
      while (i < line.size() && !std::isspace((unsigned char)line[i])) tok += line[i++];
    }
    tokens.push_back(tok);
  }
  if (tokens.empty()) return;
  cmd = LatinCommandName(tokens[0]);
  args.assign(tokens.begin() + 1, tokens.end());
}

// The command buffer of the Source engine (Cbuf): text is split into commands
// at ';' and line breaks (not inside quotes), "//" ends a line, "wait [n]"
// holds the rest for n frames (1 by default), aliases expand in place. Every
// input path (the console line, key bindings, exec, the command line) adds
// text here; Execute runs it once a frame.
class CommandBuffer {
 public:
  using Run = std::function<int(const std::string& cmd, const std::vector<std::string>& args)>;

  // text at the end of the buffer, or at its front (exec, alias expansion:
  // they run before what was queued after them)
  void AddText(const std::string& text, bool front = false) {
    std::vector<std::string> cmds;
    std::string cur;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); i++) {
      const char c = text[i];
      if (c == '"') quoted = !quoted;
      if (!quoted && c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
        while (i < text.size() && text[i] != '\n') i++;  // a comment to the end of the line
        if (!cur.empty()) cmds.push_back(cur);
        cur.clear();
        quoted = false;
        continue;
      }
      if (!quoted && (c == ';' || c == '\n' || c == '\r')) {
        if (!cur.empty()) cmds.push_back(cur);
        cur.clear();
        if (c == '\n') quoted = false;
        continue;
      }
      cur.push_back(c);
    }
    if (!cur.empty()) cmds.push_back(cur);
    if (front) cmds_.insert(cmds_.begin(), cmds.begin(), cmds.end());
    else cmds_.insert(cmds_.end(), cmds.begin(), cmds.end());
  }

  std::map<std::string, std::string> aliases;  // alias name (lower case) -> its text

  // runs the queued commands until a wait (or the end); false when a command
  // asked to quit. unknown: printed for a name nobody knows
  bool Execute(const Run& run, const std::function<void(const std::string&)>& unknown) {
    if (waitFrames_ > 0) {
      waitFrames_--;
      return true;
    }
    int guard = 0;
    while (!cmds_.empty() && guard++ < 4096) {
      const std::string line = cmds_.front();
      cmds_.erase(cmds_.begin());
      std::string cmd;
      std::vector<std::string> args;
      ParseLine(line, cmd, args);
      if (cmd.empty()) continue;
      std::string lc = cmd;
      for (char& c : lc) c = (char)std::tolower((unsigned char)c);
      if (lc == "wait") {
        waitFrames_ = std::max(1, args.empty() ? 1 : std::atoi(args[0].c_str())) - 1;
        return true;
      }
      if (auto it = aliases.find(lc); it != aliases.end()) {
        AddText(it->second, true);
        continue;
      }
      const int r = run(cmd, args);
      if (r == 1) return false;
      if (r == -1 && unknown) unknown(cmd);
    }
    return true;
  }
  bool Empty() const { return cmds_.empty(); }

 private:
  std::vector<std::string> cmds_;
  int waitFrames_ = 0;
};

class Console {
 public:
  // return 0 when handled, 1 to quit, -1 for an unknown command
  using Handler = std::function<int(const std::string& cmd, const std::vector<std::string>& args)>;
  // every command and variable name, for Tab completion
  using Names = std::function<std::vector<std::string>()>;

  bool open = false;
  std::string input;
  // one line of the console history; the style is the VGUI console's one:
  // a normal print, a developer print (Warning/ConColor), the typed line echo
  struct LogLine {
    std::string text;
    int style = 0;  // 0 print, 1 devprint, 2 the input echo, 3 the description name (255 100 100)
  };
  std::vector<LogLine> log;          // newest last
  std::vector<std::string> history;  // typed lines, oldest first

  void Print(const std::string& s) {
    Push(s, 0);
  }

  // the developer print color (the console panel's DPrint color in the SDK)
  // ConColorMsg(255,100,100): the name line of a variable's description
  void PrintHighlight(const std::string& s) { Push(s, 3); }
  void DevPrint(const std::string& s) {
    Push(s, 1);
  }

 private:
  void Push(const std::string& s, int style) {
    log.push_back(LogLine{s, style});
    if (log.size() > 400) log.erase(log.begin(), log.begin() + 100);
  }

 public:
  void Clear() { log.clear(); }

  void Type(const std::string& s) {
    if (s.empty()) return;
    historyPos_ = -1;
    if (inputSelected) {  // typing replaces the selected entry
      input.clear();
      inputSelected = false;
    }
    for (char c : s)
      if ((unsigned char)c >= 0x20 && c != 0x7f) input += c;
  }

  void Backspace() {
    if (inputSelected) {
      input.clear();
      inputSelected = false;
      return;
    }
    if (input.empty()) return;
    // drop one UTF-8 code point
    size_t p = input.size() - 1;
    while (p > 0 && ((unsigned char)input[p] & 0xC0) == 0x80) p--;
    input.resize(p);
  }

  // the arrows walk the history while it is being walked or the line is empty
  // (CConsolePanel: an empty entry lists the history); typing ends the walk
  bool InHistory() const { return historyPos_ >= 0; }

  // Ctrl+A selects the whole entry; Ctrl+V pastes over the selection (the lines of
  // a multi-line paste join with "; ", the way the console runs them one by one)
  bool inputSelected = false;
  void SelectAll() { inputSelected = !input.empty(); }
  void Paste(const std::string& text) {
    std::string t;
    for (char c : text) {
      if (c == '\r') continue;
      if (c == '\n') { if (!t.empty() && t.back() != ' ') t += "; "; continue; }
      if ((unsigned char)c >= 0x20 && c != 0x7f) t += c;
    }
    while (!t.empty() && (t.back() == ' ' || t.back() == ';')) t.pop_back();  // a trailing line break
    if (inputSelected) input.clear();
    inputSelected = false;
    historyPos_ = -1;
    input += t;
  }

  // the history kept across runs: one line each, the newest last (64 at most)
  void LoadHistory(const std::string& path) {
    std::ifstream in(path);
    history.clear();
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty()) history.push_back(line);
    }
    if (history.size() > 64) history.erase(history.begin(), history.end() - 64);
  }
  void SaveHistory(const std::string& path) const {
    std::ofstream out(path, std::ios::trunc);
    for (const std::string& l : history) out << l << "\n";
  }

  // Up: the previous typed line; Down: the next one, then an empty line
  void HistoryPrev() {
    inputSelected = false;
    if (history.empty()) return;
    if (historyPos_ < 0) historyPos_ = (int)history.size();
    if (historyPos_ > 0) historyPos_--;
    input = history[(size_t)historyPos_];
  }
  void HistoryNext() {
    inputSelected = false;
    if (historyPos_ < 0) return;
    historyPos_++;
    if (historyPos_ >= (int)history.size()) {
      historyPos_ = -1;
      input.clear();
    } else {
      input = history[(size_t)historyPos_];
    }
  }

  // Tab, Source-style: completes the command word, or the argument of the
  // command being typed (the `args` helper supplies the argument values, e.g.
  // the map names for `map`). One match fills it in; several are listed and
  // filled to their common start.
  using ArgCompleter =
      std::function<std::vector<std::string>(const std::string& cmd, const std::string& prefix)>;

  void Complete(const Names& names, const ArgCompleter& args = nullptr) {
    if (!names) return;
    // the word being typed: after the last space (quoted handle not needed now)
    const std::string prefix = input.substr(input.find_last_of(' ') + 1);
    const std::string head = input.substr(0, input.size() - prefix.size());
    std::vector<std::string> matches;
    if (head.empty()) {
      // the command word: the commands and the variables
      for (const std::string& n : names())
        if (n.compare(0, prefix.size(), prefix) == 0) matches.push_back(n);
    } else if (args && !prefix.empty()) {
      // an argument of `head`: the helper's candidates
      std::string cmd0;
      std::vector<std::string> junk;
      ParseLine(head, cmd0, junk);
      for (const std::string& c : args(cmd0, prefix))
        if (c.compare(0, prefix.size(), prefix) == 0) matches.push_back(std::move(c));
    }
    if (matches.empty()) return;
    std::sort(matches.begin(), matches.end());
    matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
    if (matches.size() == 1) {
      input = head + matches[0] + " ";
      return;
    }
    std::string common = matches[0];
    for (const std::string& m : matches) {
      size_t k = 0;
      while (k < common.size() && k < m.size() && common[k] == m[k]) k++;
      common.resize(k);
    }
    input = head + common;
    if (head.empty()) {
      // several commands/variables: like the Source console, a list line
      std::string line;
      for (const std::string& m : matches) line += m + "  ";
      Print(line);
    } else {
      // an argument: the Source console lists the full candidate lines
      for (const std::string& m : matches) Print(head + m);
    }
  }

  // the completion popup's rows for the current input: the commands and the
  // variables whose name starts with the typed word (a real console shows
  // those under the entry); empty keeps the popup hidden
  std::vector<std::string> Completions(const Names& names) const {
    std::vector<std::string> out;
    if (!names) return out;
    const std::string prefix = input.substr(input.find_last_of(' ') + 1);
    if (prefix.empty()) return out;
    for (const std::string& n : names())
      if (n.size() >= prefix.size() && n.compare(0, prefix.size(), prefix) == 0)
        out.push_back(n);
    if (out.size() <= 1) out.clear();  // a single match is no popup yet
    return out;
  }

  // takes the input line for the command buffer: the echo, the history
  std::string SubmitLine() {
    std::string line = input;
    input.clear();
    inputSelected = false;
    historyPos_ = -1;
    Push("] " + line, 2);
    if (!line.empty() && (history.empty() || history.back() != line)) {
      history.push_back(line);
      if (history.size() > 64) history.erase(history.begin());
    }
    return line;
  }

  // runs the input line; returns false when the command asks to quit
  bool Submit(const Handler& handler) {
    std::string line = input;
    input.clear();
    historyPos_ = -1;
    Push("] " + line, 2);  // the typed line's echo (the input style)
    if (!line.empty() && (history.empty() || history.back() != line)) {
      history.push_back(line);
      if (history.size() > 64) history.erase(history.begin());
    }
    std::string cmd;
    std::vector<std::string> args;
    ParseLine(line, cmd, args);
    if (cmd.empty()) return true;
    return Execute(cmd, args, handler);
  }

 private:
  bool Execute(const std::string& cmd, const std::vector<std::string>& args, const Handler& handler) {
    const int r = handler ? handler(cmd, args) : -1;
    if (r == 1) return false;
    if (r == -1) DevPrint("Unknown command \"" + cmd + "\"");
    return true;
  }

  int historyPos_ = -1;
};

// --- keys: the engine's key codes and the Source key names -----------------
// codes: printable ASCII as is, 8/9/13/27/32/127 their ASCII meaning, the rest
// below 512 (keysDown is a 512-slot table). Names as the Source bind command
// spells them (cfg/config_default.cfg: "SHIFT", "MOUSE1", "MWHEELUP", ...).
namespace keys {
constexpr int kUp = 200, kDown = 201, kLeft = 202, kRight = 203;
constexpr int kIns = 277, kHome = 278, kEnd = 279, kPgUp = 280, kPgDn = 281;
constexpr int kF1 = 282;  // F1..F12 = 282..293
constexpr int kPause = 294, kNumLock = 295, kCapsLock = 296, kScrollLock = 297;
constexpr int kShift = 304, kCtrl = 306, kAlt = 308;
constexpr int kMouse1 = 330;  // MOUSE1..MOUSE5 = 330..334
constexpr int kWheelUp = 335, kWheelDown = 336;
constexpr int kKp0 = 340;  // KP_INS.. keypad digits 340..349
}  // namespace keys

// an SDL2 key code (SDL_Keycode) to the engine's code; -1 for keys it lacks
inline int EngineKeyFromSdl(int sym) {
  if (sym >= 0 && sym < 128) return sym;           // ASCII (SDL keeps it)
  if (sym >= 330 && sym <= 336) return sym;         // mouse buttons/wheel (platform)
  const int sc = sym & ~0x40000000;                 // SDLK_SCANCODE_MASK
  if ((sym & 0x40000000) == 0) return -1;
  switch (sc) {
    case 82: return keys::kUp;
    case 81: return keys::kDown;
    case 80: return keys::kLeft;
    case 79: return keys::kRight;
    case 88: return 13;                             // keypad Enter
    case 225: case 229: return keys::kShift;        // L/R shift
    case 224: case 228: return keys::kCtrl;         // L/R ctrl
    case 226: case 230: return keys::kAlt;          // L/R alt
    case 73: return keys::kIns;
    case 74: return keys::kHome;
    case 77: return keys::kEnd;
    case 75: return keys::kPgUp;
    case 78: return keys::kPgDn;
    case 72: return keys::kPause;
    case 83: return keys::kNumLock;
    case 57: return keys::kCapsLock;
    case 71: return keys::kScrollLock;
    default: break;
  }
  if (sc >= 58 && sc <= 69) return keys::kF1 + (sc - 58);  // F1..F12
  if (sc >= 89 && sc <= 98) return keys::kKp0 + (sc == 98 ? 0 : sc - 88);  // keypad 1..9, 0
  return -1;
}

inline std::string KeyName(int key) {
  switch (key) {
    case 27: return "ESCAPE";
    case 13: return "ENTER";
    case 9: return "TAB";
    case 8: return "BACKSPACE";
    case 32: return "SPACE";
    case 127: return "DEL";
    case ';': return "SEMICOLON";
    case '"': return "\"";
    case keys::kUp: return "UPARROW";
    case keys::kDown: return "DOWNARROW";
    case keys::kLeft: return "LEFTARROW";
    case keys::kRight: return "RIGHTARROW";
    case keys::kIns: return "INS";
    case keys::kHome: return "HOME";
    case keys::kEnd: return "END";
    case keys::kPgUp: return "PGUP";
    case keys::kPgDn: return "PGDN";
    case keys::kPause: return "PAUSE";
    case keys::kNumLock: return "NUMLOCK";
    case keys::kCapsLock: return "CAPSLOCK";
    case keys::kScrollLock: return "SCROLLLOCK";
    case keys::kShift: return "SHIFT";
    case keys::kCtrl: return "CTRL";
    case keys::kAlt: return "ALT";
    case keys::kWheelUp: return "MWHEELUP";
    case keys::kWheelDown: return "MWHEELDOWN";
    default: break;
  }
  if (key >= keys::kF1 && key < keys::kF1 + 12) return "F" + std::to_string(key - keys::kF1 + 1);
  if (key >= keys::kMouse1 && key < keys::kMouse1 + 5) return "MOUSE" + std::to_string(key - keys::kMouse1 + 1);
  if (key >= keys::kKp0 && key < keys::kKp0 + 10) {
    static const char* kp[10] = {"KP_INS", "KP_END", "KP_DOWNARROW", "KP_PGDN", "KP_LEFTARROW",
                                 "KP_5", "KP_RIGHTARROW", "KP_HOME", "KP_UPARROW", "KP_PGUP"};
    return kp[key - keys::kKp0];
  }
  if (key > 32 && key < 127) return std::string(1, (char)key);
  return {};
}

inline int KeyFromName(const std::string& name) {
  std::string n;
  for (char c : name) n.push_back((char)std::toupper((unsigned char)c));
  if (n.size() == 1 && n[0] > 32 && n[0] < 127)
    return (n[0] >= 'A' && n[0] <= 'Z') ? n[0] - 'A' + 'a' : n[0];
  // the names Source accepts besides the canonical ones
  if (n == "ESC") return 27;
  if (n == "RETURN" || n == "KP_ENTER") return 13;
  if (n == "SPACEBAR") return 32;
  if (n == "DELETE") return 127;
  if (n == "UP") return keys::kUp;
  if (n == "DOWN") return keys::kDown;
  if (n == "LEFT") return keys::kLeft;
  if (n == "RIGHT") return keys::kRight;
  if (n == "LSHIFT" || n == "RSHIFT") return keys::kShift;
  if (n == "LCTRL" || n == "RCTRL") return keys::kCtrl;
  if (n == "LALT" || n == "RALT") return keys::kAlt;
  for (int k = 1; k < 512; k++) {
    const std::string kn = KeyName(k);
    if (!kn.empty() && kn == n) return k;
  }
  return -1;
}

// source-style key bindings: bind <key> <command...>, unbind, unbindall.
// The bindings are executed on the key press while playing.
class KeyBinds {
 public:
  void Bind(int key, const std::string& command) { map_[key] = command; }
  bool Unbind(int key) { return map_.erase(key) != 0; }
  void UnbindAll() { map_.clear(); }

  const std::map<int, std::string>& All() const { return map_; }

  // the command text bound to the key, or an empty string
  const std::string* Find(int key) const {
    auto it = map_.find(key);
    return it == map_.end() ? nullptr : &it->second;
  }

  // "DisplayName <key> <command>" lines, sorted by key name
  std::vector<std::string> List() const {
    std::vector<std::pair<std::string, std::pair<int, std::string>>> rows;
    for (const auto& kv : map_) {
      std::string n = KeyName(kv.first);
      if (n.empty()) continue;
      rows.push_back({n, {kv.first, kv.second}});
    }
    std::sort(rows.begin(), rows.end());
    std::vector<std::string> out;
    for (const auto& r : rows) out.push_back(r.first + " \"" + r.second.second + "\"");
    return out;
  }

  // `bind "<key>" "<command>"` lines for the config file (no command, no line)
  std::vector<std::string> ConfigLines() const {
    std::vector<std::string> lines;
    for (const auto& kv : map_) {
      const std::string n = KeyName(kv.first);
      if (n.empty() || kv.second.empty()) continue;
      lines.push_back("bind \"" + n + "\" \"" + kv.second + "\"");
    }
    std::sort(lines.begin(), lines.end());
    return lines;
  }

 private:
  std::map<int, std::string> map_;
};

}  // namespace xs::demo
