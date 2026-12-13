// xsource: VMT parsing (see vmt.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/vmt.hpp"

#include <cstdlib>

#include "xsource/keyvalues.hpp"

namespace xs::vmt {

bool Material::Has(const std::string& key) const {
  return params.count(kv::ToLower(key)) != 0;
}

std::string Material::Get(const std::string& key, const std::string& def) const {
  auto it = params.find(kv::ToLower(key));
  return it == params.end() ? def : it->second;
}

namespace {
// a DirectX-level condition block of a material (">=dx90_20b", "<dx90", ">dx80",
// "<=dx81"): Source's material system applies the block's keys when the running
// level matches. XSource renders as the top DX9 level (dx95, which is above
// dx90_20b), so ">=dx90_20b" applies and "<dx90_20b" does not. The level of
// "dxNN" is NN, with "_20b" half a step more.
bool DxConditionHolds(const std::string& key, bool* isCondition) {
  *isCondition = false;
  size_t i = 0;
  std::string op;
  while (i < key.size() && (key[i] == '>' || key[i] == '<' || key[i] == '=')) op.push_back(key[i++]);
  if (op.empty() || key.compare(i, 2, "dx") != 0) return false;
  *isCondition = true;
  float level = (float)std::atof(key.c_str() + i + 2);
  if (key.find("_20b", i) != std::string::npos) level += 0.5f;
  const float ours = 95.f;
  if (op == ">=") return ours >= level;
  if (op == "<=") return ours <= level;
  if (op == ">") return ours > level;
  if (op == "<") return ours < level;
  return ours == level;
}

// copies the leaf values of a block into params; the DX-level condition blocks
// that hold are applied in order, other nested blocks are skipped
void CollectLeaves(const std::vector<kv::Node>& nodes, Material& m) {
  for (const kv::Node& n : nodes) {
    if (n.isBlock) {
      const std::string key = kv::ToLower(n.key);
      if (key == "proxies") m.hasProxies = true;
      bool isCondition = false;
      if (DxConditionHolds(key, &isCondition) && isCondition) CollectLeaves(n.children, m);
      continue;
    }
    m.params[kv::ToLower(n.key)] = n.value;  // later keys override earlier ones
  }
}
}  // namespace

bool Parse(const std::string& text, Material& out, std::string* err) {
  out = Material{};
  std::vector<kv::Node> top;
  if (!kv::Parse(text, top, err)) return false;
  if (top.size() != 1 || !top[0].isBlock) {
    if (err) *err = "VMT must contain exactly one shader block";
    return false;
  }
  const kv::Node& root = top[0];
  out.shader = root.key;
  if (kv::ToLower(root.key) == "patch") {
    out.isPatch = true;
    if (const kv::Node* inc = kv::Find(root.children, "include")) out.patchInclude = inc->value;
    const kv::Node* rep = kv::Find(root.children, "replace");
    if (!rep || !rep->isBlock) {
      if (err) *err = "patch material without a replace block";
      return false;
    }
    CollectLeaves(rep->children, out);
  } else {
    CollectLeaves(root.children, out);
  }
  return true;
}

}  // namespace xs::vmt
