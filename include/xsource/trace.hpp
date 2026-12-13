// xsource: seed tracing API (full leaf/hull tracing arrives in P2)
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include "xsource/xworld.hpp"

namespace xs {

struct RayHit {
  uint32_t faceIndex = 0;
  float distance = 0.f;
};

bool RayFacesHit(const XWorld& world, const Vec3& origin, const Vec3& dir,
                 uint32_t firstFace, uint32_t numFaces, RayHit& out);
bool RayHitsWorld(const XWorld& world, const Vec3& origin, const Vec3& dir, RayHit& out);

} // namespace xs
