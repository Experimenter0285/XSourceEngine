// Brush entities: which ones block the player (Source classes and spawn flags),
// their brushes traced at the entity's origin, the BSP tree telling world brushes
// from entity brushes, and the box-touches-trigger test of level changes.
// Synthetic data only. SPDX-License-Identifier: MIT OR Apache-2.0.
#include <cstdio>
#include <string>

#include "xsource/collision.hpp"
#include "xsource/xworld.hpp"

using namespace xs;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}

// an axis-aligned brush (six planes) of model `model`, around the origin of its frame
void AddBox(XWorld& w, const Vec3& lo, const Vec3& hi, int model) {
  Brush b;
  b.firstSide = (uint32_t)w.brushSides.size();
  b.numSides = 6;
  b.contents = 1;
  b.model = model;
  const Vec3 n[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  const float d[6] = {hi.x, -lo.x, hi.y, -lo.y, hi.z, -lo.z};
  for (int i = 0; i < 6; i++) {
    BrushSide s;
    s.planeIndex = (uint32_t)w.planes.size();
    w.planes.push_back(Plane{n[i], d[i], -1});
    w.brushSides.push_back(s);
  }
  w.brushes.push_back(b);
}

// a world with three models: 0 the world (empty here), 1 a func_door around its
// origin (100, 0, 0), 2 a trigger at the same place
XWorld TwoEntityWorld(const std::string& class1, const std::string& extra1 = "") {
  XWorld w;
  w.models.resize(3);
  AddBox(w, Vec3(-8, -64, 0), Vec3(8, 64, 128), 1);
  AddBox(w, Vec3(-8, -64, 0), Vec3(8, 64, 128), 2);
  w.entityBlock = "{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"" + class1 +
                  "\"\n\"model\" \"*1\"\n\"origin\" \"100 0 0\"\n" + extra1 +
                  "}\n{\n\"classname\" \"trigger_once\"\n\"model\" \"*2\"\n\"origin\" \"100 0 0\"\n}\n";
  SetupBrushEntities(w);
  return w;
}

float WalkX(const XWorld& w) {  // a player box walking +x from x = 0
  const auto tr = collision::TraceBoxBrushes(w, Vec3(-16, -16, 0), Vec3(16, 16, 72), Vec3(0, 0, 1),
                                             Vec3(200, 0, 1), 1);
  return tr.endPos.x;
}
}  // namespace

int main() {
  // the classes and flags
  Check(BrushEntityIsSolid("func_door", 0, 0, false), "func_door blocks");
  Check(!BrushEntityIsSolid("func_door", 8, 0, false), "func_door with Passable does not");
  Check(!BrushEntityIsSolid("trigger_changelevel", 0, 0, false), "triggers never block");
  Check(!BrushEntityIsSolid("func_illusionary", 0, 0, false), "func_illusionary does not block");
  Check(!BrushEntityIsSolid("func_clip_vphysics", 0, 0, false), "physics clips do not block the player");
  Check(BrushEntityIsSolid("func_brush", 0, 0, false), "func_brush (toggle) blocks while enabled");
  Check(!BrushEntityIsSolid("func_brush", 0, 0, true), "func_brush starting disabled does not");
  Check(!BrushEntityIsSolid("func_brush", 0, 1, false), "func_brush Never Solid does not");
  Check(BrushEntityIsSolid("func_brush", 0, 2, true), "func_brush Always Solid blocks");
  Check(!BrushEntityIsSolid("func_rotating", 64, 0, false), "func_rotating Not Solid does not");
  Check(!BrushEntityIsSolid("func_water_analog", 0, 0, false), "func_water_analog does not");

  // the door's brushes sit at its origin: the walk stops at x = 100 - 8 - 16
  {
    const XWorld w = TwoEntityWorld("func_door");
    Check(w.modelSolid.size() == 3 && w.modelSolid[0] && w.modelSolid[1] && !w.modelSolid[2],
          "solid: the world and the door, not the trigger");
    const float x = WalkX(w);
    std::printf("      stop at x %.3f\n", x);
    Check(x > 75.f && x < 76.1f, "the door stops the player at its origin, not at the frame origin");
  }
  {
    const XWorld w = TwoEntityWorld("func_illusionary");
    Check(WalkX(w) > 199.f, "a func_illusionary and a trigger let the player through");
  }
  // touching a trigger: the box at x = 90 overlaps the trigger brush at 92..108
  {
    const XWorld w = TwoEntityWorld("func_illusionary");
    const Vec3 off = w.modelOffset[2];
    Check(BoxTouchesModel(w, 2, Vec3(80, 0, 0) - off, Vec3(-16, -16, 0), Vec3(16, 16, 72)),
          "the box touching the trigger counts");
    Check(!BoxTouchesModel(w, 2, Vec3(40, 0, 0) - off, Vec3(-16, -16, 0), Vec3(16, 16, 72)),
          "the box away from the trigger does not");
    Check(!BoxTouchesModel(w, 2, Vec3(80, 0, 200) - off, Vec3(-16, -16, 0), Vec3(16, 16, 72)),
          "the box above the trigger does not");
  }
  // without a BSP tree every brush stays a world brush (hand-built worlds)
  {
    XWorld w;
    w.models.resize(1);
    AddBox(w, Vec3(50, -64, 0), Vec3(60, 64, 128), 0);
    AssignBrushModels(w);
    SetupBrushEntities(w);
    Check(w.brushes[0].model == 0 && WalkX(w) < 35.f, "hand-built world brushes block");
  }
  // the tree: leaf 0 (world) lists brush 0, model 1's leaf lists brush 1
  {
    XWorld w;
    w.models.resize(2);
    w.models[0].headnode = 0;
    w.models[1].headnode = -2;  // straight to leaf 1
    w.planes.push_back(Plane{Vec3(1, 0, 0), 0.f, 0});
    BspNode n;
    n.plane = 0;
    n.children[0] = -1;  // leaf 0
    n.children[1] = -3;  // leaf 2 (empty)
    w.nodes.push_back(n);
    w.leaves.resize(3);
    w.leaves[0].firstLeafBrush = 0;
    w.leaves[0].numLeafBrushes = 1;
    w.leaves[1].firstLeafBrush = 1;
    w.leaves[1].numLeafBrushes = 1;
    w.leafBrushes = {0, 1};
    AddBox(w, Vec3(0, 0, 0), Vec3(1, 1, 1), 0);
    AddBox(w, Vec3(0, 0, 0), Vec3(1, 1, 1), 0);
    AssignBrushModels(w);
    Check(w.brushes[0].model == 0 && w.brushes[1].model == 1, "brushes take the model of their leaves");
  }
  std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
