// xsource: minimal math for BSP loading (vec3, bbox)
// Written from scratch for XSource. SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cmath>
#include <cstdint>

namespace xs {

struct Vec3 {
  float x = 0.f, y = 0.f, z = 0.f;
  Vec3() = default;
  Vec3(float a, float b, float c) : x(a), y(b), z(c) {}
  Vec3 operator-(const Vec3& o) const { return Vec3(x - o.x, y - o.y, z - o.z); }
  Vec3 operator+(const Vec3& o) const { return Vec3(x + o.x, y + o.y, z + o.z); }
  Vec3 operator*(float s) const { return Vec3(x * s, y * s, z * s); }
  float Dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
  Vec3 Cross(const Vec3& o) const {
    return Vec3(y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x);
  }
  float Length() const { return std::sqrt(Dot(*this)); }
  Vec3 Negate() const { return Vec3(-x, -y, -z); }
};

struct BBox {
  Vec3 mins;
  Vec3 maxs;
};

// column-major 4x4 (OpenGL-friendly upload order)
struct Mat4 {
  float m[16] = {0.f};

  static Mat4 Identity() {
    Mat4 r;
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.f;
    return r;
  }
  static Mat4 Perspective(float fovYDeg, float aspect, float zNear, float zFar) {
    Mat4 r;
    float f = 1.f / std::tan(fovYDeg /*deg*/ * 3.14159265f / 180.f * 0.5f);
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = (zFar + zNear) / (zNear - zFar);
    r.m[11] = -1.f;
    r.m[14] = 2.f * zFar * zNear / (zNear - zFar);
    return r;
  }
  static Mat4 Translate(float x, float y, float z) {
    Mat4 r = Identity();
    r.m[12] = x;
    r.m[13] = y;
    r.m[14] = z;
    return r;
  }
  static Mat4 Scale(float s) {
    Mat4 r = Identity();
    r.m[0] = r.m[5] = r.m[10] = s;
    return r;
  }
  // right-handed, Up can be arbitrary (we use +z as world up)
  static Mat4 LookAt(const Vec3& eye, const Vec3& center, const Vec3& up) {
    Vec3 f = (center - eye);
    float len = f.Length();
    if (len < 1e-6f) f = Vec3(0, 0, -1);
    else f = f * (1.f / len);
    Vec3 s = f.Cross(up); // right
    if (s.Length() < 1e-6f) s = Vec3(1, 0, 0);
    else { float sl = s.Length(); s = s * (1.f / sl); }
    Vec3 u = s.Cross(f);
    Mat4 r = Identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -s.Dot(eye);
    r.m[13] = -u.Dot(eye);
    r.m[14] = f.Dot(eye);
    return r;
  }
  Mat4 operator*(const Mat4& o) const {
    Mat4 r;
    for (int c = 0; c < 4; c++)
      for (int row = 0; row < 4; row++) {
        float sum = 0.f;
        for (int k = 0; k < 4; k++)
          sum += m[k * 4 + row] * o.m[c * 4 + k];
        r.m[c * 4 + row] = sum;
      }
    return r;
  }
};

// The inverse of a column-major 4x4. Used by the temporal resolve to turn the
// depth buffer back into world space; an exactly singular matrix returns the
// identity (a degenerate camera should not produce NaNs in the history).
inline Mat4 Invert(const Mat4& m) {
  const float* a = m.m;
  float inv[16];
  inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
           a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
  inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
           a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
  inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
           a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
  inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
            a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
  inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
           a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
  inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
           a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
  inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
           a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
  inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
            a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
  inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] +
           a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
  inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
           a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
  inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
            a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
  inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
            a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
  inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
           a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
  inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] +
           a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
  inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] -
            a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
  inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] +
            a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
  const float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
  if (std::fabs(det) < 1e-12f) return Mat4::Identity();
  Mat4 r;
  const float d = 1.f / det;
  for (int i = 0; i < 16; i++) r.m[i] = inv[i] * d;
  return r;
}

inline BBox AddToBoundingBox(const BBox& b, const Vec3& p) {
  BBox r = b;
  if (p.x < r.mins.x) r.mins.x = p.x;
  if (p.y < r.mins.y) r.mins.y = p.y;
  if (p.z < r.mins.z) r.mins.z = p.z;
  if (p.x > r.maxs.x) r.maxs.x = p.x;
  if (p.y > r.maxs.y) r.maxs.y = p.y;
  if (p.z > r.maxs.z) r.maxs.z = p.z;
  return r;
}

} // namespace xs
