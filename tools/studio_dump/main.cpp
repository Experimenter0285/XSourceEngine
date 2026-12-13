// xsource: studio model dumper for golden reference testing.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>
#include <memory>

#include "xsource/studio_model.hpp"
#include "xsource/source_fs.hpp"

namespace xs {

void DumpVec3(const char* label, const Vec3& v) {
    std::printf("%s: %.6f %.6f %.6f\n", label, (double)v.x, (double)v.y, (double)v.z);
}

void DumpQuat(const char* label, const float q[4]) {
    std::printf("%s: %.6f %.6f %.6f %.6f\n", label, (double)q[0], (double)q[1], (double)q[2], (double)q[3]);
}

void DumpMatrix3x4(const char* label, const float m[3][4]) {
    std::printf("%s:\n", label);
    for (int r = 0; r < 3; r++) {
        std::printf("  %.6f %.6f %.6f %.6f\n", (double)m[r][0], (double)m[r][1], (double)m[r][2], (double)m[r][3]);
    }
}

void DumpStudioModel(const StudioModel& model) {
    std::printf("=== STUDIO_MODEL ===\n");
    std::printf("vertex_count: %zu\n", model.positions.size());
    std::printf("min: %.6f %.6f %.6f\n", (double)model.mins.x, (double)model.mins.y, (double)model.mins.z);
    std::printf("max: %.6f %.6f %.6f\n", (double)model.maxs.x, (double)model.maxs.y, (double)model.maxs.z);
    std::printf("illum_position: %.6f %.6f %.6f\n", (double)model.illumPosition.x, (double)model.illumPosition.y, (double)model.illumPosition.z);
    std::printf("lod0_mesh_count: %d\n", model.lod0MeshCount);
    std::printf("materials: %zu\n", model.materials.size());
    for (size_t i = 0; i < model.materials.size(); i++) {
        std::printf("  material[%zu]: %s\n", i, model.materials[i].c_str());
    }
    std::printf("material_dirs: %zu\n", model.materialDirs.size());
    for (size_t i = 0; i < model.materialDirs.size(); i++) {
        std::printf("  material_dir[%zu]: %s\n", i, model.materialDirs[i].c_str());
    }
    std::printf("skins: %zu\n", model.skins.size());
    for (size_t s = 0; s < model.skins.size(); s++) {
        std::printf("  skin[%zu]: %zu entries\n", s, model.skins[s].size());
        for (size_t e = 0; e < model.skins[s].size(); e++) {
            std::printf("    [%zu] = %d\n", e, model.skins[s][e]);
        }
    }
    std::printf("meshes: %zu\n", model.meshes.size());
    for (size_t m = 0; m < model.meshes.size(); m++) {
        const auto& mesh = model.meshes[m];
        std::printf("  mesh[%zu]: material=%d hwSeq=%d hwVerts=%zu indices=%zu\n",
                    m, mesh.material, mesh.hwSeq, mesh.hwVerts.size(), mesh.indices.size());
    }
    std::printf("vertices:\n");
    for (size_t v = 0; v < model.positions.size(); v++) {
        std::printf("  v[%zu]: pos=(%.6f,%.6f,%.6f) nrm=(%.6f,%.6f,%.6f) uv=(%.6f,%.6f)\n",
                    v,
                    (double)model.positions[v].x, (double)model.positions[v].y, (double)model.positions[v].z,
                    (double)model.normals[v].x, (double)model.normals[v].y, (double)model.normals[v].z,
                    (double)model.uvs[v*2], (double)model.uvs[v*2+1]);
    }
}

void DumpStudioSkeleton(const StudioSkeleton& sk) {
    std::printf("=== STUDIO_SKELETON ===\n");
    std::printf("bones: %zu\n", sk.bones.size());
    for (size_t b = 0; b < sk.bones.size(); b++) {
        const auto& bone = sk.bones[b];
        std::printf("  bone[%zu]: name=%s parent=%d\n", b, bone.name.c_str(), bone.parent);
        DumpVec3("    pos", bone.pos);
        DumpQuat("    quat", bone.quat);
        DumpVec3("    euler", bone.euler);
        DumpMatrix3x4("    poseToBone", bone.poseToBone);
    }
    std::printf("attachments: %zu\n", sk.attachments.size());
    for (size_t a = 0; a < sk.attachments.size(); a++) {
        const auto& at = sk.attachments[a];
        std::printf("  attachment[%zu]: name=%s bone=%d\n", a, at.name.c_str(), at.bone);
        DumpMatrix3x4("    local", at.local);
    }
    std::printf("pose_params: %zu\n", sk.poseParams.size());
    for (size_t p = 0; p < sk.poseParams.size(); p++) {
        std::printf("  pose_param[%zu]: name=%s start=%.6f end=%.6f\n",
                    p, sk.poseParams[p].c_str(), (double)sk.poseStart[p], (double)sk.poseEnd[p]);
    }
    std::printf("animations: %zu\n", sk.anims.size());
    for (size_t a = 0; a < sk.anims.size(); a++) {
        const auto& anim = sk.anims[a];
        std::printf("  anim[%zu]: fps=%.3f frames=%d sampled=%s delta=%s tracks=%zu\n",
                    a, (double)anim.fps, anim.frames,
                    anim.tracks.empty() ? "false" : (anim.tracks[0].sampled ? "true" : "false"),
                    anim.tracks.empty() ? "false" : (anim.tracks[0].delta ? "true" : "false"),
                    anim.tracks.size());
        for (size_t t = 0; t < anim.tracks.size(); t++) {
            const auto& tr = anim.tracks[t];
            std::printf("    track[%zu]: bone=%d sampled=%s delta=%s rawRot=%s rawPos=%s animRot=%s animPos=%s\n",
                        t, tr.bone, tr.sampled ? "true" : "false", tr.delta ? "true" : "false",
                        tr.rawRot ? "true" : "false", tr.rawPos ? "true" : "false",
                        tr.animRot ? "true" : "false", tr.animPos ? "true" : "false");
            if (tr.sampled) {
                std::printf("      quats: %zu, pos: %zu\n", tr.quats.size(), tr.pos.size());
            } else {
                if (tr.rawRot) DumpQuat("      rawQuat", tr.rawQuat);
                if (tr.rawPos) DumpVec3("      rawPos3", tr.rawPos3);
                DumpVec3("      baseEuler", tr.baseEuler);
                DumpVec3("      basePos", tr.basePos);
                std::printf("      rot: %zu, pos: %zu\n", tr.rot.size(), tr.pos.size());
            }
        }
    }
    std::printf("sequences: %zu\n", sk.sequences.size());
    for (size_t s = 0; s < sk.sequences.size(); s++) {
        const auto& seq = sk.sequences[s];
        std::printf("  sequence[%zu]: label=%s activity=%s delta=%s loop=%s\n",
                    s, seq.label.c_str(), seq.activity.c_str(), seq.delta ? "true" : "false", seq.loop ? "true" : "false");
        std::printf("    flags=0x%x anim=%d weights=%zu blend=%zu groups=(%d,%d) params=(%d,%d)\n",
                    seq.flags, seq.anim, seq.weights.size(), seq.blend.size(), seq.groups[0], seq.groups[1],
                    seq.param[0], seq.param[1]);
        std::printf("    paramStart=(%.3f,%.3f) paramEnd=(%.3f,%.3f)\n",
                    (double)seq.paramStart[0], (double)seq.paramStart[1],
                    (double)seq.paramEnd[0], (double)seq.paramEnd[1]);
        std::printf("    autoLayers: %zu\n", seq.autoLayers.size());
        for (size_t al = 0; al < seq.autoLayers.size(); al++) {
            const auto& L = seq.autoLayers[al];
            std::printf("      autoLayer[%zu]: seq=%d flags=0x%x start=%.3f peak=%.3f tail=%.3f end=%.3f pose=%d\n",
                        al, L.seq, L.flags, (double)L.start, (double)L.peak, (double)L.tail, (double)L.end, L.pose);
        }
        std::printf("    events: %zu\n", seq.events.size());
        for (size_t e = 0; e < seq.events.size(); e++) {
            std::printf("      event[%zu]: cycle=%.3f event=%d options=%s\n",
                        e, (double)seq.events[e].cycle, seq.events[e].event, seq.events[e].options.c_str());
        }
    }
    std::printf("vertex bone weights:\n");
    for (size_t v = 0; v < sk.vbone.size(); v++) {
        std::printf("  vbone[%zu]: count=%d bones=(%d,%d,%d) weights=(%.3f,%.3f,%.3f)\n",
                    v, sk.vcount[v],
                    sk.vbone[v][0], sk.vbone[v][1], sk.vbone[v][2],
                    (double)sk.vweight[v][0], (double)sk.vweight[v][1], (double)sk.vweight[v][2]);
    }
    std::printf("bind positions: %zu\n", sk.bindPos.size());
    std::printf("bind normals: %zu\n", sk.bindNrm.size());
}

void DumpStudioHull(const StudioHull& h) {
    std::printf("  hull: points=%zu tris=%zu\n", h.points.size(), h.tris.size() / 3);
    for (size_t p = 0; p < h.points.size(); p++) {
        std::printf("    point[%zu]: %.6f %.6f %.6f\n", p, (double)h.points[p].x, (double)h.points[p].y, (double)h.points[p].z);
    }
    for (size_t t = 0; t + 2 < h.tris.size(); t += 3) {
        std::printf("    tri[%zu]: %d %d %d\n", t/3, h.tris[t], h.tris[t+1], h.tris[t+2]);
    }
}

void DumpStudioRagdoll(const StudioRagdoll& rd) {
    std::printf("=== STUDIO_RAGDOLL ===\n");
    std::printf("parts: %zu\n", rd.parts.size());
    for (size_t p = 0; p < rd.parts.size(); p++) {
        const auto& part = rd.parts[p];
        std::printf("  part[%zu]: bone=%s parent=%s mass=%.3f surfaceprop=%s damping=%.3f rotdamping=%.3f hulls=%zu\n",
                    p, part.bone.c_str(), part.parent.c_str(), (double)part.mass, part.surfaceprop.c_str(),
                    (double)part.damping, (double)part.rotdamping, part.hulls.size());
        for (size_t h = 0; h < part.hulls.size(); h++) {
            DumpStudioHull(part.hulls[h]);
        }
    }
    std::printf("joints: %zu\n", rd.joints.size());
    for (size_t j = 0; j < rd.joints.size(); j++) {
        const auto& joint = rd.joints[j];
        std::printf("  joint[%zu]: parent=%d child=%d\n", j, joint.parent, joint.child);
        for (int k = 0; k < 3; k++) {
            std::printf("    axis[%d]: min=%.3f max=%.3f friction=%.3f\n", k,
                        (double)joint.min[k], (double)joint.max[k], (double)joint.friction[k]);
        }
    }
}

void DumpStudioPhysInfo(const StudioPhysInfo& info) {
    std::printf("=== STUDIO_PHYS_INFO ===\n");
    std::printf("mass: %.6f\n", (double)info.mass);
    std::printf("solids: %d\n", info.solids);
    std::printf("surfaceprop: %s\n", info.surfaceprop.c_str());
    std::printf("damping: %.6f\n", (double)info.damping);
    std::printf("rotdamping: %.6f\n", (double)info.rotdamping);
}

} // namespace xs

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s <model_path>\n", argv[0]);
        std::fprintf(stderr, "Example: %s models/weapons/v_pistol.mdl\n", argv[0]);
        return 1;
    }

    const std::string modelPath = argv[1];
    std::string base = modelPath;
    std::replace(base.begin(), base.end(), '\\', '/');
    if (base.size() > 4) {
        std::string lower = base.substr(base.size() - 4);
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower == ".mdl") base.resize(base.size() - 4);
    }

    // Set up filesystem to read from HL2 game directory
    const char* hl2Path = std::getenv("HL2_PATH");
    if (!hl2Path) hl2Path = "../00_TEST_GAMES/Half-Life 2/hl2";

    xs::source::GameFileSystem fs;
    std::string err;
    if (!fs.OpenGame(hl2Path, &err)) {
        std::fprintf(stderr, "Failed to open game %s: %s\n", hl2Path, err.c_str());
        return 1;
    }

    xs::StudioModel model;
    xs::StudioSkeleton skeleton;

    if (!xs::LoadStudioModel(fs, base, model, &err, false, &skeleton)) {
        std::fprintf(stderr, "Failed to load model %s: %s\n", modelPath.c_str(), err.c_str());
        return 1;
    }

    xs::DumpStudioModel(model);
    xs::DumpStudioSkeleton(skeleton);

    // Load and dump physics
    std::vector<xs::StudioHull> hulls;
    xs::StudioPhysInfo physInfo;
    if (xs::LoadStudioPhysics(fs, base, hulls, physInfo, &err)) {
        std::printf("=== PHYSICS_HULLS ===\n");
        std::printf("hulls: %zu\n", hulls.size());
        for (size_t h = 0; h < hulls.size(); h++) {
            std::printf("  hull[%zu]:\n", h);
            xs::DumpStudioHull(hulls[h]);
        }
        xs::DumpStudioPhysInfo(physInfo);
    }

    xs::StudioRagdoll ragdoll;
    if (xs::LoadStudioRagdoll(fs, base, ragdoll, &err)) {
        xs::DumpStudioRagdoll(ragdoll);
    }

    return 0;
}