// Tests for the run-time areaportals: the 80-unit plane test, the BFS area
// bits, the window's distance cull and the WorldVis area filter.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>

#include "xsource/area_portals.hpp"
#include "xsource/world_vis.hpp"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) failures++;
}
bool Bit(const uint8_t* bits, int n) { return (bits[n >> 3] & (1u << (n & 7))) != 0; }

xs::XWorld MakeWorld() {
  xs::XWorld w;
  w.areaCount = 3;
  xs::BspModel model0;
  model0.headnode = -1;
  w.models.push_back(model0);
  w.nodes.push_back(xs::BspNode{});  // FindLeaf requires a non-empty tree
  xs::Leaf l0;
  l0.area = 0;
  l0.cluster = 0;
  w.leaves.push_back(l0);
  xs::Plane pl;
  pl.normal = xs::Vec3(1.f, 0.f, 0.f);
  pl.dist = 0.f;
  w.planes.push_back(pl);
  // two one-way links: 0 -> 1 (key 1), 1 -> 2 (key 2)
  xs::AreaPortal p1;
  p1.key = 1; p1.area = 0; p1.otherArea = 1; p1.plane = 0;
  w.areaPortals.push_back(p1);
  xs::AreaPortal p2;
  p2.key = 2; p2.area = 1; p2.otherArea = 2; p2.plane = 0;
  w.areaPortals.push_back(p2);
  return w;
}
}  // namespace

int main() {
  xs::XWorld w = MakeWorld();
  xs::io::AreaPortalState st;
  st.SetWorld(&w);
  st.Reset();
  uint8_t ab[32], pb[24];

  // no map data: everything visible (the legacy always-draw path)
  xs::io::AreaPortalState none;
  none.SetWorld(nullptr);
  none.Compute(xs::Vec3(100.f, 0.f, 0.f), true, 1.f, ab, pb);
  bool all = true;
  for (int i = 0; i < 32; i++) all = all && ab[i] == 0xFF;
  Check(all, "no area data: all 256 area bits set");

  // both portals open, viewer on the front side: the whole chain is reachable
  st.Compute(xs::Vec3(100.f, 0.f, 0.f), true, 1.f, ab, pb);
  Check(Bit(ab, 0) && Bit(ab, 1) && Bit(ab, 2), "open portal chain: areas 0, 1 and 2");
  Check(Bit(pb, 1) && Bit(pb, 2), "both portal bits set");

  // an entity input closes the second portal: area 2 is cut off
  st.SetOpen(2, false);
  st.Compute(xs::Vec3(100.f, 0.f, 0.f), true, 1.f, ab, pb);
  Check(Bit(ab, 0) && Bit(ab, 1) && !Bit(ab, 2), "closed portal: area 2 is culled");
  Check(Bit(pb, 1) && !Bit(pb, 2), "only the open portal's bit is set");

  // behind the portal plane by 100 units: the 80-unit padding does not rescue it
  st.SetOpen(2, true);
  st.Compute(xs::Vec3(-100.f, 0.f, 0.f), true, 1.f, ab, pb);
  Check(Bit(ab, 0) && !Bit(ab, 1) && !Bit(ab, 2), "viewer behind the plane: all portals closed");

  // r_areaportals 0: the caller disables the filter
  st.Compute(xs::Vec3(-100.f, 0.f, 0.f), false, 1.f, ab, pb);
  all = true;
  for (int i = 0; i < 32; i++) all = all && ab[i] == 0xFF;
  Check(all, "disabled filter: all areas visible again");

  // a window closes its portal beyond FadeDist + 10; its brush blend is the
  // Source RemapValClamped(dist, FadeStart, Fade, TranslucencyLimit, 1)
  xs::io::AreaPortalState::Window win;
  win.portal = 1;
  win.fadeStart = 50.f;
  win.fadeDist = 100.f;
  win.translucencyLimit = 0.25f;
  win.mins = xs::Vec3(50.f, -1.f, -1.f);
  win.maxs = xs::Vec3(50.f, 1.f, 1.f);
  win.hasBounds = true;
  win.model = 1;
  st.SetWindow(win);
  st.Compute(xs::Vec3(0.f, 0.f, 0.f), true, 1.f, ab, pb);
  Check(Bit(ab, 1), "window at 50 units: below FadeDist, portal open");
  Check(st.WindowBlend(1, xs::Vec3(0.f, 0.f, 0.f), 1.f) == 0.25f,
        "at FadeStartDist the brush uses TranslucencyLimit");
  const float mid = st.WindowBlend(1, xs::Vec3(125.f, 0.f, 0.f), 1.f);
  Check(mid > 0.6f && mid < 0.65f, "midway between FadeStart and Fade: blend 0.625");
  Check(st.WindowBlend(1, xs::Vec3(150.f, 0.f, 0.f), 1.f) == 1.f,
        "at FadeDist the brush is opaque");
  st.Compute(xs::Vec3(250.f, 0.f, 0.f), true, 1.f, ab, pb);
  Check(!Bit(ab, 1), "beyond FadeDist + 10 the window portal is closed");

  // WorldVis's copy of the bits culls the leaves of the closed areas
  xs::vis::WorldVis vis;
  vis.SetAreaBits(ab);
  Check(!vis.AreaVisible(1) && !vis.AreaVisible(2) && vis.AreaVisible(0),
        "WorldVis rejects leaves of closed areas, keeps the viewer's area");
  vis.ClearAreaBits();
  Check(vis.AreaVisible(255), "clearing the bits restores the legacy all-areas behaviour");

  // a leaf whose stale 9-bit area is outside the map's area list (some
  // compiled maps leave one): Source sends every area, and the 32-byte bits
  // must not be indexed past their end
  {
    xs::XWorld stale = MakeWorld();
    stale.leaves[0].area = 499;
    xs::io::AreaPortalState s2;
    s2.SetWorld(&stale);
    s2.Reset();
    s2.Compute(xs::Vec3(100.f, 0.f, 0.f), true, 1.f, ab, pb);
    bool allAreas = true;
    for (int i = 0; i < 32; i++) allAreas = allAreas && ab[i] == 0xFF;
    Check(allAreas, "a stale leaf area outside areaCount sends all areas");
  }
  // a portal key beyond the 24-byte network portal state is traversed but has
  // no bit to set (MAX_AREA_PORTAL_STATE_BYTES is 24)
  {
    xs::XWorld highKey = MakeWorld();
    highKey.areaPortals[0].key = 300;
    xs::io::AreaPortalState s2;
    s2.SetWorld(&highKey);
    s2.Reset();
    s2.Compute(xs::Vec3(100.f, 0.f, 0.f), true, 1.f, ab, pb);
    Check(Bit(ab, 1) && Bit(ab, 2), "a portal key above 191 still traverses its areas");
  }

  std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
