// xsource: collision of static props. A solid prop's model collision (.phy, its
// convex pieces) is placed in the world as brushes, so the box trace that the
// player uses collides with props like with the map's own brushes. A prop marked
// "bounding box" solid gets its model's box, turned with the prop.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <vector>

#include "xsource/source_fs.hpp"
#include "xsource/static_props.hpp"
#include "xsource/xworld.hpp"

namespace xs {

struct PropCollisionStats {
  int props = 0;      // props that got collision
  int pieces = 0;     // convex pieces (brushes) added
  int boxes = 0;      // props that got their bounding box
  int notSolid = 0;   // props marked not solid
  int failed = 0;     // solid props whose model could not be read
};

void AddStaticPropCollision(XWorld& world, const std::vector<StaticProp>& props,
                            const source::GameFileSystem& fs, PropCollisionStats* stats = nullptr);

// adds one convex solid (points with their surface triangles) as a brush
void AddConvexBrush(XWorld& world, const std::vector<Vec3>& points, const std::vector<uint32_t>& tris);

}  // namespace xs
