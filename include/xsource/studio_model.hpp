// xsource: Source studio models (MDL + VVD + VTX) read from the game's files and
// baked for drawing: the vertices of LOD 0 and one index list per mesh, for the
// default body (model 0 of every body part). Parsing is mdlpp (sourcepp, MIT).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <array>
#include <map>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/source_fs.hpp"

namespace xs {

struct StudioMesh {
  int material = 0;               // index into the model's material references
  std::vector<uint32_t> indices;  // triangles into StudioModel::positions
  // the mesh's LOD 0 hardware vertices (the strip groups' vertex lists, in order),
  // as indices into positions: baked prop lighting (sp_N.vhv) has one colour each
  std::vector<uint32_t> hwVerts;
  int hwSeq = -1;                 // the mesh's place among all LOD 0 meshes of the model
};

struct StudioFlexVertex {
  uint32_t vertex = 0;   // index into StudioModel::positions
  Vec3 pos;              // model-space delta
  Vec3 nrm;
};
struct StudioFlex {
  std::string name;
  int desc = -1;  // index into the model's flex descriptors
  float target0 = 0.f, target1 = 1.f, target2 = 1.f, target3 = 0.f;
  std::vector<StudioFlexVertex> verts;
};
struct StudioFlexOp {
  int op = 0;
  int index = 0;
  float value = 0.f;
};
struct StudioFlexRule {
  int flex = -1;  // flex descriptor index
  std::vector<StudioFlexOp> ops;
};

struct StudioModel {
  std::vector<Vec3> positions;
  std::vector<Vec3> normals;
  std::vector<float> uvs;                      // two per vertex
  std::vector<StudioMesh> meshes;
  std::vector<std::string> materials;          // texture names of the model
  std::vector<std::string> flexControllers;    // the model's flex controller names
  std::vector<StudioFlexRule> flexRules;       // controller expression -> flex desc
  std::vector<StudioFlex> flexes;              // flex desc -> model-space vertex deltas
  std::vector<std::string> materialDirs;       // $cdmaterials folders
  std::vector<std::vector<int16_t>> skins;     // skin -> material reference -> material
  Vec3 mins, maxs;                             // the vertices' bounding box
  Vec3 illumPosition;                          // where the model is lit from (model space)
  int lod0MeshCount = 0;                       // LOD 0 meshes over every body part and model
};

// Loads `mdlPath` ("models/....mdl") with its .vvd and .dx90/.dx80/.sw .vtx files.
// A model's skeleton and animations, for posing it at any frame of any sequence
// (Source's bone setup: the tracks are offsets from each bone's own pose unless
// the animation is a delta; raw rotations are Quaternion48/64, raw positions
// Vector48 half floats). The vertices skin with up to three bone weights.
struct StudioSkeleton {
  struct Bone {
    std::string name;
    int parent = -1;
    Vec3 pos, euler;            // the bone's own position and angles (RadianEuler)
    float quat[4] = {0, 0, 0, 1};
    float poseToBone[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  };
  struct Track {
    int bone = -1;
    bool rawRot = false, rawPos = false, animRot = false, animPos = false, delta = false;
    float rawQuat[4] = {0, 0, 0, 1};
    Vec3 rawPos3;
    std::vector<float> rot, pos;  // 3 per frame (radians / units, scaled)
    // sampled: a sectioned animation's final local values per frame (quats 4 per
    // frame, pos 3 per frame, the bone's own pose already added)
    bool sampled = false;
    std::vector<float> quats;
    // the bone's own pose in the model the animation comes from (an
    // $includemodel's reference pose may differ (its animations hold a weapon
    // in the hand): the animated values are offsets from it
    Vec3 baseEuler, basePos;
  };
  struct Anim {
    float fps = 30.f;
    int frames = 1;
    std::vector<Track> tracks;
    // the source model's reference pose per skeleton bone (4 + 3 floats each):
    // what the bones without a track hold during this animation
    std::vector<float> restQuat, restPos;
  };
  struct Event {
    float cycle = 0.f;   // 0..1 through the sequence
    int event = 0;       // AE_* / CL_EVENT_* number
    std::string options;
  };
  struct Sequence {
    std::string label, activity;  // "fire1", "ACT_VM_PRIMARYATTACK"
    int anim = -1;
    bool loop = false;
    std::vector<Event> events;
    // a blended sequence: groups[0] x groups[1] animations (row-major, the
    // first axis fastest) spread over the pose parameters param[0..1] from
    // paramStart to paramEnd (Source's seqdesc animindex / groupsize / paramindex)
    std::vector<int> blend;
    int groups[2] = {1, 1};
    int param[2] = {-1, -1};
    float paramStart[2] = {0, 0}, paramEnd[2] = {0, 0};
    // STUDIO_DELTA: the sequence adds to the pose under it; weights: the
    // weightlist per skeleton bone (empty: all 1); the automatic layers
    // ($sequence addlayer / blendlayer) by global sequence index
    bool delta = false;
    int flags = 0;  // the seqdesc flags (STUDIO_DELTA 0x4, STUDIO_POST 0x10, STUDIO_LOCAL 0x1000 ...)
    std::vector<float> weights;
    struct AutoLayer {
      int seq = -1, pose = -1, flags = 0;
      float start = 0, peak = 0, tail = 0, end = 0;
    };
    std::vector<AutoLayer> autoLayers;
  };
  std::vector<std::string> poseParams;  // the pose parameters' names (move_x, body_yaw ...)
  std::vector<float> poseStart, poseEnd;  // their ranges
  struct Attachment {
    std::string name;
    int bone = -1;
    float local[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  };
  std::vector<Bone> bones;
  std::vector<Anim> anims;
  std::vector<Sequence> sequences;
  std::vector<Attachment> attachments;
  // per vertex of StudioModel::positions: its bones and weights, its bind pose
  std::vector<std::array<int8_t, 3>> vbone;
  std::vector<std::array<float, 3>> vweight;
  std::vector<uint8_t> vcount;
  std::vector<Vec3> bindPos, bindNrm;

  // the sequence with this activity (ACT_VM_IDLE ...) or label, -1 when none
  int FindSequence(const std::string& activityOrLabel) const;
  float Duration(int seq) const;  // seconds of one pass
  // the animation of a blended sequence at pose parameter values (the
  // parameters' own units; a parameter the sequence does not use is ignored):
  // the nearest cell of the blend grid
  int BlendAnim(int seq, float p0, float p1) const;
  int FindPoseParam(const std::string& name) const;
};

// idlePose: the vertices are skinned to the first idle sequence's frame 0 (what
// a view model shows at rest); without it the vertices stay in the bind pose.
// skeleton: filled with the bones and animations for posing at run time.
bool LoadStudioModel(const source::GameFileSystem& fs, const std::string& mdlPath,
                     StudioModel& out, std::string* err = nullptr, bool idlePose = false,
                     StudioSkeleton* skeleton = nullptr);

// the pose of a sequence at a frame (fractional: the frames blend): per bone the
// model-space transform (boneWorld) and the skin transform (world * poseToBone),
// 12 floats each, row-major 3x4
void StudioPose(const StudioSkeleton& sk, int seq, float frame, std::vector<float>& skin,
                std::vector<float>* boneWorld = nullptr);
// the pose of one animation (an entry of anims, e.g. from BlendAnim)
void StudioPoseAnim(const StudioSkeleton& sk, int anim, float frame, std::vector<float>& skin,
                    std::vector<float>* boneWorld = nullptr);
// layered posing (Source's AccumulatePose): the first layer sets the bones it
// animates over the bind pose, each next one blends in with its weight; a
// delta animation's rotation multiplies onto the pose below and its position
// adds (for example a lower-body run plus an upper-body weapon layer)
struct StudioLayer {
  int anim = -1;
  float frame = 0.f;
  float weight = 1.f;
};
void StudioPoseLayers(const StudioSkeleton& sk, const std::vector<StudioLayer>& layers, std::vector<float>& skin,
                      std::vector<float>* boneWorld = nullptr);
// Source's AccumulatePose (сверено, код свой): sequences layered by their
// weightlists, delta sequences added, each sequence's automatic layers
// (addlayer / blendlayer, STUDIO_AL_POST after it) applied recursively.
// cycle 0..1; poseValues: per StudioSkeleton::poseParams, in the parameters' units
struct StudioSeqLayer {
  int seq = -1;
  float cycle = 0.f;
  float weight = 1.f;
};
void StudioPoseSequences(const StudioSkeleton& sk, const std::vector<StudioSeqLayer>& layers,
                         const std::vector<float>& poseValues, std::vector<float>& skin,
                         std::vector<float>* boneWorld = nullptr);
// a model drawn on another's skeleton (Source's bone merge: a weapon held by a
// player): the child's bones of the parent's names follow the parent's posed
// bones, the rest keep their own pose under them
void StudioBoneMerge(const StudioSkeleton& child, const StudioSkeleton& parent, const std::vector<float>& parentWorld,
                     std::vector<float>& skin);
// the bind-pose vertices moved by a pose's skin transforms
void StudioSkin(const StudioSkeleton& sk, const std::vector<float>& skin, std::vector<Vec3>& pos,
                std::vector<Vec3>& nrm);
// the same skinning with a separate bind vertex set (a flex-modified copy)
void StudioSkinBind(const StudioSkeleton& sk, const std::vector<Vec3>& bindPos,
                    const std::vector<Vec3>& bindNrm, const std::vector<float>& skin,
                    std::vector<Vec3>& pos, std::vector<Vec3>& nrm);
// apply named flex weights to bind-space vertices (pos/nrm are the model's
// bind vertices and are modified in place); returns the number of active flexes.
// The renderer calls this before StudioSkin; models without flex data are a no-op.
int StudioApplyFlex(const StudioModel& model, const std::map<std::string, float>& weights,
                    std::vector<Vec3>& pos, std::vector<Vec3>& nrm);
// an attachment's point in model space (the muzzle, ...); false when there is none
bool StudioAttachmentPoint(const StudioSkeleton& sk, const std::vector<float>& boneWorld,
                           const std::string& name, Vec3& out);

// One convex piece of a model's collision (.phy), in model space and engine units.
struct StudioHull {
  std::vector<Vec3> points;
  std::vector<uint32_t> tris;  // three indices per triangle of the hull's surface
};

// Reads the collision of `mdlPath` from its .phy file (parsing: phyparser from
// source-parsers, MIT). The file stores IVP coordinates (metres, its own axes);
// they are converted to engine units here. False when the model has no .phy.
bool LoadStudioCollision(const source::GameFileSystem& fs, const std::string& mdlPath,
                         std::vector<StudioHull>& out, std::string* err = nullptr);

// the physics parameters of a model's .phy text section ("solid" blocks):
// the masses summed, the first solid's surface and damping
struct StudioPhysInfo {
  float mass = 0.f;            // kg, 0: not given
  std::string surfaceprop;
  float damping = 0.f, rotdamping = 0.f;
  int solids = 0;
};
// the hulls (like LoadStudioCollision) and the text section
bool LoadStudioPhysics(const source::GameFileSystem& fs, const std::string& mdlPath,
                       std::vector<StudioHull>& hulls, StudioPhysInfo& info, std::string* err = nullptr);

// a jointed model's physics (a ragdoll): one body per .phy solid, attached to the
// bone of its name, its convex pieces in that bone's space (engine units), and
// the ragdollconstraint joints between the solids (limits in degrees about the
// child bone's x, y, z axes)
struct StudioRagdoll {
  struct Part {
    std::string bone;         // the solid's "name": the bone it follows
    std::string parent;       // the parent solid's bone name ("" for the root)
    float mass = 0.f;         // kg
    std::string surfaceprop;
    float damping = 0.f, rotdamping = 0.f;
    std::vector<StudioHull> hulls;  // bone space, inches
  };
  struct Joint {
    int parent = -1, child = -1;  // indexes of parts
    float min[3] = {-180, -180, -180}, max[3] = {180, 180, 180}, friction[3] = {0, 0, 0};
  };
  std::vector<Part> parts;
  std::vector<Joint> joints;
};
bool LoadStudioRagdoll(const source::GameFileSystem& fs, const std::string& mdlPath, StudioRagdoll& out,
                       std::string* err = nullptr);

// IVP (physics) coordinates to engine coordinates: metres to inches, and the
// physics axes (x, y down, z) to the engine's (x, y, z up)
inline Vec3 IvpToEngine(float x, float y, float z) {
  const float k = 1.f / 0.0254f;
  return Vec3(x * k, z * k, -y * k);
}

// The material names to try for a mesh drawn with `skin` (first existing wins):
// every $cdmaterials folder joined with the material's name.
std::vector<std::string> StudioMaterialCandidates(const StudioModel& m, int materialRef, int skin);

}  // namespace xs
