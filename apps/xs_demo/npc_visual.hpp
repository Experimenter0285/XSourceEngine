// xs_demo: an NPC character studio model drawn in the world, with a skeleton
// pose, flex-modified bind vertices and per-frame CPU skinning. This replaces
// the prop dummy for NPC agents that carry a character model.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "xsource/rhi.hpp"
#include "xsource/source_fs.hpp"
#include "xsource/studio_model.hpp"
#include "xsource/xworld.hpp"

namespace xs::demo {

class NpcVisual {
 public:
  using TextureFn = std::function<uint32_t(const std::string&)>;

  // the character model an actor name selects (HL2's cast); unknown names fall
  // back to a citizen so every NPC still has a character mesh.
  static std::string PreferredModel(const std::string& name) {
    std::string n = name;
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
    if (has("alyx")) return "models/alyx.mdl";
    if (has("barney")) return "models/barney.mdl";
    if (has("kleiner")) return "models/kleiner.mdl";
    if (has("mossman")) return "models/mossman.mdl";
    if (has("eli")) return "models/eli.mdl";
    if (has("gman") || has("g-man")) return "models/gman.mdl";
    if (has("metrocop") || has("police")) return "models/police.mdl";
    if (has("combine") || has("soldier")) return "models/combine_soldier.mdl";
    if (has("zombie")) return "models/zombie/classic.mdl";
    if (has("headcrab")) return "models/headcrabclassic.mdl";
    if (has("antlion")) return "models/antlion.mdl";
    if (has("vortigaunt")) return "models/vortigaunt.mdl";
    if (has("manhack")) return "models/manhack.mdl";
    if (has("turret")) return "models/turret_floor.mdl";
    if (has("strider")) return "models/strider.mdl";
    // HL2's citizens live in models/humans/group01 (models/citizen_sheet.mdl
    // is a Garry's Mod-only sheet model and does not exist in plain HL2)
    if (has("citizen")) return "models/humans/group01/male_01.mdl";
    return "models/humans/group01/male_01.mdl";
  }

  ~NpcVisual() { Clear(nullptr); }

  void Clear(rhi::IRenderer* rend) {
    for (auto& [k, m] : models_)
      if (m)
        for (Part& p : m->parts)
          if (rend && p.mesh) rend->DestroyMesh(p.mesh);
    models_.clear();
  }

  bool Ready(rhi::IRenderer* rend, const source::GameFileSystem& fs, const std::string& path,
             const TextureFn& texture) {
    auto it = models_.find(path);
    if (it != models_.end()) return it->second != nullptr;
    auto m = Load(rend, fs, path, texture);
    models_[path] = std::move(m);
    return models_[path] != nullptr;
  }

  // Pose, skin and draw. `update` is the animation/upload throttle: every
  // frame still draws the existing mesh, but the CPU pose/skin/upload runs at
  // npc_anim_fps (20 Hz by default) instead of once per render frame.
  void Draw(rhi::IRenderer* rend, const std::string& path, const Vec3& origin, float yawDeg,
            const std::map<std::string, float>& flex, const std::string& gesture,
            const std::string& sequence, double now, const Mat4& vp, const Vec3 cube[6],
            bool haveCube, bool update = true) {
    Model* mp = Find(path);
    if (!mp) return;
    Model& m = *mp;
    if (!update && !m.parts.empty()) {
      for (Part& part : m.parts) rend->DrawLitMesh(part.mesh, part.tex, 0, vp);
      return;
    }
    int seq = -1;
    if (!gesture.empty()) seq = m.sk.FindSequence(gesture);
    if (seq < 0 && !sequence.empty()) seq = m.sk.FindSequence(sequence);
    if (seq < 0) seq = m.sk.FindSequence("ACT_IDLE");
    if (seq < 0) seq = m.sk.FindSequence("idle");
    if (seq < 0 && !m.sk.sequences.empty()) seq = 0;
    float frame = 0.f;
    if (seq >= 0) {
      const float dur = m.sk.Duration(seq);
      const int an = m.sk.sequences[(size_t)seq].anim;
      const float fps = an >= 0 && (size_t)an < m.sk.anims.size() ? m.sk.anims[(size_t)an].fps : 30.f;
      frame = dur > 0.f ? (float)(std::fmod(now * fps, dur * fps)) : 0.f;
    }
    // Every idle NPC of a model uses the same global animation clock. Cache the
    // posed/skinned model-space vertices at 15 Hz and share them: CPU skinning
    // used to run once per agent per frame and was the main frame cost on maps
    // with a dozen citizens/combine. Flexed actors still skin per agent.
    const bool useFlex = !flex.empty();
    const long poseKey = (long)std::floor(now * 15.0);
    const std::vector<Vec3>* posedPtr = nullptr;
    const std::vector<Vec3>* posedNPtr = nullptr;
    std::vector<Vec3> flexPosed, flexPosedN;
    if (!useFlex && seq == m.poseSeq && poseKey == m.poseKey && !m.posePosed.empty()) {
      posedPtr = &m.posePosed;
      posedNPtr = &m.posePosedN;
    } else {
      std::vector<float> skin;
      const std::vector<Vec3>* bindPos = &m.sk.bindPos;
      const std::vector<Vec3>* bindNrm = &m.sk.bindNrm;
      std::vector<Vec3> flexBind, flexBindN;
      if (useFlex) {
        flexBind = m.sk.bindPos;
        flexBindN = m.sk.bindNrm;
        StudioApplyFlex(m.studio, flex, flexBind, flexBindN);
        bindPos = &flexBind;
        bindNrm = &flexBindN;
      }
      if (seq >= 0) StudioPose(m.sk, seq, frame, skin, nullptr);
      skin.resize(std::max<size_t>(skin.size(), m.sk.bones.size() * 12), 0.f);
      if (skin.size() < m.sk.bones.size() * 12) {
        // an unposed skeleton: identity transforms
        for (size_t b = 0; b < m.sk.bones.size(); b++) {
          float* t = &skin[b * 12];
          t[0] = t[5] = t[10] = 1.f;
          t[3] = m.sk.bones[b].pos.x; t[7] = m.sk.bones[b].pos.y; t[11] = m.sk.bones[b].pos.z;
        }
      }
      if (useFlex) {
        StudioSkinBind(m.sk, *bindPos, *bindNrm, skin, flexPosed, flexPosedN);
        posedPtr = &flexPosed;
        posedNPtr = &flexPosedN;
      } else {
        StudioSkinBind(m.sk, *bindPos, *bindNrm, skin, m.posePosed, m.posePosedN);
        m.poseSeq = seq;
        m.poseKey = poseKey;
        posedPtr = &m.posePosed;
        posedNPtr = &m.posePosedN;
      }
    }
    const std::vector<Vec3>& posed = *posedPtr;
    const std::vector<Vec3>& posedN = *posedNPtr;
    const float yaw = yawDeg * 3.14159265f / 180.f;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    for (size_t pi = 0; pi < m.pieces.size(); pi++) {
      const Piece& pc = m.pieces[pi];
      Part& part = m.parts[pi];
      part.world.resize(pc.src.size() * 10);
      for (size_t k = 0; k < pc.src.size(); k++) {
        const uint32_t vi = pc.src[k];
        const Vec3 p = vi < posed.size() ? posed[vi] : m.studio.positions[vi];
        const Vec3 n = vi < posedN.size() ? posedN[vi] : Vec3(0, 0, 1);
        const Vec3 wp(origin.x + cy * p.x - sy * p.y, origin.y + sy * p.x + cy * p.y, origin.z + p.z);
        const Vec3 wn(cy * n.x - sy * n.y, sy * n.x + cy * n.y, n.z);
        Vec3 col(0.7f, 0.7f, 0.7f);
        if (haveCube) {
          const Vec3 L = AmbientLight(cube, wn);
          auto gamma = [](float v) { return std::min(std::pow(std::max(v, 0.f), 1.f / 2.2f), 2.f); };
          col = Vec3(gamma(L.x), gamma(L.y), gamma(L.z));
        }
        float* w = &part.world[k * 10];
        w[0] = wp.x; w[1] = wp.y; w[2] = wp.z; w[3] = pc.uv[k * 2]; w[4] = pc.uv[k * 2 + 1];
        w[5] = col.x; w[6] = col.y; w[7] = col.z; w[8] = 0.f; w[9] = 0.f;
      }
      rend->UpdateDynamicMesh(part.mesh, part.world.data(), part.world.size() * sizeof(float),
                              pc.idx.data(), pc.idx.size());
    }
    for (Part& part : m.parts) rend->DrawLitMesh(part.mesh, part.tex, 0, vp);
  }

 private:
  struct Piece {
    std::vector<uint32_t> src;
    std::vector<float> uv;
    std::vector<uint32_t> idx;
  };
  struct Part {
    uint32_t mesh = 0, tex = 0;
    std::vector<float> world;
  };
  struct Model {
    StudioModel studio;
    StudioSkeleton sk;
    std::vector<Piece> pieces;
    std::vector<Part> parts;
    // the 15 Hz model-space skin cache shared by unflexed agents
    int poseSeq = -1;
    long poseKey = -1;
    std::vector<Vec3> posePosed, posePosedN;
  };
  Model* Find(const std::string& path) {
    auto it = models_.find(path);
    return it == models_.end() || !it->second ? nullptr : it->second.get();
  }
  static std::unique_ptr<Model> Load(rhi::IRenderer* rend, const source::GameFileSystem& fs,
                                     const std::string& path, const TextureFn& texture) {
    auto m = std::make_unique<Model>();
    std::string err;
    if (!LoadStudioModel(fs, path, m->studio, &err, false, &m->sk)) {
      std::printf("[npc] %s: %s\n", path.c_str(), err.c_str());
      return nullptr;
    }
    for (const StudioMesh& mesh : m->studio.meshes) {
      Piece pc;
      std::vector<int64_t> remap(m->studio.positions.size(), -1);
      for (uint32_t vi : mesh.indices) {
        if (vi >= m->studio.positions.size()) continue;
        if (remap[vi] < 0) {
          remap[vi] = (int64_t)pc.src.size();
          pc.src.push_back(vi);
          pc.uv.push_back(m->studio.uvs[vi * 2]);
          pc.uv.push_back(m->studio.uvs[vi * 2 + 1]);
        }
        pc.idx.push_back((uint32_t)remap[vi]);
      }
      if (pc.idx.empty()) continue;
      Part part;
      std::string tried;
      for (const std::string& c : StudioMaterialCandidates(m->studio, mesh.material, 0)) {
        if (!tried.empty()) tried += ", ";
        tried += c;
        if (uint32_t t = texture ? texture(c) : 0) { part.tex = t; break; }
      }
      if (!part.tex)
        std::printf("[npc] %s: mesh %d has no material (tried %s)\n", path.c_str(), mesh.material,
                    tried.c_str());
      part.mesh = rend->CreateDynamicMesh(pc.src.size() * 10 * sizeof(float), pc.idx.size());
      if (!part.mesh) continue;
      m->pieces.push_back(std::move(pc));
      m->parts.push_back(std::move(part));
    }
    if (m->parts.empty()) return nullptr;
    std::printf("[npc] model %s: %zu meshes, %zu sequences, %zu bones\n", path.c_str(), m->parts.size(),
                m->sk.sequences.size(), m->sk.bones.size());
    return m;
  }

  std::map<std::string, std::unique_ptr<Model>> models_;
};

}  // namespace xs::demo
