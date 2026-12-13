// xsource: run-time areaportals, written from the SDK's behaviour (see the
// header); no SDK code is copied. SPDX-License-Identifier: MIT OR Apache-2.0.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <string>

#include "xsource/area_portals.hpp"
#include "xsource/entity_io.hpp"

namespace xs::io {
namespace {

constexpr int kMaxPortals = 256;   // MAX_MAP_AREAS is 256; the engine sends 192 bits
constexpr float kViewerPadding = 80.f;  // VIEWER_PADDING in CFuncAreaPortalBase
constexpr float kFadeBuffer = 10.f;     // FADE_DIST_BUFFER in CFuncAreaPortalWindow

bool EqualsNoCase(const std::string& a, const char* b) {
  size_t i = 0;
  for (; i < a.size() && b[i]; i++)
    if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
  return i == a.size() && b[i] == 0;
}
bool Is(const std::string& input, const char* name) { return EqualsNoCase(input, name); }

// Source's CollisionProp()->CalcDistanceFromPoint: 0 inside the box, Euclidean
// outside it (the window's bounds are its target brush model's bounds).
float DistanceToBox(const Vec3& p, const Vec3& mn, const Vec3& mx) {
  const float dx = std::max({mn.x - p.x, 0.f, p.x - mx.x});
  const float dy = std::max({mn.y - p.y, 0.f, p.y - mx.y});
  const float dz = std::max({mn.z - p.z, 0.f, p.z - mx.z});
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float RemapClamped(float v, float inLo, float inHi, float outLo, float outHi) {
  if (inHi - inLo < 0.001f) return v >= inHi ? outHi : outLo;
  const float t = std::clamp((v - inLo) / (inHi - inLo), 0.f, 1.f);
  return outLo + (outHi - outLo) * t;
}

bool PortalOpen(const XWorld& w, const AreaPortal& p, const Vec3& eye, bool entityOpen,
                const AreaPortalState::Window* win, float fovFactor) {
  if (!entityOpen) return false;
  // CFuncAreaPortalBase::UpdateVisibility: the viewer must be on the front
  // side of the portal plane (80 units of padding so standing in the doorway
  // does not cull the room one is standing in).
  if (p.plane >= 0 && (size_t)p.plane < w.planes.size()) {
    const Plane& pl = w.planes[(size_t)p.plane];
    if (pl.normal.Dot(eye) - pl.dist + kViewerPadding <= 0.f) return false;
  }
  // CFuncAreaPortalWindow::IsWindowOpen: beyond FadeDist (plus the buffer) the
  // portal closes for the server as well; the FOV factor scales the distance.
  if (win && win->hasBounds &&
      DistanceToBox(eye, win->mins, win->maxs) * fovFactor > win->fadeDist + kFadeBuffer)
    return false;
  return true;
}

// The map entities accept the inputs the level designers wire to doors and
// triggers. Source's CAreaPortal is a point entity at run time: its brush has
// already been compiled into the portal plane (UpdateTransmitState -> DONTSEND).
class PortalEntity : public Entity {
 public:
  PortalEntity(EntityWorld& w, int id, std::string cls, AreaPortalState* state)
      : Entity(w, id, std::move(cls)), state_(state) {}

  void Spawn() override {
    portal_ = KeyInt("portalnumber", -1);
    if (portal_ >= 0) state_->SetOpen(portal_, KeyInt("StartOpen", 0) != 0);
  }

  bool AcceptInput(const std::string& input, int, int, const io::Variant&, int) override {
    if (portal_ < 0) return false;
    if (Is(input, "Open")) state_->SetOpen(portal_, true);
    else if (Is(input, "Close")) state_->SetOpen(portal_, false);
    else if (Is(input, "Toggle")) state_->SetOpen(portal_, !state_->IsOpen(portal_));
    else return false;
    return true;
  }

 protected:
  AreaPortalState* state_ = nullptr;
  int portal_ = -1;
};

class PortalWindowEntity : public PortalEntity {
 public:
  using PortalEntity::PortalEntity;

  void Spawn() override {
    PortalEntity::Spawn();
    if (portal_ < 0) return;
    // CFuncAreaPortalWindow::Spawn opens the portal; it closes later when the
    // viewer is farther than FadeDist + 10 from the brush (see PortalOpen).
    state_->SetOpen(portal_, true);
    AreaPortalState::Window win;
    win.portal = portal_;
    win.fadeStart = KeyFloat("FadeStartDist", 0.f);
    win.fadeDist = KeyFloat("FadeDist", win.fadeStart + 1.f);
    // most maps store 0..1; a few (d1_town_04) store the old 0..255 form
    float limit = KeyFloat("TranslucencyLimit", 0.f);
    if (limit > 1.f) limit /= 255.f;
    win.translucencyLimit = std::clamp(limit, 0.f, 1.f);
    win.target = Key("target");
    state_->SetWindow(win);
  }
};

}  // namespace

void AreaPortalState::Reset() {
  std::fill(open_.begin(), open_.end(), 1);
  windows_.clear();
}

void AreaPortalState::SetOpen(int portal, bool open) {
  if (portal < 0 || portal >= kMaxPortals) return;
  if (open_.size() <= (size_t)portal) open_.resize((size_t)portal + 1, 1);
  open_[(size_t)portal] = open ? 1 : 0;
}

bool AreaPortalState::IsOpen(int portal) const {
  if (portal < 0 || portal >= kMaxPortals) return true;
  return portal >= (int)open_.size() || open_[(size_t)portal] != 0;
}

void AreaPortalState::SetWindow(const Window& window) {
  if (window.portal < 0 || window.portal >= kMaxPortals) return;
  if (windows_.size() <= (size_t)window.portal) windows_.resize((size_t)window.portal + 1);
  windows_[(size_t)window.portal] = window;
}

const AreaPortalState::Window* AreaPortalState::GetWindow(int portal) const {
  if (portal < 0 || (size_t)portal >= windows_.size()) return nullptr;
  const Window& w = windows_[(size_t)portal];
  return w.portal >= 0 ? &w : nullptr;
}

int AreaPortalState::ResolvedWindowCount() const {
  int n = 0;
  for (const Window& w : windows_) n += w.hasBounds ? 1 : 0;
  return n;
}

void AreaPortalState::ResolveWindows(const EntityWorld& world) {
  for (Window& win : windows_) {
    if (win.portal < 0 || win.hasBounds || win.target.empty() || !modelBounds_) continue;
    const int e = world.FindByName(win.target);
    const Entity* ent = e >= 0 ? world.Get(e) : nullptr;
    const std::string mdl = ent ? ent->Key("model") : std::string();
    if (mdl.size() < 2 || mdl[0] != '*') continue;
    const int model = std::atoi(mdl.c_str() + 1);
    Vec3 mn, mx;
    if (!modelBounds_(model, mn, mx)) continue;
    // the BSP model bounds are local; the brush entity's origin puts them in
    // the world (Source's collision bounds are absolute)
    const std::string org = ent ? ent->Key("origin") : std::string();
    Vec3 offset(0.f, 0.f, 0.f);
    if (std::sscanf(org.c_str(), "%f %f %f", &offset.x, &offset.y, &offset.z) != 3)
      offset = Vec3(0.f, 0.f, 0.f);
    win.mins = mn + offset;
    win.maxs = mx + offset;
    win.model = model;
    win.hasBounds = true;
  }
}

void AreaPortalState::Compute(const Vec3& eye, bool enabled, float fovFactor,
                              uint8_t areaBits[32], uint8_t portalBits[24]) const {
  std::memset(areaBits, 0xFF, 32);
  std::memset(portalBits, 0xFF, 24);
  if (!enabled || !world_ || world_->areaCount == 0 || world_->areaPortals.empty()) return;

  // CViewRender::SetupVis builds the bits from the server's state each frame;
  // the eye's area is always visible, even when no portal is open.
  const int eyeLeaf = FindLeaf(*world_, eye);
  const int eyeArea = eyeLeaf >= 0 ? world_->leaves[(size_t)eyeLeaf].area : -1;
  // Outside the map, or in a leaf whose 9-bit area is not one of the map's
  // areas (some compiled test maps leave a stale value there): Source sends
  // every area, the bits are still all 1 from the memset above.
  if (eyeArea < 0 || eyeArea >= world_->areaCount || eyeArea >= 256) return;
  std::memset(areaBits, 0, 32);
  std::memset(portalBits, 0, 24);
  areaBits[eyeArea >> 3] |= (uint8_t)(1u << (eyeArea & 7));

  // CFuncAreaPortalWindow::IsWindowOpen scales the distance by the FOV factor
  std::deque<int> queue;
  queue.push_back(eyeArea);
  std::vector<uint8_t> seen(world_->areaCount, 0);
  seen[(size_t)eyeArea] = 1;
  while (!queue.empty()) {
    const int area = queue.front();
    queue.pop_front();
    for (const AreaPortal& p : world_->areaPortals) {
      if (p.area != area || p.otherArea < 0 || p.otherArea >= world_->areaCount) continue;
      const Window* win = GetWindow((int)p.key);
      if (!PortalOpen(*world_, p, eye, IsOpen((int)p.key), win, fovFactor)) continue;
      // MAX_AREA_PORTAL_STATE_BYTES is 24: the network area-portal state only
      // carries keys 0..191. A key outside it is still traversed for the area
      // bits but has no place in the portal bits.
      if (p.key < 24 * 8) portalBits[p.key >> 3] |= (uint8_t)(1u << (p.key & 7));
      if (!seen[(size_t)p.otherArea]) {
        seen[(size_t)p.otherArea] = 1;
        areaBits[p.otherArea >> 3] |= (uint8_t)(1u << (p.otherArea & 7));
        queue.push_back(p.otherArea);
      }
    }
  }
}

float AreaPortalState::WindowBlend(int model, const Vec3& eye, float fovFactor) const {
  for (const Window& win : windows_) {
    if (win.portal < 0 || !win.hasBounds || win.model != model) continue;
    // CFuncAreaPortalWindow::GetDistanceBlend: RemapValClamped(dist*factor,
    // FadeStartDist, FadeDist, TranslucencyLimit, 1)
    const float dist = DistanceToBox(eye, win.mins, win.maxs) * fovFactor;
    return RemapClamped(dist, win.fadeStart, win.fadeDist, win.translucencyLimit, 1.f);
  }
  return 1.f;
}

void RegisterAreaPortalEntities(EntityWorld& world, AreaPortalState* state) {
  world.Register("func_areaportal", [state](EntityWorld& w, int id, const std::string& c) {
    return std::make_unique<PortalEntity>(w, id, c, state);
  });
  world.Register("func_areaportalwindow", [state](EntityWorld& w, int id, const std::string& c) {
    return std::make_unique<PortalWindowEntity>(w, id, c, state);
  });
}

}  // namespace xs::io
