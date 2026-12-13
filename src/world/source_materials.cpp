// xsource: Source material resolver (see source_materials.hpp). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/source_materials.hpp"

#include "xsource/vtf.hpp"

namespace xs::source {

namespace {
constexpr int kMaxPatchDepth = 8;

// "BRICK\\Wall" -> "materials/brick/wall.vmt" style path for the file system
std::string MaterialPath(const std::string& name, const char* ext) {
  std::string n = vpk::NormalizePath(name);
  if (n.compare(0, 10, "materials/") != 0) n = "materials/" + n;
  const std::string e = ext;
  if (n.size() >= e.size() && n.compare(n.size() - e.size(), e.size(), e) == 0)
    n.resize(n.size() - e.size());
  return n + e;
}
}  // namespace

bool MaterialResolver::OpenGame(const std::string& gameDir, std::string* err) {
  return fs_.OpenGame(gameDir, err);
}

bool MaterialResolver::AddEmbeddedPak(std::vector<uint8_t> zipBytes, std::string* err) {
  return fs_.AddEmbeddedPak(std::move(zipBytes), err);
}

bool MaterialResolver::LoadMaterialFile(const std::string& vmtPath, vmt::Material& out,
                                        int depth, std::string* err) const {
  if (depth > kMaxPatchDepth) {
    if (err) *err = "patch include chain too deep";
    return false;
  }
  std::vector<uint8_t> data;
  if (!fs_.ReadFile(vmtPath, data, err)) return false;
  vmt::Material m;
  std::string text(data.begin(), data.end());
  std::string perr;
  if (!vmt::Parse(text, m, &perr)) {
    if (err) *err = vmtPath + ": " + perr;
    return false;
  }
  if (m.isPatch) {
    // included material first, then the patch's replace block overrides it
    vmt::Material base;
    if (!LoadMaterialFile(MaterialPath(m.patchInclude, ""), base, depth + 1, err)) return false;
    for (const auto& kv : m.params) base.params[kv.first] = kv.second;
    base.hasProxies = base.hasProxies || m.hasProxies;
    base.isPatch = false;
    m = std::move(base);
  }
  out = std::move(m);
  return true;
}

bool MaterialResolver::LoadMaterial(const std::string& materialName, vmt::Material& out,
                                    std::string* err) const {
  return LoadMaterialFile(MaterialPath(materialName, ".vmt"), out, 0, err);
}

bool MaterialResolver::LoadTexture(const std::string& materialName, ImageRgba& out,
                                   std::string* err) const {
  vmt::Material m;
  if (!LoadMaterial(materialName, m, err)) return false;
  std::string base = m.Get("$basetexture");
  if (base.empty()) {
    // EyeRefract (the vortigaunt eyes) has no $basetexture: its visible
    // albedo is $iris, and $corneatexture is the clear cornea. Source draws
    // these through the eye shader; decoding the iris keeps the model from
    // falling back to the checkerboard.
    base = m.Get("$iris");
    if (base.empty()) base = m.Get("$corneatexture");
  }
  if (base.empty()) {
    if (err) *err = "material has no $basetexture: " + materialName;
    return false;
  }
  std::vector<uint8_t> data;
  if (!fs_.ReadFile(MaterialPath(base, ".vtf"), data, err)) return false;
  vtf::Info info;
  if (!vtf::ParseHeader(data.data(), data.size(), info, err)) return false;
  return vtf::DecodeHighResMip(data.data(), data.size(), info, 0, 0, 0, out, err);
}

}  // namespace xs::source
