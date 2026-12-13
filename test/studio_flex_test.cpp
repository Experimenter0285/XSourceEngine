// Studio flex application tests: controller -> flex-rule -> flex-desc ->
// vertex delta, and named-controller fallback. Uses a synthetic studio model
// (no game content dependency).
// SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

#include "xsource/studio_model.hpp"
#include "npc_visual.hpp"

namespace {
int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

void TestFlexRuleAndDelta() {
  xs::StudioModel m;
  m.positions = {xs::Vec3(0, 0, 0), xs::Vec3(10, 0, 0)};
  m.normals = {xs::Vec3(0, 0, 1), xs::Vec3(0, 0, 1)};
  m.flexControllers = {"smile", "frown"};
  xs::StudioFlexRule rule;
  rule.flex = 0;  // flex desc index
  xs::StudioFlexOp fetch;
  fetch.op = 2;  // FLEX_OP_FETCH1
  fetch.index = 0;
  rule.ops.push_back(fetch);
  m.flexRules.push_back(rule);
  xs::StudioFlex f;
  f.name = "smile_desc";
  f.desc = 0;
  xs::StudioFlexVertex v;
  v.vertex = 1;
  v.pos = xs::Vec3(2, 3, 4);
  v.nrm = xs::Vec3(0, 0, 1);
  f.verts.push_back(v);
  m.flexes.push_back(f);

  std::map<std::string, float> w = {{"smile", 0.5f}};
  auto p = m.positions;
  auto n = m.normals;
  const int active = xs::StudioApplyFlex(m, w, p, n);
  CHECK(active == 1, "flex rule activates one desc");
  CHECK(std::fabs(p[1].x - 11.f) < 0.01f && std::fabs(p[1].y - 1.5f) < 0.01f,
        "controller rule drives vertex delta");
  CHECK(std::fabs(n[1].z - 1.5f) < 0.01f, "normal delta applied");

  // a model without a matching controller leaves the vertices untouched
  auto p2 = m.positions;
  auto n2 = m.normals;
  CHECK(xs::StudioApplyFlex(m, {{"smile", 0.f}}, p2, n2) == 0, "zero weight is inactive");
  CHECK((p2[1] - m.positions[1]).Length() < 1e-5f, "zero weight leaves the vertex");
}

void TestCaseInsensitiveFallback() {
  xs::StudioModel m;
  m.positions = {xs::Vec3(0, 0, 0)};
  m.normals = {xs::Vec3(0, 0, 1)};
  xs::StudioFlex f;
  f.name = "Smile";
  f.desc = 0;
  f.verts.push_back(xs::StudioFlexVertex{0, xs::Vec3(1, 0, 0), xs::Vec3(0, 0, 0)});
  m.flexes.push_back(f);
  auto p = m.positions;
  auto n = m.normals;
  CHECK(xs::StudioApplyFlex(m, {{"smile", 0.75f}}, p, n) == 1, "case-insensitive flex name");
  CHECK(std::fabs(p[0].x - 0.75f) < 0.01f, "case-insensitive weight applied");
}

void TestCharacterModelSelection() {
  CHECK(xs::demo::NpcVisual::PreferredModel("Alyx") == "models/alyx.mdl", "Alyx model");
  CHECK(xs::demo::NpcVisual::PreferredModel("barney") == "models/barney.mdl", "Barney model");
  CHECK(xs::demo::NpcVisual::PreferredModel("npc_combine_s") == "models/combine_soldier.mdl",
        "combine model");
  CHECK(xs::demo::NpcVisual::PreferredModel("citizen_07") == "models/humans/group01/male_01.mdl",
        "unknown actor falls back to an HL2 citizen");
}

void TestSkinBindWithFlexedVertices() {
  xs::StudioSkeleton sk;
  sk.bones.resize(1);
  sk.vcount = {1};
  sk.vbone = {{{0, 0, 0}}};
  sk.vweight = {{{1.f, 0.f, 0.f}}};
  sk.bindPos = {xs::Vec3(1, 2, 3)};
  sk.bindNrm = {xs::Vec3(0, 0, 1)};
  std::vector<float> skin(12, 0.f);
  skin[0] = skin[5] = skin[10] = 1.f;
  skin[7] = 10.f;  // translate +10 on Y
  std::vector<xs::Vec3> pos, nrm;
  xs::StudioSkinBind(sk, sk.bindPos, sk.bindNrm, skin, pos, nrm);
  CHECK(pos.size() == 1 && std::fabs(pos[0].y - 12.f) < 0.01f, "skin bind uses supplied vertices");
  CHECK(std::fabs(nrm[0].z - 1.f) < 0.01f, "skinned normal kept");
}

}  // namespace

int main() {
  TestFlexRuleAndDelta();
  TestCaseInsensitiveFallback();
  TestCharacterModelSelection();
  TestSkinBindWithFlexedVertices();
  if (g_fail == 0) std::printf("studio flex tests passed\n");
  return g_fail == 0 ? 0 : 1;
}
