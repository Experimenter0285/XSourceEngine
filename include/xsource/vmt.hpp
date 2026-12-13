// xsource: VMT material description (P4 stage 4) on top of the KeyValues parser.
// Reads the shader name and its parameters; shader semantics live elsewhere.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <map>
#include <string>

namespace xs::vmt {

struct Material {
  std::string shader;                          // root key, e.g. LightmappedGeneric
  std::map<std::string, std::string> params;   // lowercase keys -> raw values
  bool hasProxies = false;                     // a "Proxies" block was present (skipped)
  bool isPatch = false;                        // shader is "patch"
  std::string patchInclude;                    // patch: material to include first

  bool Has(const std::string& key) const;
  std::string Get(const std::string& key, const std::string& def = "") const;
};

// Parses VMT text. For "patch" materials the replace block provides the
// parameters and the include path is kept in patchInclude.
bool Parse(const std::string& text, Material& out, std::string* err = nullptr);

}  // namespace xs::vmt
