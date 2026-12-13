// xsource: KeyValues text parser (see keyvalues.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/keyvalues.hpp"

#include <cctype>
#include <deque>

namespace xs::kv {

namespace {

enum class Tok { Str, Ident, Open, Close, End };

struct Token {
  Tok kind = Tok::End;
  std::string text;
};

class Lexer {
 public:
  explicit Lexer(const std::string& s) : s_(s) {}

  // returns the next token, or false with *err on a malformed string
  bool Next(Token& t, std::string* err) {
    if (!returned_.empty()) {
      t = returned_.front();
      returned_.pop_front();
      return true;
    }
    if (havePeek_) {
      t = peek_;
      havePeek_ = false;
      return true;
    }
    return Read(t, err);
  }
  bool Peek(Token& t, std::string* err) {
    if (!havePeek_) {
      if (!returned_.empty()) {
        t = returned_.front();
        return true;
      }
      if (!Read(peek_, err)) return false;
      havePeek_ = true;
    }
    t = peek_;
    return true;
  }
  // drops the buffered peek (only when the caller keeps the token); the
  // queue of unread tokens is not touched
  void Unpeek() { havePeek_ = false; }
  // pushes a token back so that Next() returns it first
  void Unread(const Token& t) { returned_.push_back(t); }


 private:
  bool Read(Token& t, std::string* err) {
    SkipSpaceAndComments();
    t = Token{};
    if (pos_ >= s_.size()) {
      t.kind = Tok::End;
      return true;
    }
    char c = s_[pos_];
    if (c == '{') { pos_++; t.kind = Tok::Open; return true; }
    if (c == '}') { pos_++; t.kind = Tok::Close; return true; }
    if (c == '"') {
      pos_++;
      t.kind = Tok::Str;
      while (true) {
        if (pos_ >= s_.size()) {
          if (err) *err = "unterminated quoted string";
          return false;
        }
        char ch = s_[pos_++];
        if (ch == '"') break;
        if (ch == '\\' && pos_ < s_.size()) {
          char e = s_[pos_++];
          // only \" and \\ are escapes: "cable\new" stays a path separator
          if (e == '"' || e == '\\') {
            t.text.push_back(e);
          } else {
            t.text.push_back('\\');
            t.text.push_back(e);
          }
        } else {
          t.text.push_back(ch);
        }
      }
      return true;
    }
    // unquoted token: up to whitespace or a structural character
    t.kind = Tok::Ident;
    while (pos_ < s_.size()) {
      char ch = s_[pos_];
      if (std::isspace((unsigned char)ch) || ch == '{' || ch == '}' || ch == '"') break;
      t.text.push_back(ch);
      pos_++;
    }
    return true;
  }

  void SkipSpaceAndComments() {
    while (pos_ < s_.size()) {
      char c = s_[pos_];
      if (std::isspace((unsigned char)c)) {
        pos_++;
      } else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {
        while (pos_ < s_.size() && s_[pos_] != '\n') pos_++;
      } else {
        break;
      }
    }
  }

  const std::string& s_;
  size_t pos_ = 0;
  std::deque<Token> returned_;
  Token peek_;
  bool havePeek_ = false;
};

// entries until End (top level) or Close (inside a block)
bool ParseEntries(Lexer& lx, std::vector<Node>& out, bool inBlock, std::string* err) {
  while (true) {
    Token t;
    if (!lx.Next(t, err)) return false;
    if (t.kind == Tok::End) {
      // like the engine's KeyValues loader, end of file closes open blocks
      // (some shipped VMTs are missing a brace at the very end)
      return true;
    }
    if (t.kind == Tok::Close) {
      if (!inBlock) {
        if (err) *err = "unexpected '}'";
        return false;
      }
      return true;
    }
    if (t.kind == Tok::Open) {
      if (err) *err = "'{' without a key";
      return false;
    }

    Node node;
    node.key = t.text;
    // conditional tags right after the key: the blocks of the shipped res
    // files ("HudHealth [!$DECK] {")
    while (true) {
      Token tag;
      if (!lx.Peek(tag, err)) return false;
      if (tag.kind != Tok::Ident || tag.text.empty() || tag.text[0] != '[') break;
      lx.Next(tag, err);
      node.tags.push_back(tag.text);
    }
    Token v;
    if (!lx.Peek(v, err)) return false;
    if (v.kind == Tok::Open) {
      lx.Next(v, err);  // consume '{'
      node.isBlock = true;
      if (!ParseEntries(lx, node.children, true, err)) return false;
    } else if (v.kind == Tok::Str || v.kind == Tok::Ident) {
      lx.Next(v, err);
      node.value = v.text;
      // conditional tags like [$X360] may follow a value; keep them: the res
      // readers gate the entry by these ("wide" "f10" [$WIN32])
      std::vector<Token> tags;
      while (true) {
        Token tag;
        if (!lx.Peek(tag, err)) return false;
        if (tag.kind != Tok::Ident || tag.text.empty() || tag.text[0] != '[') break;
        lx.Next(tag, err);
        tags.push_back(tag);
      }
      for (const Token& tag : tags) node.tags.push_back(tag.text);
      // a standalone header ("Resource/HudLayout.res" as a bare quoted line)
      // followed by a block: the consumed "value" is really the next block's
      // key; put the value and its tags back for the next iteration
      Token t2;
      if (!lx.Peek(t2, err)) return false;
      if (t2.kind == Tok::Open) {
        lx.Unpeek();
        lx.Unread(v);
        for (const Token& tag : tags) lx.Unread(tag);
        lx.Unread(t2);
        node.value.clear();  // a standalone key with no value remains
        node.tags.clear();   // the tags re-attach to the real head key
      }
    } else {
      if (err) *err = "key without value: " + node.key;
      return false;
    }
    out.push_back(std::move(node));
  }
}

}  // namespace

bool Parse(const std::string& text, std::vector<Node>& out, std::string* err) {
  out.clear();
  Lexer lx(text);
  return ParseEntries(lx, out, false, err);
}

const Node* Find(const std::vector<Node>& nodes, const std::string& key) {
  const std::string want = ToLower(key);
  for (const Node& n : nodes)
    if (ToLower(n.key) == want) return &n;
  return nullptr;
}

std::string ToLower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
  return s;
}

}  // namespace xs::kv
