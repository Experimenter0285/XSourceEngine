// xsource: displacements (Source terrain). A displacement face is a grid of points
// over the face's four corners, each pushed out along its own offset. The grid
// layout and the split of each cell into triangles follow Source (checked against
// the SDK's displacement builder; the code is ours): point i*n+j is step i along
// the edge P0->P1 and step j from it towards the edge P3->P2, P0 being the corner
// nearest the start position; a cell whose first point index is odd is split from
// its second point to its third, an even one from the first point to the fourth.
// Collision: each triangle goes into the triangle soup (`dispTris`) the box trace
// tests; drawing (the demo) uses the same grid, so the two always agree.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cmath>

#include "xsource/xworld.hpp"

namespace xs {

namespace {

Vec3 Lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

}  // namespace

bool BuildDispGrid(const XWorld& w, size_t fi, DispGrid& out) {
  if (fi >= w.faces.size()) return false;
  const Face& f = w.faces[fi];
  if (f.dispinfo < 0 || (size_t)f.dispinfo >= w.dispInfos.size() || f.verts.size() != 4)
    return false;
  const DispInfo& di = w.dispInfos[(size_t)f.dispinfo];
  if (di.power < 2 || di.power > 4) return false;
  const int n = (1 << di.power) + 1;
  const size_t count = (size_t)n * (size_t)n;
  if (di.vertStart < 0 || (size_t)di.vertStart + count > w.dispVerts.size()) return false;

  // the corners in the face's winding, rotated so P0 is nearest the start position
  Vec3 c[4];
  for (int k = 0; k < 4; k++) c[k] = w.vertices[f.verts[(size_t)k]];
  int k0 = 0;
  float best = 1e30f;
  for (int k = 0; k < 4; k++) {
    const Vec3 d = c[k] - di.startPosition;
    const float dist2 = d.Dot(d);
    if (dist2 < best) {
      best = dist2;
      k0 = k;
    }
  }
  out.n = n;
  for (int k = 0; k < 4; k++) out.corners[k] = c[(k0 + k) % 4];
  const Vec3 &P0 = out.corners[0], &P1 = out.corners[1], &P2 = out.corners[2], &P3 = out.corners[3];
  out.pos.resize(count);
  out.flat.resize(count);
  const float step = 1.f / (float)(n - 1);
  for (int i = 0; i < n; i++) {
    const Vec3 a = Lerp(P0, P1, (float)i * step);  // on the edge P0 -> P1
    const Vec3 b = Lerp(P3, P2, (float)i * step);  // on the opposite edge P3 -> P2
    for (int j = 0; j < n; j++) {
      const size_t k = (size_t)i * n + j;
      const DispVert& dv = w.dispVerts[(size_t)di.vertStart + k];
      out.flat[k] = Lerp(a, b, (float)j * step);
      out.pos[k] = out.flat[k] + dv.vec * dv.dist;
    }
  }
  return true;
}

void DispGridTriangles(int n, std::vector<uint32_t>& out) {
  out.clear();
  for (int iv = 0; iv + 1 < n; iv++) {
    for (int iu = 0; iu + 1 < n; iu++) {
      const uint32_t k = (uint32_t)(iv * n + iu), w = (uint32_t)n;
      if (k % 2 == 1) {  // split from the second point to the third
        const uint32_t t[6] = {k, k + w, k + 1, k + 1, k + w, k + w + 1};
        out.insert(out.end(), t, t + 6);
      } else {           // split from the first point to the fourth
        const uint32_t t[6] = {k, k + w, k + w + 1, k, k + w + 1, k + 1};
        out.insert(out.end(), t, t + 6);
      }
    }
  }
}

void AddDisplacementCollision(XWorld& w) {
  DispGrid grid;
  std::vector<uint32_t> tris;
  for (size_t fi = 0; fi < w.faces.size(); fi++) {
    if (!BuildDispGrid(w, fi, grid)) continue;
    // the air side: the face's own normal (the displacement is built on that side)
    const Face& f = w.faces[fi];
    Vec3 out(0.f, 0.f, 1.f);
    if (f.planeIndex >= 0 && (size_t)f.planeIndex < w.planes.size()) {
      const Vec3& pn = w.planes[(size_t)f.planeIndex].normal;
      out = f.flipped ? pn * -1.f : pn;
    }
    DispGridTriangles(grid.n, tris);
    for (size_t t = 0; t + 2 < tris.size(); t += 3) {
      DispTri d;
      d.v[0] = grid.pos[tris[t]];
      d.v[1] = grid.pos[tris[t + 1]];
      d.v[2] = grid.pos[tris[t + 2]];
      d.out = out;
      d.texinfo = f.texinfo;  // the surface the step sounds read
      w.dispTris.push_back(d);
    }
  }
}

}  // namespace xs
