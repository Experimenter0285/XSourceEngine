// xsource: collision of a box with the world brushes (Source). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <vector>
#include <cstdint>

#include "xsource/xworld.hpp"

namespace xs::collision {

struct TraceResult {
  float fraction = 1.f;     // 0..1 along start -> end; 1 = no hit
  Vec3 endPos;              // start + fraction * (end - start)
  Vec3 planeNormal;         // surface normal at the hit (zero if none)
  bool startSolid = false;  // the start point is inside solid
  bool hit = false;
  int32_t texinfo = -1;     // the hit surface's texinfo (a brush side or terrain), -1 unknown
};

// Trace a box (mins..maxs relative to the origin) from a to b against the world
// brushes whose contents intersect `solidMask` (solid and player-clip by default).
constexpr uint32_t kContentsSolidSource = 0x1;
constexpr uint32_t kContentsWater = 0x20;
constexpr uint32_t kContentsPlayerClip = 0x10000;

// Returns the contents mask of the convex brush containing point, or 0. A point
// on a plane is considered inside (Source's point-contents boundary behavior).
uint32_t PointContents(const XWorld& world, const Vec3& point);

// the corner points of a brush: the meeting points of three of its planes that
// lie inside all the others (the convex solid's vertices, for physics hulls)
std::vector<Vec3> BrushPoints(const XWorld& world, const Brush& brush);

// bruteForce: every brush is tested, no accel grid (for small worlds that change
// every frame, such as the dynamic props; the grid cache is for the map)
TraceResult TraceBoxBrushes(const XWorld& world, const Vec3& mins, const Vec3& maxs,
                            const Vec3& a, const Vec3& b,
                            uint32_t solidMask = kContentsSolidSource | kContentsPlayerClip,
                            bool bruteForce = false,
                            bool anyHit = false);  // boolean occlusion: stop at the first hit

}  // namespace xs::collision
