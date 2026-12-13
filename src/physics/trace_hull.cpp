// xsource: seed tracing helpers (ray vs face, Moller-Trumbore)
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
// The full hull/leaf trace arrives with the core trace stage (P2);
// this module already answers "does the ray hit world geometry" per face.
#include "xsource/trace.hpp"

namespace xs {

namespace {
bool RayTri(const Vec3& o, const Vec3& d, const Vec3& v0, const Vec3& v1,
            const Vec3& v2, float& tOut, float epsilon) {
  Vec3 e1 = v1 - v0, e2 = v2 - v0;
  Vec3 p = d.Cross(e2);
  float det = e1.Dot(p);
  if (det > -epsilon && det < epsilon) return false;
  float inv = 1.f / det;
  Vec3 s = o - v0;
  float u = s.Dot(p) * inv;
  if (u < 0.f || u > 1.f) return false;
  Vec3 q = s.Cross(e1);
  float v = d.Dot(q) * inv;
  if (v < 0.f || u + v > 1.f) return false;
  float t = e2.Dot(q) * inv;
  if (t < epsilon) return false;
  tOut = t;
  return true;
}
} // namespace

bool RayFacesHit(const XWorld& world, const Vec3& origin, const Vec3& dir,
                 uint32_t firstFace, uint32_t numFaces, RayHit& out) {
  bool hit = false;
  float bestT = 0.f;
  for (uint32_t fi = firstFace; fi < firstFace + numFaces && fi < world.faces.size(); fi++) {
    const Face& f = world.faces[fi];
    if (f.verts.size() < 3) continue;
    const Vec3& v0 = world.vertices[f.verts[0]];
    for (size_t i = 1; i + 1 < f.verts.size(); i++) {
      const Vec3& v1 = world.vertices[f.verts[i]];
      const Vec3& v2 = world.vertices[f.verts[i + 1]];
      float t;
      if (RayTri(origin, dir, v0, v1, v2, t, 1e-6f)) {
        if (!hit || t < bestT) {
          hit = true;
          bestT = t;
          out.faceIndex = fi;
          out.distance = t;
        }
      }
    }
  }
  return hit;
}

bool RayHitsWorld(const XWorld& world, const Vec3& origin, const Vec3& dir, RayHit& out) {
  if (world.models.empty()) return false;
  const BspModel& m = world.models[0];
  return RayFacesHit(world, origin, dir, (uint32_t)m.firstFace, (uint32_t)m.numFaces, out);
}

} // namespace xs
