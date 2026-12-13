// xsource: Source studio models (see studio_model.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/studio_model.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <variant>

#include <mdlpp/mdlpp.h>
#include <phyparser/phy.hpp>

#include <exception>
#include <span>

namespace xs {

namespace {

bool Fail(std::string* err, const std::string& msg) {
  if (err) *err = msg;
  return false;
}

std::string Lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// forward slashes and no trailing slash
std::string CleanDir(std::string d) {
  std::replace(d.begin(), d.end(), '\\', '/');
  while (!d.empty() && d.back() == '/') d.pop_back();
  return d;
}

}  // namespace

namespace {

// 3 x 4 affine transform, row-major: m[r][0..2] the rotation, m[r][3] the offset
struct Affine {
  float m[3][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
};

Affine AffineIdentity() {
  Affine a;
  for (int r = 0; r < 3; r++) a.m[r][r] = 1.f;
  return a;
}

Affine AffineMul(const Affine& a, const Affine& b) {
  Affine c;
  for (int r = 0; r < 3; r++) {
    for (int col = 0; col < 3; col++)
      for (int k = 0; k < 3; k++) c.m[r][col] += a.m[r][k] * b.m[k][col];
    c.m[r][3] = a.m[r][3];
    for (int k = 0; k < 3; k++) c.m[r][3] += a.m[r][k] * b.m[k][3];
  }
  return c;
}

Vec3 AffinePoint(const Affine& a, const Vec3& p) {
  return Vec3(a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z + a.m[0][3],
              a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z + a.m[1][3],
              a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z + a.m[2][3]);
}

Vec3 AffineDir(const Affine& a, const Vec3& v) {
  return Vec3(a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z, a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
              a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z);
}

// a unit quaternion (x, y, z, w) and an offset as a transform
Affine FromQuatOffset(float x, float y, float z, float w, const Vec3& t) {
  const float n = std::sqrt(x * x + y * y + z * z + w * w);
  if (n > 1e-8f) { x /= n; y /= n; z /= n; w /= n; }
  Affine a;
  a.m[0][0] = 1 - 2 * (y * y + z * z); a.m[0][1] = 2 * (x * y - z * w);     a.m[0][2] = 2 * (x * z + y * w);
  a.m[1][0] = 2 * (x * y + z * w);     a.m[1][1] = 1 - 2 * (x * x + z * z); a.m[1][2] = 2 * (y * z - x * w);
  a.m[2][0] = 2 * (x * z - y * w);     a.m[2][1] = 2 * (y * z + x * w);     a.m[2][2] = 1 - 2 * (x * x + y * y);
  a.m[0][3] = t.x; a.m[1][3] = t.y; a.m[2][3] = t.z;
  return a;
}

// an IEEE 754 half float (Source's Vector48 holds three of them)
float HalfToFloat(uint16_t h) {
  const uint32_t sign = (uint32_t)(h & 0x8000) << 16;
  const int exp = (h >> 10) & 0x1f;
  const uint32_t man = h & 0x3ff;
  uint32_t bits;
  if (exp == 0) {
    if (man == 0) {
      bits = sign;
    } else {  // a subnormal: normalise it
      int e = -1;
      uint32_t m = man;
      do { m <<= 1; e++; } while (!(m & 0x400));
      bits = sign | (uint32_t)(127 - 15 - e) << 23 | (m & 0x3ff) << 13;
    }
  } else if (exp == 31) {
    bits = sign | 0x7f800000u | man << 13;
  } else {
    bits = sign | (uint32_t)(exp - 15 + 127) << 23 | man << 13;
  }
  float f;
  std::memcpy(&f, &bits, sizeof f);
  return f;
}

// Source's AngleQuaternion for radian angles (x: roll, y: pitch, z: yaw)
void QuatFromEuler(float roll, float pitch, float yaw, float q[4]) {
  const float sr = std::sin(roll * 0.5f), cr = std::cos(roll * 0.5f);
  const float sp = std::sin(pitch * 0.5f), cp = std::cos(pitch * 0.5f);
  const float sy = std::sin(yaw * 0.5f), cy = std::cos(yaw * 0.5f);
  q[0] = sr * cp * cy - cr * sp * sy;
  q[1] = cr * sp * cy + sr * cp * sy;
  q[2] = cr * cp * sy - sr * sp * cy;
  q[3] = cr * cp * cy + sr * sp * sy;
}

// the values of an RLE animation track (the decoded layout of mdlpp: a header
// with (valid, total), then the values, or one stall value for valid 0) at
// frame 0 for the components with a track; the tracks follow each other
template <typename AnimValueT>
void TrackFrame0(const std::vector<AnimValueT>& data, const std::array<int16_t, 3>& offsets, int frames,
                 const float scale[3], float out[3]) {
  size_t start = 0;
  for (int c = 0; c < 3; c++) {
    out[c] = 0.f;
    if (offsets[(size_t)c] == 0) continue;
    if (start + 1 < data.size()) out[c] = (float)data[start + 1].value * scale[c];
    // the length of this track in entries, to find the next one
    size_t i = start;
    int covered = 0;
    while (covered < frames && i < data.size()) {
      const auto n = data[i].num;
      if (n.total == 0) break;
      covered += n.total;
      i += n.valid == 0 ? 2 : (size_t)1 + n.valid;
    }
    start = i;
  }
}

}  // namespace

namespace {

// the view model's skin: every vertex moves with its bones' transforms of the
// first idle sequence's frame 0 (Source: the sequence's animation blended from
// the bind pose; this is the animation's first frame, no blending)
// the values of one RLE track component at every frame (mdlpp's layout: a header
// with (valid, total), then `valid` values, or one stall value when valid is 0),
// starting at `start`; returns the index after the component
template <typename AnimValueT>
size_t DecodeTrack(const std::vector<AnimValueT>& data, size_t start, int frames, float scale, float* out,
                   int stride) {
  // the component's length first
  size_t end = start;
  {
    int covered = 0;
    while (covered < frames && end < data.size()) {
      const auto n = data[end].num;
      if (n.total == 0) break;
      covered += n.total;
      end += n.valid == 0 ? 2 : (size_t)1 + n.valid;
    }
  }
  for (int f = 0; f < frames; f++) {
    // ExtractAnimValue: walk the blocks to the one holding frame f
    size_t i = start;
    int k = f;
    float v = 0.f;
    while (i < end) {
      const auto n = data[i].num;
      if (n.total == 0) break;
      if (k >= n.total) {
        k -= n.total;
        i += n.valid == 0 ? 2 : (size_t)1 + n.valid;
        continue;
      }
      if (n.valid == 0) v = i + 1 < data.size() ? (float)data[i + 1].value : 0.f;
      else if (k < n.valid) v = (float)data[i + 1 + (size_t)k].value;
      else v = (float)data[i + n.valid].value;  // past the valid ones: the last
      break;
    }
    out[(size_t)f * (size_t)stride] = v * scale;
  }
  return end;
}

// the animations and sequences of one MDL (the model's own, or an $includemodel's)
// appended to the skeleton; map: the MDL's bone -> the skeleton's bone (-1: none),
// matched by name as Source's virtual model does
void AppendAnimations(const mdlpp::MDL::MDL& mdl, const std::vector<int>& map, StudioSkeleton& sk) {
  const int animBase = (int)sk.anims.size();
  // the reference pose of this model's bones on the skeleton (its own bones'
  // pose where the skeleton has no counterpart)
  std::vector<float> restQ(sk.bones.size() * 4), restP(sk.bones.size() * 3);
  for (size_t b = 0; b < sk.bones.size(); b++) {
    for (int k = 0; k < 4; k++) restQ[b * 4 + (size_t)k] = sk.bones[b].quat[k];
    restP[b * 3] = sk.bones[b].pos.x;
    restP[b * 3 + 1] = sk.bones[b].pos.y;
    restP[b * 3 + 2] = sk.bones[b].pos.z;
  }
  for (size_t j = 0; j < mdl.bones.size() && j < map.size(); j++) {
    if (map[j] < 0) continue;
    const size_t b = (size_t)map[j];
    for (int k = 0; k < 4; k++) restQ[b * 4 + (size_t)k] = mdl.bones[j].rotationQuat[k];
    restP[b * 3] = mdl.bones[j].position[0];
    restP[b * 3 + 1] = mdl.bones[j].position[1];
    restP[b * 3 + 2] = mdl.bones[j].position[2];
  }
  for (const auto& a : mdl.animations) {
    if (std::getenv("XS_VMDIAG"))
      std::printf("[anim] %s fps %.0f frames %d block %d index %d sectionFrames %d sections %zu tracks %zu\n",
                  a.name.c_str(), a.fps, a.frameCount, a.animBlock, a.animIndex, a.sectionFrames, a.sections.size(),
                  a.boneAnimations.size());
    StudioSkeleton::Anim an;
    an.fps = a.fps > 0.f ? a.fps : 30.f;
    an.restQuat = restQ;
    an.restPos = restP;
    // a long animation is stored in sections of sectionFrames + 1 frames (Source's
    // section of frame f is f / sectionFrames, the frame inside it f % sectionFrames):
    // every section is decoded into whole-length sampled tracks of the final local
    // rotation and position (the bone's own pose added as CalcBoneQuaternion does)
    if (a.sectionFrames > 0 && a.frameCount > a.sectionFrames + 1) {
      an.frames = std::max(1, a.frameCount);
      const size_t nb = sk.bones.size();
      std::vector<StudioSkeleton::Track> full(nb);
      std::vector<char> seen(nb, 0);
      auto block = [&](const std::vector<mdlpp::MDL::AnimBoneData>& bones, int start, int frames) {
        for (const auto& ab : bones) {
          if (ab.bone >= mdl.bones.size() || ab.bone >= map.size() || map[ab.bone] < 0) continue;
          const size_t tb = (size_t)map[ab.bone];
          const auto& bone = mdl.bones[ab.bone];
          // the source model's own pose of the bone (an include's reference)
          StudioSkeleton::Bone own;
          own.pos = Vec3(bone.position[0], bone.position[1], bone.position[2]);
          own.euler = Vec3(bone.rotationEuler[0], bone.rotationEuler[1], bone.rotationEuler[2]);
          for (int k = 0; k < 4; k++) own.quat[k] = bone.rotationQuat[k];
          StudioSkeleton::Track& t = full[tb];
          const bool delta = (ab.flags & mdlpp::MDL::AnimBoneData::FLAG_DELTA) != 0;
          if (!seen[tb]) {  // the whole length at the bone's own pose first
            seen[tb] = 1;
            t.bone = (int)tb;
            t.sampled = true;
            t.delta = delta;
            t.quats.resize((size_t)an.frames * 4);
            t.pos.resize((size_t)an.frames * 3);
            for (int f = 0; f < an.frames; f++) {
              for (int k = 0; k < 4; k++) t.quats[(size_t)f * 4 + (size_t)k] = delta ? (k == 3 ? 1.f : 0.f) : own.quat[k];
              t.pos[(size_t)f * 3] = delta ? 0.f : own.pos.x;
              t.pos[(size_t)f * 3 + 1] = delta ? 0.f : own.pos.y;
              t.pos[(size_t)f * 3 + 2] = delta ? 0.f : own.pos.z;
            }
          }
          std::vector<float> rot, pos;
          bool animRot = false, animPos = false, rawRot = false, rawPos = false;
          float rq[4] = {0, 0, 0, 1};
          Vec3 rp;
          if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_RAW_ROT) || (ab.flags & mdlpp::MDL::AnimBoneData::FLAG_RAW_ROT2)) {
            if (const auto* c48 = std::get_if<sourcepp::math::QuatCompressed48>(&ab.staticRotation)) {
              const auto d = c48->decompress();
              for (int k = 0; k < 4; k++) rq[k] = d[k];
              rawRot = true;
            } else if (const auto* c64 = std::get_if<sourcepp::math::QuatCompressed64>(&ab.staticRotation)) {
              const auto d = c64->decompress();
              for (int k = 0; k < 4; k++) rq[k] = d[k];
              rawRot = true;
            }
          } else if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_ANIM_ROT) && ab.animRotationPtr) {
            animRot = true;
            rot.assign((size_t)frames * 3, 0.f);
            size_t at = 0;
            for (int c = 0; c < 3; c++)
              if ((*ab.animRotationPtr)[c] != 0)
                at = DecodeTrack(ab.animRotationData, at, frames, bone.rotationScale[c], &rot[(size_t)c], 3);
          }
          if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_RAW_POS) && ab.staticPosition) {
            const auto& raw = *ab.staticPosition;
            rp = Vec3(HalfToFloat(raw[0]), HalfToFloat(raw[1]), HalfToFloat(raw[2]));
            rawPos = true;
          } else if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_ANIM_POS) && ab.animPositionPtr) {
            animPos = true;
            pos.assign((size_t)frames * 3, 0.f);
            size_t at = 0;
            for (int c = 0; c < 3; c++)
              if ((*ab.animPositionPtr)[c] != 0)
                at = DecodeTrack(ab.animPositionData, at, frames, bone.positionScale[c], &pos[(size_t)c], 3);
          }
          for (int f = 0; f < frames && start + f < an.frames; f++) {
            float* q = &t.quats[(size_t)(start + f) * 4];
            float* pp = &t.pos[(size_t)(start + f) * 3];
            if (rawRot) {
              for (int k = 0; k < 4; k++) q[k] = rq[k];
            } else if (animRot) {
              float e[3] = {rot[(size_t)f * 3], rot[(size_t)f * 3 + 1], rot[(size_t)f * 3 + 2]};
              if (!delta) { e[0] += own.euler.x; e[1] += own.euler.y; e[2] += own.euler.z; }
              QuatFromEuler(e[0], e[1], e[2], q);
            }
            if (rawPos) {
              pp[0] = rp.x; pp[1] = rp.y; pp[2] = rp.z;
            } else if (animPos) {
              pp[0] = pos[(size_t)f * 3] + (delta ? 0.f : own.pos.x);
              pp[1] = pos[(size_t)f * 3 + 1] + (delta ? 0.f : own.pos.y);
              pp[2] = pos[(size_t)f * 3 + 2] + (delta ? 0.f : own.pos.z);
            }
          }
        }
      };
      const int sf = a.sectionFrames;
      block(a.boneAnimations, 0, std::min(a.frameCount, sf + 1));
      for (size_t j = 1; j < a.sectionBones.size(); j++) {
        const int start = (int)j * sf;
        if (start >= a.frameCount - 1) {
          // the separate section of the last frame (frameCount / sectionFrames + 1)
          if ((int)j == a.frameCount / sf + 1) block(a.sectionBones[j], a.frameCount - 1, 1);
          continue;
        }
        block(a.sectionBones[j], start, std::min(sf, a.frameCount - 1 - start) + 1);
      }
      for (size_t b = 0; b < nb; b++)
        if (seen[b]) an.tracks.push_back(std::move(full[b]));
      sk.anims.push_back(std::move(an));
      continue;
    }
    an.frames = std::max(1, a.frameCount);
    for (const auto& ab : a.boneAnimations) {
      if (ab.bone >= mdl.bones.size() || ab.bone >= map.size() || map[ab.bone] < 0) continue;
      const auto& bone = mdl.bones[ab.bone];
      StudioSkeleton::Track t;
      t.bone = map[ab.bone];
      t.delta = (ab.flags & mdlpp::MDL::AnimBoneData::FLAG_DELTA) != 0;
      t.baseEuler = Vec3(bone.rotationEuler[0], bone.rotationEuler[1], bone.rotationEuler[2]);
      t.basePos = Vec3(bone.position[0], bone.position[1], bone.position[2]);
      if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_RAW_ROT) || (ab.flags & mdlpp::MDL::AnimBoneData::FLAG_RAW_ROT2)) {
        if (const auto* c48 = std::get_if<sourcepp::math::QuatCompressed48>(&ab.staticRotation)) {
          const auto d = c48->decompress();
          for (int k = 0; k < 4; k++) t.rawQuat[k] = d[k];
          t.rawRot = true;
        } else if (const auto* c64 = std::get_if<sourcepp::math::QuatCompressed64>(&ab.staticRotation)) {
          const auto d = c64->decompress();
          for (int k = 0; k < 4; k++) t.rawQuat[k] = d[k];
          t.rawRot = true;
        }
      } else if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_ANIM_ROT) && ab.animRotationPtr) {
        t.animRot = true;
        t.rot.assign((size_t)an.frames * 3, 0.f);
        const auto& ptr = *ab.animRotationPtr;
        size_t at = 0;
        for (int c = 0; c < 3; c++)
          if (ptr[c] != 0) at = DecodeTrack(ab.animRotationData, at, an.frames, bone.rotationScale[c], &t.rot[(size_t)c], 3);
      }
      if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_RAW_POS) && ab.staticPosition) {
        const auto& raw = *ab.staticPosition;  // Vector48: three half floats
        t.rawPos3 = Vec3(HalfToFloat(raw[0]), HalfToFloat(raw[1]), HalfToFloat(raw[2]));
        t.rawPos = true;
      } else if ((ab.flags & mdlpp::MDL::AnimBoneData::FLAG_ANIM_POS) && ab.animPositionPtr) {
        t.animPos = true;
        t.pos.assign((size_t)an.frames * 3, 0.f);
        const auto& ptr = *ab.animPositionPtr;
        size_t at = 0;
        for (int c = 0; c < 3; c++)
          if (ptr[c] != 0) at = DecodeTrack(ab.animPositionData, at, an.frames, bone.positionScale[c], &t.pos[(size_t)c], 3);
      }
      an.tracks.push_back(std::move(t));
    }
    sk.anims.push_back(std::move(an));
  }
  const int seqBase = (int)sk.sequences.size();
  for (const auto& sq : mdl.sequences) {
    StudioSkeleton::Sequence o;
    o.delta = ((int)sq.flags & 0x4) != 0;  // STUDIO_DELTA
    o.flags = (int)sq.flags;
    if (!sq.boneWeights.empty()) {
      o.weights.assign(sk.bones.size(), 0.f);
      for (size_t b = 0; b < sq.boneWeights.size() && b < map.size(); b++)
        if (map[b] >= 0) o.weights[(size_t)map[b]] = sq.boneWeights[b];
    }
    for (const auto& al : sq.autoLayers) {
      StudioSkeleton::Sequence::AutoLayer L;
      L.seq = al.sequence + seqBase;
      L.flags = al.flags;
      L.start = al.start;
      L.peak = al.peak;
      L.tail = al.tail;
      L.end = al.end;
      if (al.pose >= 0 && (size_t)al.pose < mdl.poseParameters.size()) {
        const std::string pn = Lower(mdl.poseParameters[(size_t)al.pose].name);
        auto it = std::find(sk.poseParams.begin(), sk.poseParams.end(), pn);
        if (it == sk.poseParams.end()) {
          sk.poseParams.push_back(pn);
          sk.poseStart.push_back(mdl.poseParameters[(size_t)al.pose].start);
          sk.poseEnd.push_back(mdl.poseParameters[(size_t)al.pose].end);
          L.pose = (int)sk.poseParams.size() - 1;
        } else {
          L.pose = (int)(it - sk.poseParams.begin());
        }
      }
      o.autoLayers.push_back(L);
    }
    o.label = sq.label;
    o.activity = sq.activityName;
    o.loop = (sq.flags & mdlpp::MDL::SequenceDesc::FLAG_LOOPING) != 0;
    o.anim = !sq.animIndices.empty() ? sq.animIndices[0] + animBase : -1;
    for (const int16_t ai : sq.animIndices) o.blend.push_back(ai + animBase);
    for (int k = 0; k < 2; k++) {
      o.groups[k] = std::max(1, (int)sq.groupSize[k]);
      o.paramStart[k] = sq.paramStart[k];
      o.paramEnd[k] = sq.paramEnd[k];
      // the parameter's index is the including model's: matched by name below
      o.param[k] = -1;
      if (sq.paramIndex[k] >= 0 && (size_t)sq.paramIndex[k] < mdl.poseParameters.size()) {
        const std::string pn = Lower(mdl.poseParameters[(size_t)sq.paramIndex[k]].name);
        auto it = std::find(sk.poseParams.begin(), sk.poseParams.end(), pn);
        if (it == sk.poseParams.end()) {
          sk.poseParams.push_back(pn);
          sk.poseStart.push_back(mdl.poseParameters[(size_t)sq.paramIndex[k]].start);
          sk.poseEnd.push_back(mdl.poseParameters[(size_t)sq.paramIndex[k]].end);
          o.param[k] = (int)sk.poseParams.size() - 1;
        } else {
          o.param[k] = (int)(it - sk.poseParams.begin());
        }
      }
    }
    for (const auto& e : sq.events) o.events.push_back({e.cycle, e.event, e.options});
    sk.sequences.push_back(std::move(o));
  }
}

template <typename SM>
void BuildSkeleton(const SM& sm, const std::vector<const mdlpp::VVD::Vertex*>& verts, const StudioModel& model,
                   StudioSkeleton& sk) {
  sk = StudioSkeleton{};
  for (const auto& b : sm.mdl.bones) {
    StudioSkeleton::Bone o;
    o.name = b.name;
    o.parent = b.parent;
    o.pos = Vec3(b.position[0], b.position[1], b.position[2]);
    o.euler = Vec3(b.rotationEuler[0], b.rotationEuler[1], b.rotationEuler[2]);
    for (int k = 0; k < 4; k++) o.quat[k] = b.rotationQuat[k];
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) o.poseToBone[r][c] = b.poseToBose[r][c];
    sk.bones.push_back(o);
  }
  {
    std::vector<int> self(sm.mdl.bones.size());
    for (size_t i = 0; i < self.size(); i++) self[i] = (int)i;
    AppendAnimations(sm.mdl, self, sk);
  }
  for (const auto& at : sm.mdl.attachments) {
    StudioSkeleton::Attachment o;
    o.name = at.name;
    o.bone = at.bone;
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) o.local[r][c] = at.localMatrix[r][c];
    sk.attachments.push_back(o);
  }
  for (const auto* v : verts) {
    std::array<int8_t, 3> b{0, 0, 0};
    std::array<float, 3> w{0, 0, 0};
    const int n = std::min<int>(v->boneWeight.boneCount, 3);
    for (int k = 0; k < n; k++) {
      b[(size_t)k] = v->boneWeight.bones[(size_t)k];
      w[(size_t)k] = v->boneWeight.weight[(size_t)k];
    }
    sk.vbone.push_back(b);
    sk.vweight.push_back(w);
    sk.vcount.push_back((uint8_t)n);
  }
  sk.bindPos = model.positions;
  sk.bindNrm = model.normals;
}

void QuatNlerp(const float a[4], const float b[4], float t, float out[4]) {
  float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
  const float sgn = d < 0.f ? -1.f : 1.f;
  float len = 0.f;
  for (int k = 0; k < 4; k++) {
    out[k] = a[k] * (1.f - t) + b[k] * t * sgn;
    len += out[k] * out[k];
  }
  len = std::sqrt(len);
  if (len > 1e-8f)
    for (int k = 0; k < 4; k++) out[k] /= len;
}

}  // namespace

int StudioSkeleton::FindSequence(const std::string& name) const {
  const std::string want = Lower(name);
  for (size_t i = 0; i < sequences.size(); i++)
    if (Lower(sequences[i].activity) == want) return (int)i;
  for (size_t i = 0; i < sequences.size(); i++)
    if (Lower(sequences[i].label) == want) return (int)i;
  return -1;
}

int StudioSkeleton::FindPoseParam(const std::string& name) const {
  const std::string want = Lower(name);
  for (size_t i = 0; i < poseParams.size(); i++)
    if (poseParams[i] == want) return (int)i;
  return -1;
}

int StudioSkeleton::BlendAnim(int seq, float p0, float p1) const {
  if (seq < 0 || (size_t)seq >= sequences.size()) return -1;
  const Sequence& s = sequences[(size_t)seq];
  if (s.blend.empty()) return s.anim;
  const float v[2] = {p0, p1};
  int cell[2] = {0, 0};
  for (int k = 0; k < 2; k++) {
    if (s.groups[k] <= 1) continue;
    const float span = s.paramEnd[k] - s.paramStart[k];
    const float u = span != 0.f ? std::clamp((v[k] - s.paramStart[k]) / span, 0.f, 1.f) : 0.f;
    cell[k] = std::clamp((int)std::lround(u * (float)(s.groups[k] - 1)), 0, s.groups[k] - 1);
  }
  const size_t i = (size_t)cell[1] * (size_t)s.groups[0] + (size_t)cell[0];
  return i < s.blend.size() ? s.blend[i] : s.anim;
}

float StudioSkeleton::Duration(int seq) const {
  if (seq < 0 || (size_t)seq >= sequences.size()) return 0.f;
  const int a = sequences[(size_t)seq].anim;
  if (a < 0 || (size_t)a >= anims.size()) return 0.f;
  const Anim& an = anims[(size_t)a];
  return an.frames > 1 ? (float)(an.frames - 1) / an.fps : 0.f;
}

void StudioPose(const StudioSkeleton& sk, int seq, float frame, std::vector<float>& skin, std::vector<float>* boneWorld) {
  const int a = seq >= 0 && (size_t)seq < sk.sequences.size() ? sk.sequences[(size_t)seq].anim : -1;
  StudioPoseAnim(sk, a, frame, skin, boneWorld);
}

void StudioPoseAnim(const StudioSkeleton& sk, int anim, float frame, std::vector<float>& skin,
                    std::vector<float>* boneWorld) {
  const size_t nb = sk.bones.size();
  skin.assign(nb * 12, 0.f);
  if (boneWorld) boneWorld->assign(nb * 12, 0.f);
  const StudioSkeleton::Anim* an = anim >= 0 && (size_t)anim < sk.anims.size() ? &sk.anims[(size_t)anim] : nullptr;
  std::vector<const StudioSkeleton::Track*> trackOf(nb, nullptr);
  int f0 = 0, f1 = 0;
  float t = 0.f;
  if (an) {
    for (const auto& tr : an->tracks)
      if (tr.bone >= 0 && (size_t)tr.bone < nb) trackOf[(size_t)tr.bone] = &tr;
    const float f = std::clamp(frame, 0.f, (float)(an->frames - 1));
    f0 = (int)std::floor(f);
    f1 = std::min(f0 + 1, an->frames - 1);
    t = f - (float)f0;
  }
  std::vector<Affine> world(nb);
  for (size_t b = 0; b < nb; b++) {
    const auto& bone = sk.bones[b];
    float q[4] = {bone.quat[0], bone.quat[1], bone.quat[2], bone.quat[3]};
    Vec3 p = bone.pos;
    if (an && an->restQuat.size() == nb * 4) {  // the animation's own model's reference pose
      for (int k = 0; k < 4; k++) q[k] = an->restQuat[b * 4 + (size_t)k];
      p = Vec3(an->restPos[b * 3], an->restPos[b * 3 + 1], an->restPos[b * 3 + 2]);
    }
    if (const StudioSkeleton::Track* tr = trackOf[b]; tr && tr->sampled) {
      // a sectioned animation's sampled final values
      QuatNlerp(&tr->quats[(size_t)f0 * 4], &tr->quats[(size_t)f1 * 4], t, q);
      const Vec3 v0(tr->pos[(size_t)f0 * 3], tr->pos[(size_t)f0 * 3 + 1], tr->pos[(size_t)f0 * 3 + 2]);
      const Vec3 v1(tr->pos[(size_t)f1 * 3], tr->pos[(size_t)f1 * 3 + 1], tr->pos[(size_t)f1 * 3 + 2]);
      p = v0 + (v1 - v0) * t;
    } else if (const StudioSkeleton::Track* tr = trackOf[b]) {
      if (tr->rawRot) {
        for (int k = 0; k < 4; k++) q[k] = tr->rawQuat[k];
      } else if (tr->animRot) {
        float qa[4], qb[4];
        for (int which = 0; which < 2; which++) {
          const int fr = which == 0 ? f0 : f1;
          float e[3] = {tr->rot[(size_t)fr * 3], tr->rot[(size_t)fr * 3 + 1], tr->rot[(size_t)fr * 3 + 2]};
          if (!tr->delta) { e[0] += tr->baseEuler.x; e[1] += tr->baseEuler.y; e[2] += tr->baseEuler.z; }
          QuatFromEuler(e[0], e[1], e[2], which == 0 ? qa : qb);
        }
        QuatNlerp(qa, qb, t, q);
      }
      if (tr->rawPos) {
        p = tr->rawPos3;
      } else if (tr->animPos) {
        Vec3 v0(tr->pos[(size_t)f0 * 3], tr->pos[(size_t)f0 * 3 + 1], tr->pos[(size_t)f0 * 3 + 2]);
        Vec3 v1(tr->pos[(size_t)f1 * 3], tr->pos[(size_t)f1 * 3 + 1], tr->pos[(size_t)f1 * 3 + 2]);
        p = v0 + (v1 - v0) * t;
        if (!tr->delta) p = p + tr->basePos;
      }
    }
    // a broken value (a NaN from a compressed quaternion's edge) falls back to the bone's own
    if (!(std::isfinite(q[0]) && std::isfinite(q[1]) && std::isfinite(q[2]) && std::isfinite(q[3])))
      for (int k = 0; k < 4; k++) q[k] = bone.quat[k];
    if (!(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))) p = bone.pos;
    const Affine local = FromQuatOffset(q[0], q[1], q[2], q[3], p);
    world[b] = bone.parent >= 0 && (size_t)bone.parent < b ? AffineMul(world[(size_t)bone.parent], local) : local;
    Affine toBone;
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) toBone.m[r][c] = bone.poseToBone[r][c];
    const Affine sm = AffineMul(world[b], toBone);
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) {
        skin[b * 12 + (size_t)r * 4 + (size_t)c] = sm.m[r][c];
        if (boneWorld) (*boneWorld)[b * 12 + (size_t)r * 4 + (size_t)c] = world[b].m[r][c];
      }
  }
}

namespace {
// the local rotation/position one track gives at a fractional frame; delta
// tracks give the offset only (the bone's own pose is not added)
void SampleTrack(const StudioSkeleton::Bone& bone, const StudioSkeleton::Track& tr, int f0, int f1, float t, float q[4],
                 Vec3& p) {
  if (tr.sampled) {
    QuatNlerp(&tr.quats[(size_t)f0 * 4], &tr.quats[(size_t)f1 * 4], t, q);
    const Vec3 v0(tr.pos[(size_t)f0 * 3], tr.pos[(size_t)f0 * 3 + 1], tr.pos[(size_t)f0 * 3 + 2]);
    const Vec3 v1(tr.pos[(size_t)f1 * 3], tr.pos[(size_t)f1 * 3 + 1], tr.pos[(size_t)f1 * 3 + 2]);
    p = v0 + (v1 - v0) * t;
    return;
  }
  if (tr.rawRot) {
    for (int k = 0; k < 4; k++) q[k] = tr.rawQuat[k];
  } else if (tr.animRot) {
    float qa[4], qb[4];
    for (int which = 0; which < 2; which++) {
      const int fr = which == 0 ? f0 : f1;
      float e[3] = {tr.rot[(size_t)fr * 3], tr.rot[(size_t)fr * 3 + 1], tr.rot[(size_t)fr * 3 + 2]};
      if (!tr.delta) { e[0] += tr.baseEuler.x; e[1] += tr.baseEuler.y; e[2] += tr.baseEuler.z; }
      QuatFromEuler(e[0], e[1], e[2], which == 0 ? qa : qb);
    }
    QuatNlerp(qa, qb, t, q);
  } else if (tr.delta) {
    q[0] = q[1] = q[2] = 0.f;
    q[3] = 1.f;
  } else {
    for (int k = 0; k < 4; k++) q[k] = bone.quat[k];
  }
  if (tr.rawPos) {
    p = tr.rawPos3;
  } else if (tr.animPos) {
    const Vec3 v0(tr.pos[(size_t)f0 * 3], tr.pos[(size_t)f0 * 3 + 1], tr.pos[(size_t)f0 * 3 + 2]);
    const Vec3 v1(tr.pos[(size_t)f1 * 3], tr.pos[(size_t)f1 * 3 + 1], tr.pos[(size_t)f1 * 3 + 2]);
    p = v0 + (v1 - v0) * t;
    if (!tr.delta) p = p + tr.basePos;
  } else {
    p = tr.delta ? Vec3() : bone.pos;
  }
}

void QuatMul(const float a[4], const float b[4], float out[4]) {
  const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
  const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
  const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
  const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
  out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

void WorldAndSkin(const StudioSkeleton& sk, const std::vector<std::array<float, 4>>& q, const std::vector<Vec3>& p,
                  std::vector<float>& skin, std::vector<float>* boneWorld) {
  const size_t nb = sk.bones.size();
  skin.assign(nb * 12, 0.f);
  if (boneWorld) boneWorld->assign(nb * 12, 0.f);
  std::vector<Affine> world(nb);
  for (size_t b = 0; b < nb; b++) {
    const auto& bone = sk.bones[b];
    const Affine local = FromQuatOffset(q[b][0], q[b][1], q[b][2], q[b][3], p[b]);
    world[b] = bone.parent >= 0 && (size_t)bone.parent < b ? AffineMul(world[(size_t)bone.parent], local) : local;
    Affine toBone;
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) toBone.m[r][c] = bone.poseToBone[r][c];
    const Affine sm = AffineMul(world[b], toBone);
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) {
        skin[b * 12 + (size_t)r * 4 + (size_t)c] = sm.m[r][c];
        if (boneWorld) (*boneWorld)[b * 12 + (size_t)r * 4 + (size_t)c] = world[b].m[r][c];
      }
  }
}
}  // namespace

void StudioPoseLayers(const StudioSkeleton& sk, const std::vector<StudioLayer>& layers, std::vector<float>& skin,
                      std::vector<float>* boneWorld) {
  const size_t nb = sk.bones.size();
  std::vector<std::array<float, 4>> q(nb);
  std::vector<Vec3> p(nb);
  for (size_t b = 0; b < nb; b++) {
    for (int k = 0; k < 4; k++) q[b][(size_t)k] = sk.bones[b].quat[k];
    p[b] = sk.bones[b].pos;
  }
  for (size_t li = 0; li < layers.size(); li++) {
    const StudioLayer& L = layers[li];
    if (L.anim < 0 || (size_t)L.anim >= sk.anims.size() || L.weight <= 0.f) continue;
    const StudioSkeleton::Anim& an = sk.anims[(size_t)L.anim];
    const float f = std::clamp(L.frame, 0.f, (float)(an.frames - 1));
    const int f0 = (int)std::floor(f), f1 = std::min(f0 + 1, an.frames - 1);
    const float t = f - (float)f0;
    const float w = std::min(L.weight, 1.f);
    for (const auto& tr : an.tracks) {
      if (tr.bone < 0 || (size_t)tr.bone >= nb) continue;
      const size_t b = (size_t)tr.bone;
      float qa[4];
      Vec3 pa;
      SampleTrack(sk.bones[b], tr, f0, f1, t, qa, pa);
      if (!(std::isfinite(qa[0]) && std::isfinite(qa[1]) && std::isfinite(qa[2]) && std::isfinite(qa[3]))) continue;
      if (tr.delta) {
        static const float kIdentity[4] = {0, 0, 0, 1};
        float qd[4], out[4];
        QuatNlerp(kIdentity, qa, w, qd);
        QuatMul(q[b].data(), qd, out);
        for (int k = 0; k < 4; k++) q[b][(size_t)k] = out[k];
        p[b] = p[b] + pa * w;
      } else {
        float out[4];
        QuatNlerp(q[b].data(), qa, w, out);
        for (int k = 0; k < 4; k++) q[b][(size_t)k] = out[k];
        p[b] = p[b] + (pa - p[b]) * w;
      }
    }
  }
  WorldAndSkin(sk, q, p, skin, boneWorld);
}

namespace {
using Quat4 = std::array<float, 4>;

// QuaternionScale: the rotation's angle scaled by s (slerp from identity)
void QuatScale(const float q[4], float s, float out[4]) {
  static const float kId[4] = {0, 0, 0, 1};
  QuatNlerp(kId, q, s, out);
}

// one animation sampled into a full local pose (bones without a track keep
// the bind pose, or the identity for a delta sequence)
void SampleAnim(const StudioSkeleton& sk, int anim, float cycle, bool delta, std::vector<Quat4>& q, std::vector<Vec3>& p) {
  const size_t nb = sk.bones.size();
  q.resize(nb);
  p.resize(nb);
  for (size_t b = 0; b < nb; b++) {
    if (delta) {
      q[b] = {0, 0, 0, 1};
      p[b] = Vec3();
    } else if (anim >= 0 && (size_t)anim < sk.anims.size() && sk.anims[(size_t)anim].restQuat.size() == nb * 4) {
      const StudioSkeleton::Anim& an = sk.anims[(size_t)anim];
      for (int k = 0; k < 4; k++) q[b][(size_t)k] = an.restQuat[b * 4 + (size_t)k];
      p[b] = Vec3(an.restPos[b * 3], an.restPos[b * 3 + 1], an.restPos[b * 3 + 2]);
    } else {
      for (int k = 0; k < 4; k++) q[b][(size_t)k] = sk.bones[b].quat[k];
      p[b] = sk.bones[b].pos;
    }
  }
  if (anim < 0 || (size_t)anim >= sk.anims.size()) return;
  const StudioSkeleton::Anim& an = sk.anims[(size_t)anim];
  const float f = std::clamp(cycle, 0.f, 1.f) * (float)std::max(0, an.frames - 1);
  const int f0 = (int)std::floor(f), f1 = std::min(f0 + 1, an.frames - 1);
  const float t = f - (float)f0;
  for (const auto& tr : an.tracks) {
    if (tr.bone < 0 || (size_t)tr.bone >= nb) continue;
    float qa[4];
    Vec3 pa;
    SampleTrack(sk.bones[(size_t)tr.bone], tr, f0, f1, t, qa, pa);
    if (!(std::isfinite(qa[0]) && std::isfinite(qa[1]) && std::isfinite(qa[2]) && std::isfinite(qa[3]))) continue;
    for (int k = 0; k < 4; k++) q[(size_t)tr.bone][(size_t)k] = qa[k];
    p[(size_t)tr.bone] = pa;
  }
}

void BlendPoses(std::vector<Quat4>& a, std::vector<Vec3>& ap, const std::vector<Quat4>& b, const std::vector<Vec3>& bp,
                float s) {
  if (s <= 0.f) return;
  for (size_t i = 0; i < a.size(); i++) {
    float out[4];
    QuatNlerp(a[i].data(), b[i].data(), s, out);
    for (int k = 0; k < 4; k++) a[i][(size_t)k] = out[k];
    ap[i] = ap[i] + (bp[i] - ap[i]) * s;
  }
}

struct PoseCtx {
  const StudioSkeleton& sk;
  const std::vector<float>& pose;
  int depth = 0;
};

// CalcPoseSingle: the sequence's blend grid sampled at the pose parameters,
// the four nearest animations blended bilinearly
void CalcPoseSingle(PoseCtx& c, int seq, float cycle, std::vector<Quat4>& q, std::vector<Vec3>& p) {
  const StudioSkeleton::Sequence& s = c.sk.sequences[(size_t)seq];
  if (s.blend.size() <= 1) {
    SampleAnim(c.sk, s.anim, cycle, s.delta, q, p);
    return;
  }
  int i0[2] = {0, 0}, i1[2] = {0, 0};
  float fr[2] = {0, 0};
  for (int k = 0; k < 2; k++) {
    if (s.groups[k] <= 1) continue;
    float v = 0.f;
    if (s.param[k] >= 0 && (size_t)s.param[k] < c.pose.size()) v = c.pose[(size_t)s.param[k]];
    const float span = s.paramEnd[k] - s.paramStart[k];
    float u = span != 0.f ? std::clamp((v - s.paramStart[k]) / span, 0.f, 1.f) : 0.f;
    u *= (float)(s.groups[k] - 1);
    i0[k] = std::min((int)std::floor(u), s.groups[k] - 1);
    i1[k] = std::min(i0[k] + 1, s.groups[k] - 1);
    fr[k] = u - (float)i0[k];
  }
  auto cell = [&](int x, int y) {
    const size_t i = (size_t)y * (size_t)s.groups[0] + (size_t)x;
    return i < s.blend.size() ? s.blend[i] : s.anim;
  };
  std::vector<Quat4> qb, qc, qd;
  std::vector<Vec3> pb, pc, pd;
  SampleAnim(c.sk, cell(i0[0], i0[1]), cycle, s.delta, q, p);
  if (fr[0] > 0.f) {
    SampleAnim(c.sk, cell(i1[0], i0[1]), cycle, s.delta, qb, pb);
    BlendPoses(q, p, qb, pb, fr[0]);
  }
  if (fr[1] > 0.f) {
    SampleAnim(c.sk, cell(i0[0], i1[1]), cycle, s.delta, qc, pc);
    if (fr[0] > 0.f) {
      SampleAnim(c.sk, cell(i1[0], i1[1]), cycle, s.delta, qd, pd);
      BlendPoses(qc, pc, qd, pd, fr[0]);
    }
    BlendPoses(q, p, qc, pc, fr[1]);
  }
}

void SlerpBonesTo(const StudioSkeleton::Sequence& s, std::vector<Quat4>& q1, std::vector<Vec3>& p1,
                  const std::vector<Quat4>& q2, const std::vector<Vec3>& p2, float w) {
  if (w <= 0.f) return;
  w = std::min(w, 1.f);
  for (size_t i = 0; i < q1.size(); i++) {
    const float s2 = w * (s.weights.empty() ? 1.f : (i < s.weights.size() ? s.weights[i] : 0.f));
    if (s2 <= 0.f) continue;
    if (s.delta) {
      float sc[4], out[4];
      QuatScale(q2[i].data(), s2, sc);
      if (s.flags & 0x10) QuatMul(q1[i].data(), sc, out);  // STUDIO_POST: QuaternionMA
      else QuatMul(sc, q1[i].data(), out);                   // QuaternionSM
      for (int k = 0; k < 4; k++) q1[i][(size_t)k] = out[k];
      p1[i] = p1[i] + p2[i] * s2;
    } else {
      float out[4];
      QuatNlerp(q1[i].data(), q2[i].data(), s2, out);
      for (int k = 0; k < 4; k++) q1[i][(size_t)k] = out[k];
      p1[i] = p1[i] * (1.f - s2) + p2[i] * s2;
    }
  }
}

void AccumulatePose(PoseCtx& c, std::vector<Quat4>& q, std::vector<Vec3>& p, int seq, float cycle, float weight);

// the automatic layers of a sequence: local ones (STUDIO_AL_LOCAL 0x1000)
// onto the sequence's own pose, the others onto the accumulated one
void AddLayers(PoseCtx& c, std::vector<Quat4>& q, std::vector<Vec3>& p, int seq, float cycle, float weight, bool local) {
  const StudioSkeleton::Sequence& s = c.sk.sequences[(size_t)seq];
  for (const auto& L : s.autoLayers) {
    if (((L.flags & 0x1000) != 0) != local) continue;
    if (L.seq < 0 || (size_t)L.seq >= c.sk.sequences.size()) continue;
    float layerCycle = cycle, layerWeight = weight;
    if (L.start != L.end) {
      float index = cycle;
      if (L.flags & 0x4000) {  // STUDIO_AL_POSE: the pose parameter's value
        index = L.pose >= 0 && (size_t)L.pose < c.pose.size() ? c.pose[(size_t)L.pose] : 0.f;
      }
      if (index < L.start || index >= L.end) continue;
      float sw = 1.f;
      if (index < L.peak && L.start != L.peak) sw = (index - L.start) / (L.peak - L.start);
      else if (index > L.tail && L.end != L.tail) sw = (L.end - index) / (L.end - L.tail);
      if (L.flags & 0x40) sw = sw * sw * (3.f - 2.f * sw);  // STUDIO_AL_SPLINE
      if ((L.flags & 0x80) && index > L.tail) layerWeight = (sw * weight) / (1.f - weight + sw * weight);  // XFADE
      else if (L.flags & 0x200) layerWeight = sw;                                                          // NOBLEND
      else layerWeight = weight * sw;
      if (!(L.flags & 0x4000)) layerCycle = (cycle - L.start) / (L.end - L.start);
    }
    AccumulatePose(c, q, p, L.seq, layerCycle, layerWeight);
  }
}

void AccumulatePose(PoseCtx& c, std::vector<Quat4>& q, std::vector<Vec3>& p, int seq, float cycle, float weight) {
  weight = std::clamp(weight, 0.f, 1.f);
  if (seq < 0 || (size_t)seq >= c.sk.sequences.size() || c.depth > 8) return;
  c.depth++;
  std::vector<Quat4> q2;
  std::vector<Vec3> p2;
  CalcPoseSingle(c, seq, cycle, q2, p2);
  if (c.sk.sequences[(size_t)seq].flags & 0x1000) AddLayers(c, q2, p2, seq, cycle, 1.f, true);  // STUDIO_LOCAL
  SlerpBonesTo(c.sk.sequences[(size_t)seq], q, p, q2, p2, weight);
  AddLayers(c, q, p, seq, cycle, weight, false);
  c.depth--;
}
}  // namespace

void StudioPoseSequences(const StudioSkeleton& sk, const std::vector<StudioSeqLayer>& layers,
                         const std::vector<float>& poseValues, std::vector<float>& skin, std::vector<float>* boneWorld) {
  const size_t nb = sk.bones.size();
  std::vector<Quat4> q(nb);
  std::vector<Vec3> p(nb);
  for (size_t b = 0; b < nb; b++) {
    for (int k = 0; k < 4; k++) q[b][(size_t)k] = sk.bones[b].quat[k];
    p[b] = sk.bones[b].pos;
  }
  PoseCtx c{sk, poseValues};
  for (const StudioSeqLayer& L : layers) AccumulatePose(c, q, p, L.seq, L.cycle, L.weight);
  WorldAndSkin(sk, q, p, skin, boneWorld);
}

void StudioBoneMerge(const StudioSkeleton& child, const StudioSkeleton& parent, const std::vector<float>& parentWorld,
                     std::vector<float>& skin) {
  const size_t nb = child.bones.size();
  skin.assign(nb * 12, 0.f);
  std::vector<Affine> world(nb);
  for (size_t b = 0; b < nb; b++) {
    const auto& bone = child.bones[b];
    int pi = -1;
    for (size_t j = 0; j < parent.bones.size(); j++)
      if (parent.bones[j].name == bone.name) {
        pi = (int)j;
        break;
      }
    if (pi >= 0 && parentWorld.size() >= (size_t)(pi + 1) * 12) {
      for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) world[b].m[r][c] = parentWorld[(size_t)pi * 12 + (size_t)r * 4 + (size_t)c];
    } else {
      const Affine local = FromQuatOffset(bone.quat[0], bone.quat[1], bone.quat[2], bone.quat[3], bone.pos);
      world[b] = bone.parent >= 0 && (size_t)bone.parent < b ? AffineMul(world[(size_t)bone.parent], local) : local;
    }
    Affine toBone;
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) toBone.m[r][c] = bone.poseToBone[r][c];
    const Affine sm = AffineMul(world[b], toBone);
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) skin[b * 12 + (size_t)r * 4 + (size_t)c] = sm.m[r][c];
  }
}

void StudioSkinBind(const StudioSkeleton& sk, const std::vector<Vec3>& bindPos,
                    const std::vector<Vec3>& bindNrm, const std::vector<float>& skin,
                    std::vector<Vec3>& pos, std::vector<Vec3>& nrm) {
  const size_t n = bindPos.size();
  pos.resize(n);
  nrm.resize(n);
  const size_t nb = skin.size() / 12;
  for (size_t i = 0; i < n; i++) {
    const Vec3 p0 = bindPos[i], n0 = i < bindNrm.size() ? bindNrm[i] : Vec3(0, 0, 1);
    Vec3 p(0, 0, 0), q(0, 0, 0);
    float total = 0.f;
    for (int k = 0; k < sk.vcount[i]; k++) {
      const int b = sk.vbone[i][(size_t)k];
      if (b < 0 || (size_t)b >= nb) continue;
      const float* m = &skin[(size_t)b * 12];
      const float w = sk.vweight[i][(size_t)k];
      p = p + Vec3(m[0] * p0.x + m[1] * p0.y + m[2] * p0.z + m[3], m[4] * p0.x + m[5] * p0.y + m[6] * p0.z + m[7],
                   m[8] * p0.x + m[9] * p0.y + m[10] * p0.z + m[11]) * w;
      q = q + Vec3(m[0] * n0.x + m[1] * n0.y + m[2] * n0.z, m[4] * n0.x + m[5] * n0.y + m[6] * n0.z,
                   m[8] * n0.x + m[9] * n0.y + m[10] * n0.z) * w;
      total += w;
    }
    if (total <= 1e-6f) { pos[i] = p0; nrm[i] = n0; continue; }
    pos[i] = p * (1.f / total);
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    nrm[i] = len > 1e-6f ? q * (1.f / len) : n0;
  }
}
void StudioSkin(const StudioSkeleton& sk, const std::vector<float>& skin, std::vector<Vec3>& pos,
                std::vector<Vec3>& nrm) {
  StudioSkinBind(sk, sk.bindPos, sk.bindNrm, skin, pos, nrm);
}

int StudioApplyFlex(const StudioModel& model, const std::map<std::string, float>& weights,
                    std::vector<Vec3>& pos, std::vector<Vec3>& nrm) {
  if (pos.size() != model.positions.size()) return 0;
  // controller values by the model's own names (case-insensitive)
  std::vector<float> controllers(model.flexControllers.size(), 0.f);
  for (size_t i = 0; i < model.flexControllers.size(); i++) {
    const std::string want = Lower(model.flexControllers[i]);
    for (const auto& [name, value] : weights)
      if (Lower(name) == want) { controllers[i] = std::clamp(value, 0.f, 1.f); break; }
  }
  // FlexRules: the small stack language from the MDL (CONST/FETCH/arithmetic).
  std::map<int, float> descWeights;
  for (const StudioFlexRule& rule : model.flexRules) {
    std::vector<float> st;
    for (const StudioFlexOp& op : rule.ops) {
      auto push = [&](float v) { st.push_back(v); };
      auto pop = [&]() { const float v = st.empty() ? 0.f : st.back(); if (!st.empty()) st.pop_back(); return v; };
      switch (op.op) {
        case 1: push(op.value); break;  // CONST
        case 2:  // FETCH1
        case 3:  // FETCH2
          push(op.index >= 0 && (size_t)op.index < controllers.size() ? controllers[(size_t)op.index] : 0.f);
          break;
        case 4: { const float b = pop(), a = pop(); push(a + b); break; }
        case 5: { const float b = pop(), a = pop(); push(a - b); break; }
        case 6: { const float b = pop(), a = pop(); push(a * b); break; }
        case 7: { const float b = pop(), a = pop(); push(std::fabs(b) < 1e-6f ? 0.f : a / b); break; }
        case 8: push(-pop()); break;
        case 9: push(std::exp(pop())); break;
        case 10: case 11: case 12: break;  // grouping/comma
        case 13: { const float b = pop(), a = pop(); push(std::max(a, b)); break; }
        case 14: { const float b = pop(), a = pop(); push(std::min(a, b)); break; }
        case 15: push(1.f - (op.index >= 0 && (size_t)op.index < controllers.size() ? controllers[(size_t)op.index] : 0.f)); break;
        case 16: push(op.index >= 0 && (size_t)op.index < controllers.size() ? controllers[(size_t)op.index] : 0.f); break;
        default: break;
      }
    }
    if (!st.empty()) descWeights[rule.flex] = std::max(descWeights[rule.flex], std::clamp(st.back(), 0.f, 1.f));
  }
  int active = 0;
  for (const StudioFlex& f : model.flexes) {
    float value = -1.f;
    auto dw = descWeights.find(f.desc);
    if (dw != descWeights.end()) value = dw->second;
    if (value < 0.f) {
      auto it = weights.find(f.name);
      if (it != weights.end()) {
        value = it->second;
      } else {
        const std::string want = Lower(f.name);
        for (const auto& [name, v] : weights)
          if (Lower(name) == want) { value = v; break; }
      }
    }
    if (value <= 0.f) continue;
    const float w = std::clamp(value, 0.f, 1.f);
    for (const StudioFlexVertex& v : f.verts) {
      if (v.vertex >= pos.size()) continue;
      pos[v.vertex] = pos[v.vertex] + v.pos * w;
      if (v.vertex < nrm.size()) nrm[v.vertex] = nrm[v.vertex] + v.nrm * w;
    }
    active++;
  }
  return active;
}

bool StudioAttachmentPoint(const StudioSkeleton& sk, const std::vector<float>& boneWorld, const std::string& name,
                           Vec3& out) {
  const std::string want = Lower(name);
  for (const auto& a : sk.attachments) {
    if (Lower(a.name) != want || a.bone < 0 || (size_t)(a.bone + 1) * 12 > boneWorld.size()) continue;
    const float* m = &boneWorld[(size_t)a.bone * 12];
    const Vec3 l(a.local[0][3], a.local[1][3], a.local[2][3]);
    out = Vec3(m[0] * l.x + m[1] * l.y + m[2] * l.z + m[3], m[4] * l.x + m[5] * l.y + m[6] * l.z + m[7],
               m[8] * l.x + m[9] * l.y + m[10] * l.z + m[11]);
    return true;
  }
  return false;
}

bool LoadStudioModel(const source::GameFileSystem& fs, const std::string& mdlPath, StudioModel& out,
                     std::string* err, bool idlePose, StudioSkeleton* skeleton) {
  out = StudioModel{};
  std::string base = mdlPath;
  std::replace(base.begin(), base.end(), '\\', '/');
  if (base.size() > 4 && Lower(base.substr(base.size() - 4)) == ".mdl") base.resize(base.size() - 4);

  std::vector<uint8_t> mdl, vvd, vtx;
  if (!fs.ReadFile(base + ".mdl", mdl)) return Fail(err, "missing " + base + ".mdl");
  if (!fs.ReadFile(base + ".vvd", vvd)) return Fail(err, "missing " + base + ".vvd");
  const char* vtxNames[] = {".dx90.vtx", ".dx80.vtx", ".sw.vtx", ".vtx"};
  bool haveVtx = false;
  for (const char* ext : vtxNames)
    if (fs.ReadFile(base + ext, vtx)) {
      haveVtx = true;
      break;
    }
  if (!haveVtx) return Fail(err, "missing " + base + ".dx90.vtx");

  mdlpp::StudioModel sm;
  if (!sm.open(mdl.data(), mdl.size(), vtx.data(), vtx.size(), vvd.data(), vvd.size()))
    return Fail(err, "cannot parse " + base + ".mdl");

  // LOD 0 vertices: the fixup table, when present, lists the vertices of each LOD
  std::vector<const mdlpp::VVD::Vertex*> verts;
  if (sm.vvd.fixups.empty()) {
    for (const auto& v : sm.vvd.vertices) verts.push_back(&v);
  } else {
    for (const auto& f : sm.vvd.fixups) {
      if (f.LOD < 0) continue;  // every fixup with LOD >= 0 belongs to LOD 0
      for (int k = 0; k < f.vertexCount; k++) {
        const size_t idx = (size_t)f.sourceVertexID + (size_t)k;
        if (idx < sm.vvd.vertices.size()) verts.push_back(&sm.vvd.vertices[idx]);
      }
    }
  }
  std::vector<int> vvdToOut(sm.vvd.vertices.size(), -1);
  out.positions.reserve(verts.size());
  out.normals.reserve(verts.size());
  out.uvs.reserve(verts.size() * 2);
  out.mins = Vec3(FLT_MAX, FLT_MAX, FLT_MAX);
  out.maxs = Vec3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
  for (const auto* v : verts) {
    const Vec3 p(v->position[0], v->position[1], v->position[2]);
    const size_t vvdIndex = (size_t)(v - sm.vvd.vertices.data());
    if (vvdIndex < vvdToOut.size()) vvdToOut[vvdIndex] = (int)out.positions.size();
    out.positions.push_back(p);
    out.normals.push_back(Vec3(v->normal[0], v->normal[1], v->normal[2]));
    out.uvs.push_back(v->uv[0]);
    out.uvs.push_back(v->uv[1]);
    out.mins = Vec3(std::min(out.mins.x, p.x), std::min(out.mins.y, p.y), std::min(out.mins.z, p.z));
    out.maxs = Vec3(std::max(out.maxs.x, p.x), std::max(out.maxs.y, p.y), std::max(out.maxs.z, p.z));
  }

  // flex controllers and the per-mesh flex vertex deltas (mstudioflex_t /
  // mstudiovertanim_t, fixed point scaled by vertAnimFixedPointScale)
  for (const auto& fc : sm.mdl.flexControllers) out.flexControllers.push_back(fc.name);
  for (const auto& fr : sm.mdl.flexRules) {
    StudioFlexRule rule;
    rule.flex = fr.flex;
    for (const auto& op : fr.ops) {
      StudioFlexOp o;
      o.op = op.op;
      if (op.op == mdlpp::MDL::FLEX_OP_CONST) o.value = op.d.value;
      else o.index = op.d.index;
      rule.ops.push_back(o);
    }
    out.flexRules.push_back(std::move(rule));
  }
  {
    const float fscale = sm.mdl.vertAnimFixedPointScale > 0.f ? sm.mdl.vertAnimFixedPointScale : 1.f;
    for (const auto& bp : sm.mdl.bodyParts) {
      for (const auto& model : bp.models) {
        for (const auto& mesh : model.meshes) {
          for (const auto& mf : mesh.flexes) {
            if (mf.flexDescIndex < 0 || (size_t)mf.flexDescIndex >= sm.mdl.flexDescs.size()) continue;
            StudioFlex sf;
            sf.name = sm.mdl.flexDescs[(size_t)mf.flexDescIndex];
            sf.desc = mf.flexDescIndex;
            sf.target0 = mf.target0;
            sf.target1 = mf.target1;
            sf.target2 = mf.target2;
            sf.target3 = mf.target3;
            auto addDelta = [&](uint16_t index, const int16_t d[3], const int16_t n[3]) {
              const size_t vi = (size_t)index + (size_t)mesh.verticesOffset + (size_t)model.verticesOffset;
              if (vi >= vvdToOut.size() || vvdToOut[vi] < 0) return;
              StudioFlexVertex fv;
              fv.vertex = (uint32_t)vvdToOut[vi];
              fv.pos = Vec3(d[0] * fscale, d[1] * fscale, d[2] * fscale);
              fv.nrm = Vec3(n[0] * fscale, n[1] * fscale, n[2] * fscale);
              sf.verts.push_back(fv);
            };
            for (const auto& va : mf.vertAnims)
              addDelta(va.index, va.delta.data(), va.ndelta.data());
            for (const auto& va : mf.vertAnimsWrinkle)
              addDelta(va.index, va.delta.data(), va.ndelta.data());
            if (!sf.verts.empty()) out.flexes.push_back(std::move(sf));
          }
        }
      }
    }
  }

  if (idlePose || skeleton) {
    StudioSkeleton local;
    StudioSkeleton& sk = skeleton ? *skeleton : local;
    // the animations kept in the external .ani file (animblocks): read before use
    auto loadAni = [&](mdlpp::MDL::MDL& m) {
      if (m.animationBlocks.size() < 2 || m.animationBlocksName.empty()) return;
      std::string ani = m.animationBlocksName;
      std::replace(ani.begin(), ani.end(), '\\', '/');
      std::vector<uint8_t> bytes;
      if (fs.ReadFile(ani, bytes) || fs.ReadFile("models/" + ani, bytes))
        m.loadAnimationBlocks(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
      else if (std::getenv("XS_VMDIAG"))
        std::printf("[anim] %s: missing\n", ani.c_str());
    };
    loadAni(sm.mdl);
    BuildSkeleton(sm, verts, out, sk);
    // $includemodel: the shared animation models (barney_animations.mdl,
    // humans/male_shared.mdl ...) add their animations and sequences after the
    // model's own; their bones are matched to this skeleton's by name
    std::vector<std::string> pending, done;
    for (const auto& inc : sm.mdl.includeModels) pending.push_back(inc.name);
    while (!pending.empty() && done.size() < 16) {
      std::string name = pending.back();
      pending.pop_back();
      std::replace(name.begin(), name.end(), '\\', '/');
      if (name.empty() || std::find(done.begin(), done.end(), Lower(name)) != done.end()) continue;
      done.push_back(Lower(name));
      std::vector<uint8_t> bytes;
      if (!fs.ReadFile(name, bytes) && !fs.ReadFile("models/" + name, bytes)) {
        if (std::getenv("XS_VMDIAG")) std::printf("[anim] include %s: missing\n", name.c_str());
        continue;
      }
      mdlpp::MDL::MDL inc;
      if (!inc.open(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size())) continue;
      loadAni(inc);
      std::vector<int> map(inc.bones.size(), -1);
      for (size_t i = 0; i < inc.bones.size(); i++)
        for (size_t j = 0; j < sk.bones.size(); j++)
          if (Lower(inc.bones[i].name) == Lower(sk.bones[j].name)) { map[i] = (int)j; break; }
      const size_t before = sk.sequences.size();
      AppendAnimations(inc, map, sk);
      if (std::getenv("XS_VMDIAG"))
        std::printf("[anim] include %s: %zu sequences\n", name.c_str(), sk.sequences.size() - before);
      for (const auto& more : inc.includeModels) pending.push_back(more.name);
    }
    if (idlePose) {  // the vertices at the first idle sequence's frame 0
      int seq = -1;
      for (size_t i = 0; i < sk.sequences.size() && seq < 0; i++)
        if (Lower(sk.sequences[i].label).rfind("idle", 0) == 0) seq = (int)i;
      if (seq < 0 && !sk.sequences.empty()) seq = 0;
      std::vector<float> skin;
      StudioPose(sk, seq, 0.f, skin);
      StudioSkin(sk, skin, out.positions, out.normals);
      out.mins = Vec3(FLT_MAX, FLT_MAX, FLT_MAX);
      out.maxs = Vec3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
      for (const Vec3& p : out.positions) {
        out.mins = Vec3(std::min(out.mins.x, p.x), std::min(out.mins.y, p.y), std::min(out.mins.z, p.z));
        out.maxs = Vec3(std::max(out.maxs.x, p.x), std::max(out.maxs.y, p.y), std::max(out.maxs.z, p.z));
      }
    }
  }

  // every LOD 0 mesh of every body part and model, in order: the numbering the
  // baked prop lighting uses
  std::vector<std::vector<int>> seqBase(sm.vtx.bodyParts.size());
  int seq = 0;
  for (size_t bp = 0; bp < sm.vtx.bodyParts.size(); bp++)
    for (const auto& vm : sm.vtx.bodyParts[bp].models) {
      seqBase[bp].push_back(seq);
      if (!vm.modelLODs.empty()) seq += (int)vm.modelLODs[0].meshes.size();
    }
  out.lod0MeshCount = seq;
  out.illumPosition = Vec3(sm.mdl.illuminationPosition[0], sm.mdl.illuminationPosition[1],
                           sm.mdl.illuminationPosition[2]);

  // the default body: model 0 of each body part, LOD 0 strips -> triangle lists
  const size_t nVerts = out.positions.size();
  for (size_t bp = 0; bp < sm.mdl.bodyParts.size() && bp < sm.vtx.bodyParts.size(); bp++) {
    const auto& mdlPart = sm.mdl.bodyParts[bp];
    const auto& vtxPart = sm.vtx.bodyParts[bp];
    if (mdlPart.models.empty() || vtxPart.models.empty()) continue;
    const auto& mdlModel = mdlPart.models[0];
    const auto& vtxModel = vtxPart.models[0];
    if (mdlModel.verticesCount == 0 || vtxModel.modelLODs.empty()) continue;
    const auto& lod = vtxModel.modelLODs[0];
    for (size_t mi = 0; mi < mdlModel.meshes.size() && mi < lod.meshes.size(); mi++) {
      const auto& mdlMesh = mdlModel.meshes[mi];
      StudioMesh mesh;
      mesh.material = mdlMesh.material;
      if (!seqBase[bp].empty()) mesh.hwSeq = seqBase[bp][0] + (int)mi;
      for (const auto& group : lod.meshes[mi].stripGroups) {
        auto vertexOf = [&](int i) -> uint32_t {
          return (uint32_t)(group.vertices.at((size_t)i).meshVertexID + mdlMesh.verticesOffset +
                            mdlModel.verticesOffset);
        };
        for (size_t k = 0; k < group.vertices.size(); k++) mesh.hwVerts.push_back(vertexOf((int)k));
        for (const auto& strip : group.strips) {
          const auto& ix = strip.indices;
          if (strip.flags & mdlpp::VTX::Strip::FLAG_IS_TRILIST) {
            for (size_t i = 0; i + 2 < ix.size(); i += 3) {
              mesh.indices.push_back(vertexOf(ix[i]));
              mesh.indices.push_back(vertexOf(ix[i + 1]));
              mesh.indices.push_back(vertexOf(ix[i + 2]));
            }
          } else {  // triangle strip: alternate the winding
            for (size_t i = 0; i + 2 < ix.size(); i++) {
              const uint32_t a = vertexOf(ix[i]), b = vertexOf(ix[i + 1]), c = vertexOf(ix[i + 2]);
              if (i & 1) {
                mesh.indices.push_back(b);
                mesh.indices.push_back(a);
              } else {
                mesh.indices.push_back(a);
                mesh.indices.push_back(b);
              }
              mesh.indices.push_back(c);
            }
          }
        }
      }
      // indices outside the vertex list mean a damaged file: drop the mesh
      bool ok = !mesh.indices.empty();
      for (uint32_t i : mesh.indices)
        if (i >= nVerts) ok = false;
      if (ok) out.meshes.push_back(std::move(mesh));
    }
  }

  for (const auto& m : sm.mdl.materials) out.materials.push_back(m.name);
  for (const auto& d : sm.mdl.materialDirectories) out.materialDirs.push_back(CleanDir(d));
  out.skins = sm.mdl.skins;
  if (out.meshes.empty()) return Fail(err, base + ".mdl has no drawable mesh");
  return true;
}

bool LoadStudioCollision(const source::GameFileSystem& fs, const std::string& mdlPath,
                         std::vector<StudioHull>& out, std::string* err) {
  out.clear();
  std::string base = mdlPath;
  std::replace(base.begin(), base.end(), '\\', '/');
  if (base.size() > 4 && Lower(base.substr(base.size() - 4)) == ".mdl") base.resize(base.size() - 4);
  std::vector<uint8_t> bytes;
  if (!fs.ReadFile(base + ".phy", bytes)) return Fail(err, "no " + base + ".phy");
  try {
    PhyParser::Phy phy(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()),
                                                  bytes.size()));
    for (const auto& solid : phy.getSolids()) {
      StudioHull h;
      h.points.reserve(solid.vertices.size());
      for (const auto& v : solid.vertices) h.points.push_back(IvpToEngine(v.x, v.y, v.z));
      for (uint16_t i : solid.indices)
        if (i < h.points.size()) h.tris.push_back(i);
      h.tris.resize(h.tris.size() / 3 * 3);
      if (h.points.size() >= 4 && h.tris.size() >= 12) out.push_back(std::move(h));
    }
  } catch (const std::exception& e) {
    return Fail(err, base + ".phy: " + e.what());
  }
  return !out.empty() || Fail(err, base + ".phy has no convex pieces");
}

bool LoadStudioPhysics(const source::GameFileSystem& fs, const std::string& mdlPath,
                       std::vector<StudioHull>& hulls, StudioPhysInfo& info, std::string* err) {
  info = StudioPhysInfo{};
  if (!LoadStudioCollision(fs, mdlPath, hulls, err)) return false;
  std::string base = mdlPath;
  std::replace(base.begin(), base.end(), '\\', '/');
  if (base.size() > 4 && Lower(base.substr(base.size() - 4)) == ".mdl") base.resize(base.size() - 4);
  std::vector<uint8_t> bytes;
  if (!fs.ReadFile(base + ".phy", bytes)) return true;
  try {
    PhyParser::Phy phy(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()),
                                                  bytes.size()));
    const auto& ts = phy.getTextSection();
    bool first = true;
    for (const auto& [idx, sol] : ts.solids) {
      info.mass += sol.mass;
      info.solids++;
      if (first) {
        info.surfaceprop = sol.surfaceProperties;
        info.damping = sol.damping;
        info.rotdamping = sol.rotationDamping;
        first = false;
      }
    }
    if (ts.editParams.totalMass > 0.f && info.mass <= 0.f) info.mass = ts.editParams.totalMass;
  } catch (const std::exception&) {
  }
  return true;
}

bool LoadStudioRagdoll(const source::GameFileSystem& fs, const std::string& mdlPath, StudioRagdoll& out,
                       std::string* err) {
  out = StudioRagdoll{};
  std::string base = mdlPath;
  std::replace(base.begin(), base.end(), '\\', '/');
  if (base.size() > 4 && Lower(base.substr(base.size() - 4)) == ".mdl") base.resize(base.size() - 4);
  std::vector<uint8_t> bytes;
  if (!fs.ReadFile(base + ".phy", bytes)) return Fail(err, "no " + base + ".phy");
  try {
    PhyParser::Phy phy(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()),
                                                  bytes.size()));
    const auto& ts = phy.getTextSection();
    std::map<uint32_t, size_t> partOf;  // solid index -> part
    for (const auto& [idx, sol] : ts.solids) {
      partOf[idx] = out.parts.size();
      StudioRagdoll::Part p;
      p.bone = sol.name;
      p.parent = sol.parentName;
      p.mass = sol.mass;
      p.surfaceprop = sol.surfaceProperties;
      p.damping = sol.damping;
      p.rotdamping = sol.rotationDamping;
      out.parts.push_back(std::move(p));
    }
    for (const auto& piece : phy.getSolids()) {
      auto it = partOf.find((uint32_t)piece.surfaceIndex);
      if (it == partOf.end()) continue;
      StudioHull h;
      for (const auto& v : piece.vertices) h.points.push_back(IvpToEngine(v.x, v.y, v.z));
      for (uint16_t i : piece.indices)
        if (i < h.points.size()) h.tris.push_back(i);
      h.tris.resize(h.tris.size() / 3 * 3);
      if (h.points.size() >= 4 && h.tris.size() >= 12) out.parts[it->second].hulls.push_back(std::move(h));
    }
    for (const auto& c : ts.ragdollConstraints) {
      auto pa = partOf.find(c.parentIndex), ch = partOf.find(c.childIndex);
      if (pa == partOf.end() || ch == partOf.end()) continue;
      StudioRagdoll::Joint j;
      j.parent = (int)pa->second;
      j.child = (int)ch->second;
      j.min[0] = c.xMin; j.max[0] = c.xMax; j.friction[0] = c.xFriction;
      j.min[1] = c.yMin; j.max[1] = c.yMax; j.friction[1] = c.yFriction;
      j.min[2] = c.zMin; j.max[2] = c.zMax; j.friction[2] = c.zFriction;
      out.joints.push_back(j);
    }
  } catch (const std::exception& e) {
    return Fail(err, base + ".phy: " + e.what());
  }
  return out.parts.size() > 1 || Fail(err, base + ".phy is not jointed");
}

std::vector<std::string> StudioMaterialCandidates(const StudioModel& m, int materialRef, int skin) {
  int material = materialRef;
  if (!m.skins.empty()) {
    const auto& table = m.skins[(size_t)std::clamp(skin, 0, (int)m.skins.size() - 1)];
    if (materialRef >= 0 && (size_t)materialRef < table.size()) material = table[(size_t)materialRef];
  }
  std::vector<std::string> out;
  if (material < 0 || (size_t)material >= m.materials.size()) return out;
  std::string name = m.materials[(size_t)material];
  std::replace(name.begin(), name.end(), '\\', '/');
  for (const std::string& d : m.materialDirs) out.push_back(d.empty() ? name : d + "/" + name);
  out.push_back(name);
  // HL2's view-model hand material is shared by every v_ weapon and lives in
  // models/weapons/v_hand; a model whose $cdmaterials list names only its own
  // folder (GMod's v_superphyscannon does) still needs the hand sheet.
  if (name.rfind("v_hand", 0) == 0) out.push_back("models/weapons/v_hand/" + name);
  return out;
}

}  // namespace xs
