// xsource: surfaceproperties loading, see phys_surfaces.hpp.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include "xsource/phys_surfaces.hpp"

#include <cstdlib>
#include <vector>

#include "xsource/keyvalues.hpp"

namespace xs::phys {

int ParseSurfaceProperties(const std::string& text, IPhysicsSurfaceProps& props) {
  std::vector<kv::Node> top;
  if (!kv::Parse(text, top)) return 0;
  int n = 0;
  for (const kv::Node& e : top) {
    if (!e.isBlock) continue;
    const int existing = props.GetSurfaceIndex(e.key.c_str());
    SurfaceData d = props.GetSurfaceData(existing >= 0 ? existing : 0);  // "default" (index 0)
    for (const kv::Node& k : e.children)
      if (!k.isBlock && kv::ToLower(k.key) == "base") {
        const int b = props.GetSurfaceIndex(k.value.c_str());
        if (b >= 0) d = props.GetSurfaceData(b);
      }
    for (const kv::Node& k : e.children) {
      if (k.isBlock) continue;
      const std::string key = kv::ToLower(k.key);
      const float f = (float)std::atof(k.value.c_str());
      if (key == "friction") d.friction = f;
      else if (key == "elasticity") d.restitution = f;
      else if (key == "density") d.density = f;
      else if (key == "dampening") d.dampening = f;
      else if (key == "audiohardnessfactor") d.hardnessFactor = f;
      else if (key == "impacthardthreshold") d.hardThreshold = f;
      else if (key == "audiohardminvelocity") d.hardVelocityThreshold = f;
      else if (key == "stepleft") d.stepLeft = k.value;
      else if (key == "stepright") d.stepRight = k.value;
      else if (key == "impactsoft") d.impactSoft = k.value;
      else if (key == "impacthard") d.impactHard = k.value;
      else if (key == "scrapesmooth") d.scrapeSmooth = k.value;
      else if (key == "scraperough") d.scrapeRough = k.value;
    }
    d.name = e.key;
    if (existing >= 0) props.ReplaceSurface(existing, d);
    else props.RegisterSurface(e.key.c_str(), d);
    n++;
  }
  return n;
}

int LoadSurfaceProperties(const source::GameFileSystem& fs, IPhysicsSurfaceProps& props) {
  std::vector<std::string> files;
  std::vector<uint8_t> b;
  if (fs.ReadFile("scripts/surfaceproperties_manifest.txt", b)) {
    std::vector<kv::Node> top;
    if (kv::Parse(std::string(b.begin(), b.end()), top))
      for (const kv::Node& m : top)
        for (const kv::Node& f : m.children)
          if (!f.isBlock && kv::ToLower(f.key) == "file") files.push_back(f.value);
  }
  if (files.empty()) files.push_back("scripts/surfaceproperties.txt");
  int n = 0;
  for (const std::string& path : files)
    if (fs.ReadFile(path, b)) n += ParseSurfaceProperties(std::string(b.begin(), b.end()), props);
  return n;
}

}  // namespace xs::phys
