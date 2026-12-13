// xsource: the game's surface materials (scripts/surfaceproperties_manifest.txt
// and the files it lists) loaded into the physics surface registry, as Source's
// physprops does: "base" copies an earlier entry, the keys then override it;
// an entry seen again replaces the values of the first.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <string>

#include "xsource/physics.hpp"
#include "xsource/source_fs.hpp"

namespace xs::phys {

// parses one surfaceproperties text into the registry; returns the entries read
int ParseSurfaceProperties(const std::string& text, IPhysicsSurfaceProps& props);
// the manifest's files (or scripts/surfaceproperties.txt); returns the entries read
int LoadSurfaceProperties(const source::GameFileSystem& fs, IPhysicsSurfaceProps& props);

}  // namespace xs::phys
