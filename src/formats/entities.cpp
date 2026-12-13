// xsource: entity block parser implementation
// Written from scratch. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/entities.hpp"

namespace xs {

namespace {

bool SkipWhitespace(const std::string& t, size_t& i) {
  while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n')) i++;
  return i < t.size();
}

bool IsOpenBrace(const std::string& t, size_t& i) {
  SkipWhitespace(t, i);
  if (i < t.size() && t[i] == '{') { i++; return true; }
  return false;
}

bool IsCloseBrace(const std::string& t, size_t& i) {
  SkipWhitespace(t, i);
  if (i < t.size() && t[i] == '}') { i++; return true; }
  return false;
}

// read a quoted string (handles \" \\ \n \t escapes; Source-style)
bool ReadQuoted(const std::string& t, size_t& i, std::string& out) {
  SkipWhitespace(t, i);
  if (i >= t.size() || t[i] != '"') return false;
  i++;
  out.clear();
  while (i < t.size() && t[i] != '"') {
    if (t[i] == '\\' && i + 1 < t.size()) {
      char c = t[i + 1];
      switch (c) {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'r': out.push_back('\r'); break;
        case '\\': out.push_back('\\'); break;
        case '"': out.push_back('"'); break;
        default: out.push_back('\\'); out.push_back(c); break;
      }
      i += 2;
    } else {
      out.push_back(t[i++]);
    }
  }
  if (i >= t.size()) return false; // unterminated
  i++; // closing quote
  return true;
}

} // namespace

std::vector<Entity> ParseEntityBlock(const std::string& text) {
  std::vector<Entity> out;
  size_t i = 0;
  while (IsOpenBrace(text, i)) {
    Entity e;
    for (;;) {
      std::string key, value;
      if (IsCloseBrace(text, i)) break;
      if (!ReadQuoted(text, i, key)) break;
      if (!ReadQuoted(text, i, value)) break;
      e.pairs.push_back({key, value});
    }
    if (!e.pairs.empty()) out.push_back(std::move(e));
  }
  return out;
}

} // namespace xs
