// xsource: KeyValues text parser (the "key value / key { ... }" format used by
// VMT material files and most Source config files). Written from the public
// format description. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <string>
#include <vector>

namespace xs::kv {

struct Node {
  std::string key;
  std::string value;             // leaf value; empty for blocks
  bool isBlock = false;
  std::vector<Node> children;    // block contents
  // conditional tags of the entry, verbatim with the brackets ("[$X360]",
  // "[!$DECK]"): after the key of a block, or after a leaf's value. Conditions
  // gate the entry against a set of defined symbols (see condition checks).
  std::vector<std::string> tags;
};

// Parses a whole document into top-level entries. Quoted strings support the
// escapes \" and \\ only (other backslashes are literal: VMT paths use them),
// unquoted tokens, // line comments, and trailing [tags]
// such as [$X360] (ignored). On failure returns false with *err set.
bool Parse(const std::string& text, std::vector<Node>& out, std::string* err = nullptr);

// first entry with this key (case-insensitive), or nullptr
const Node* Find(const std::vector<Node>& nodes, const std::string& key);

std::string ToLower(std::string s);

}  // namespace xs::kv
