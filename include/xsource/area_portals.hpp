// xsource: run-time area-portal state and the per-frame area bits, from the
// facts in Source's ClientSetupVisibility / CFuncAreaPortalBase::UpdateVisibility
// and CFuncAreaPortalWindow (public SDK 2013, game/server/func_areaportal*.cpp).
// The BSP lumps are read-only facts; the logic here is written for XSource.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/xworld.hpp"

namespace xs::io {

class EntityWorld;

// One state per portal number (the engine's g_AreaPortals / 24-byte portal bit
// array). "Open" is the designer/entity state; the 80-unit plane test and a
// window's distance test are applied on top of it every frame.
class AreaPortalState {
 public:
  struct Window {
    int portal = -1;
    std::string target;              // the fading brush entity's targetname
    float fadeStart = 0.f;
    float fadeDist = 1.f;
    float translucencyLimit = 0.f;   // alpha at FadeStartDist (0..1)
    Vec3 mins, maxs;                 // the target brush's bounds (resolved once)
    bool hasBounds = false;
    int model = 0;                   // "*N" of the target brush, for the draw pass
  };

  void SetWorld(const XWorld* world) { world_ = world; }
  void SetModelBounds(std::function<bool(int, Vec3&, Vec3&)> fn) { modelBounds_ = std::move(fn); }
  // New map / restart: Source's portals start at their StartOpen values; the
  // entity classes set those when they spawn. Unknown portals stay open.
  void Reset();
  void SetOpen(int portal, bool open);
  bool IsOpen(int portal) const;
  void SetWindow(const Window& window);
  const Window* GetWindow(int portal) const;
  // Resolve the "target" brush bounds after all map entities have spawned.
  void ResolveWindows(const EntityWorld& world);
  int WindowCount() const {
    int n = 0;
    for (const Window& w : windows_) n += w.portal >= 0 ? 1 : 0;
    return n;
  }
  int ResolvedWindowCount() const;
  const std::vector<Window>& Windows() const { return windows_; }

  // BFS from the viewer's area over the open portals. Source's m_chAreaBits /
  // m_chAreaPortalBits (32 / 24 bytes). With no area data (or r_areaportals 0)
  // every bit stays set, which is the legacy always-draw behaviour.
  void Compute(const Vec3& eye, bool enabled, float fovFactor, uint8_t areaBits[32],
               uint8_t portalBits[24]) const;
  // The window brush's opacity: RemapValClamped(dist*fovFactor, FadeStartDist,
  // FadeDist, TranslucencyLimit, 1), 1 when there is no window on that model.
  float WindowBlend(int model, const Vec3& eye, float fovFactor) const;

 private:
  const XWorld* world_ = nullptr;
  std::function<bool(int, Vec3&, Vec3&)> modelBounds_;
  std::vector<uint8_t> open_;
  std::vector<Window> windows_;
};

// Registers func_areaportal and func_areaportalwindow with the map's I/O world.
// Both accept Open/Close/Toggle (the map's triggers use them); *_window also
// reads FadeStartDist/FadeDist/TranslucencyLimit/target at spawn.
void RegisterAreaPortalEntities(EntityWorld& world, AreaPortalState* state);

}  // namespace xs::io
