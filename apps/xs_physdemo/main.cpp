// xs_physdemo: P3 demo - physics through the xphysics shim (xs::phys) over
// Box3D, rendered with SDL2/GL. Validates bodies, fixed-step stepping,
// dynamic-mesh drawing and the character controller (stage 5).
// Usage: xs_physdemo
//   character mode (default): WASD move relative to the camera, Space jump,
//     LShift sprint, mouse orbits the camera around the yellow capsule.
//   F toggles fly camera (WASD + Space up / LCtrl down, mouse look).
//   R resets the crate stack, ESC quits.
// Env hooks (headless verification): XS_QUIT_AFTER=<sec>, XS_SCREENSHOT=<file.ppm>,
// XS_HOLD=<keys> (keys held from start, e.g. "d"), XS_JUMP_AT=<sec> (one jump).
// Units: meters, Y-up (physics space). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "xsource/physics.hpp"
#include "xsource/platform.hpp"
#include "xsource/rhi.hpp"

namespace {

using xs::Vec3;
using xs::phys::ConstraintDesc;
using xs::phys::ConstraintType;
using xs::phys::IPhysicsCharacterController;
using xs::phys::IPhysicsConstraint;
using xs::phys::IPhysicsEnvironment;
using xs::phys::IPhysicsObject;
using xs::phys::ObjectDesc;
using xs::phys::PhysQuat;
using xs::phys::PhysShape;
using xs::phys::PhysType;

constexpr float kFixedDt = 1.f / 60.f;
constexpr float kCapsuleRadius = 0.3f;   // ~0.6 m wide, like a standing player
constexpr float kCapsuleHeight = 1.0f;  // distance between sphere centres: total ~1.6 m
constexpr float kWalkSpeed = 4.5f;      // m/s
constexpr float kJumpSpeed = 6.5f;      // m/s, apex ~2.1 m (clears shelf top at y=2)
const Vec3 kSpawnFeet(0.f, 0.f, 6.f);

struct Visual {
  IPhysicsObject* obj = nullptr;
  int kind = 0;                        // 0 = box, 1 = sphere
  float hx = 0.f, hy = 0.f, hz = 0.f;  // box half extents / sphere radius in hx
  float col[3] = {1, 1, 1};
};

struct Scene {
  IPhysicsEnvironment* env = nullptr;
  IPhysicsCharacterController* player = nullptr;
  std::vector<Visual> crates;
  int woodSurface = 0;
  int concreteSurface = 0;
  // pendulum (stage 4 demo): hinge to the world at `pivot`, ball on a rod
  IPhysicsObject* ball = nullptr;
  IPhysicsConstraint* hinge = nullptr;
  Vec3 pivot;
};

float Rand(float min, float max) {
  return min + (max - min) * (float)(rand() / (double)RAND_MAX);
}

PhysQuat RandQuat() {
  Vec3 axis(Rand(0, 1), Rand(0, 1), Rand(0, 1));
  float len = axis.Length();
  if (len < 1e-4f) return PhysQuat{};
  axis = axis * (1.f / len);
  float angle = Rand(0.f, 6.28318f);
  float s = std::cos(0.5f * angle);
  float v = std::sin(0.5f * angle);
  return PhysQuat{axis.x * v, axis.y * v, axis.z * v, s};
}

void SpawnCrate(Scene& sc, const Vec3& pos, const Vec3& angVel, const float col[3]) {
  ObjectDesc d;
  d.type = PhysType::Dynamic;
  d.position = pos;
  d.rotation = RandQuat();
  d.angularVelocity = angVel;
  d.surfaceIndex = sc.woodSurface;

  Visual v;
  v.col[0] = col[0];
  v.col[1] = col[1];
  v.col[2] = col[2];
  if (rand() % 3 != 0) {  // box
    v.kind = 0;
    v.hx = Rand(0.25f, 0.55f);
    v.hy = Rand(0.25f, 0.55f);
    v.hz = Rand(0.25f, 0.55f);
    d.shape = PhysShape::Box;
    d.boxHalf = Vec3(v.hx, v.hy, v.hz);
  } else {  // sphere
    v.kind = 1;
    v.hx = v.hy = v.hz = Rand(0.2f, 0.4f);
    d.shape = PhysShape::Sphere;
    d.sphereRadius = v.hx;
  }
  v.obj = sc.env->CreateObject(d);
  if (v.obj) sc.crates.push_back(v);
}

void SpawnStack(Scene& sc, int count) {
  // two rows over the ground plane, plus a third row on top of the first
  for (int i = 0; i < count; i++) {
    float hue = 0.13f * i;
    float col[3] = {0.35f + 0.5f * std::fabs(std::fmod(hue, 2.f) - 1.f),
                    0.35f + 0.5f * std::fabs(std::fmod(hue + 0.7f, 2.f) - 1.f),
                    0.35f + 0.5f * std::fabs(std::fmod(hue + 1.4f, 2.f) - 1.f)};
    int row = i / 6;
    float x = -3.5f + (float)(i % 6) * 1.3f;
    float y = 1.5f + 2.f * (float)row;
    float z = row == 0 ? 0.05f : (row == 1 ? 1.2f : -1.1f);
    SpawnCrate(sc, Vec3(x, y, z), Vec3(Rand(-2, 2), Rand(-2, 2), Rand(-2, 2)), col);
  }
}

void BuildStaticWorld(Scene& sc) {
  ObjectDesc ground;
  ground.type = PhysType::Static;
  ground.shape = PhysShape::Box;
  ground.position = Vec3(0.f, -1.f, 0.f);
  ground.boxHalf = Vec3(24.f, 1.f, 24.f);
  ground.surfaceIndex = sc.concreteSurface;
  sc.env->CreateObject(ground);

  ObjectDesc shelf = ground;  // shelf: 2 m above the floor, jump-up target
  shelf.position = Vec3(4.f, 1.f, -3.f);
  shelf.boxHalf = Vec3(2.f, 1.f, 2.f);
  sc.env->CreateObject(shelf);
}

// pendulum well clear of the crate stack: pivot at x=-8, ball swings in the xy plane
void BuildPendulum(Scene& sc) {
  sc.pivot = Vec3(-8.f, 7.f, 0.f);
  ObjectDesc d;
  d.type = PhysType::Dynamic;
  d.shape = PhysShape::Sphere;
  d.position = sc.pivot + Vec3(-2.5f, 0.f, 0.f);  // starts horizontal
  d.sphereRadius = 0.5f;
  d.mass = 5.f;
  d.surfaceIndex = sc.concreteSurface;
  sc.ball = sc.env->CreateObject(d);

  ConstraintDesc cd;
  cd.type = ConstraintType::Hinge;
  cd.objB = sc.ball;
  cd.anchor = sc.pivot;
  cd.axis = Vec3(0.f, 0.f, 1.f);  // swing in the xy plane
  sc.hinge = sc.env->CreateConstraint(cd);
}

void ResetScene(Scene& sc) {
  for (const auto& v : sc.crates) sc.env->DestroyObject(v.obj);
  sc.crates.clear();
  SpawnStack(sc, 18);
  sc.player->Teleport(kSpawnFeet);
}

// ---------------- vertex building -------------------------------------
// layout: pos3 uv2 col3 (rhi MeshLayout)
void PushVert(std::vector<float>& v, const Vec3& p, float u, float vUv,
              float shade, const float* color) {
  v.push_back(p.x);
  v.push_back(p.y);
  v.push_back(p.z);
  v.push_back(u);
  v.push_back(vUv);
  v.push_back(color[0] * shade);
  v.push_back(color[1] * shade);
  v.push_back(color[2] * shade);
}

// row-major 3x3 rotation from a unit quaternion
void QuatToBasis(const PhysQuat& q, float m[9]) {
  float x = q.x, y = q.y, z = q.z, w = q.w;
  m[0] = 1 - 2 * (y * y + z * z);
  m[1] = 2 * (x * y - z * w);
  m[2] = 2 * (x * z + y * w);
  m[3] = 2 * (x * y + z * w);
  m[4] = 1 - 2 * (x * x + z * z);
  m[5] = 2 * (y * z - x * w);
  m[6] = 2 * (x * z - y * w);
  m[7] = 2 * (y * z + x * w);
  m[8] = 1 - 2 * (x * x + y * y);
}

struct MeshSink {
  std::vector<float> verts;
  std::vector<uint32_t> indices;
  Vec3 lightDir = Vec3(0.45f, 0.8f, 0.35f);
};

// one shaded quad (two triangles), given 4 world-space corners
void PushQuad(MeshSink& out, const Vec3 corners[4], const Vec3& nrm, const float* color) {
  float len = nrm.Length();
  if (len < 1e-6f) return;
  Vec3 n = nrm * (1.f / len);
  float dot = n.Dot(out.lightDir);
  float shade = 0.45f + 0.55f * std::max(0.f, dot);
  uint32_t base = (uint32_t)(out.verts.size() / 8);
  float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  for (int i = 0; i < 4; i++)
    PushVert(out.verts, corners[i], uvs[i][0], uvs[i][1], shade, color);
  // culling is disabled in the P2 renderer, so winding is not critical
  out.indices.push_back(base + 0);
  out.indices.push_back(base + 1);
  out.indices.push_back(base + 2);
  out.indices.push_back(base + 0);
  out.indices.push_back(base + 2);
  out.indices.push_back(base + 3);
}

// box with rotation basis m (row-major), center t, half extents h
void PushBox(MeshSink& out, const float m[9], const Vec3& t, float hx, float hy,
             float hz, const float* color) {
  // columns of the rotation scaled by the half extents
  Vec3 axes[3] = {Vec3(m[0] * hx, m[3] * hx, m[6] * hx),
                  Vec3(m[1] * hy, m[4] * hy, m[7] * hy),
                  Vec3(m[2] * hz, m[5] * hz, m[8] * hz)};
  for (int a = 0; a < 3; a++) {
    Vec3 nAxis = axes[a];
    Vec3 pu = axes[(a + 1) % 3];
    Vec3 pv = axes[(a + 2) % 3];
    for (int s = 0; s < 2; s++) {
      float sign = s == 0 ? 1.f : -1.f;
      Vec3 faceC = t + nAxis * sign;
      Vec3 cornersP[4] = {faceC - pu - pv, faceC + pu - pv, faceC + pu + pv,
                          faceC - pu + pv};
      PushQuad(out, cornersP, nAxis * sign, color);
    }
  }
}

void PushSphere(MeshSink& out, const Vec3& c, float r, const float* color) {
  // octahedron approximation
  Vec3 top = c + Vec3(0, r, 0), bot = c + Vec3(0, -r, 0);
  Vec3 px = c + Vec3(r, 0, 0), nx = c + Vec3(-r, 0, 0);
  Vec3 pz = c + Vec3(0, 0, r), nz = c + Vec3(0, 0, -r);
  auto tri = [&](const Vec3& a, const Vec3& b, const Vec3& cc) {
    Vec3 nrm = (b - a).Cross(cc - a);
    Vec3 corners[4] = {a, b, cc, cc};  // degenerate quad = one triangle
    PushQuad(out, corners, nrm, color);
  };
  tri(top, px, pz); tri(top, pz, nx); tri(top, nx, nz); tri(top, nz, px);
  tri(bot, pz, px); tri(bot, nx, pz); tri(bot, nz, nx); tri(bot, px, nz);
}

}  // namespace

int main() {
  srand(1);

  // physics world through the shim; default gravity is -9.8 m/s^2
  std::unique_ptr<IPhysicsEnvironment> env(xs::phys::PhysCreateEnvironment());
  Scene scene;
  scene.env = env.get();
  auto* surfaces = scene.env->GetSurfaceProps();
  scene.woodSurface = std::max(0, surfaces->GetSurfaceIndex("wood"));
  scene.concreteSurface = std::max(0, surfaces->GetSurfaceIndex("concrete"));
  BuildStaticWorld(scene);
  SpawnStack(scene, 18);
  BuildPendulum(scene);
  // declared after env so it is destroyed first (controller borrows the world)
  std::unique_ptr<IPhysicsCharacterController> player(
      scene.env->CreateCharacter(kCapsuleRadius, kCapsuleHeight, kSpawnFeet, 0));
  scene.player = player.get();

  // window & renderer
  int winW = 1280, winH = 720;
  if (!xs::platform::CreateWindow("XSource P3 physics demo", winW, winH, winW, winH))
    return 4;
  auto renderer = std::unique_ptr<xs::rhi::IRenderer>(
      xs::rhi::CreateRenderer(xs::rhi::Api::OpenGL2));
  if (!renderer) { std::fprintf(stderr, "no renderer\n"); return 5; }
  int glMaj = 0, glMin = 0;
  if (!renderer->Init(xs::platform::GlProcAddress, glMaj, glMin)) return 6;
  renderer->Resize(winW, winH);
  xs::platform::SetMouseCapture(true);

  // static geometry: ground and shelf
  MeshSink staticMesh;
  {
    float gray[3] = {0.75f, 0.75f, 0.78f};
    float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    PushBox(staticMesh, m, Vec3(0, -1, 0), 24.f, 1.f, 24.f, gray);
    float gray2[3] = {0.55f, 0.62f, 0.72f};
    PushBox(staticMesh, m, Vec3(4, 1, -3), 2.f, 1.f, 2.f, gray2);
  }
  uint32_t staticGpuMesh = renderer->CreateMesh(staticMesh.verts.data(),
                                                staticMesh.verts.size() * 4,
                                                staticMesh.indices.data(),
                                                staticMesh.indices.size());

  // dynamic mesh: worst-case caps for crates + the player capsule
  constexpr size_t kMaxBodies = 257;
  constexpr size_t kVertsPerBody = 24 * 8;  // generous
  constexpr size_t kIndPerBody = 36 + 12;   // boxes need 36
  uint32_t dynMesh = renderer->CreateDynamicMesh(
      kVertsPerBody * kMaxBodies * 32, kIndPerBody * kMaxBodies);

  // camera state
  float camPos[3] = {0.f, 4.f, 12.f};  // used in fly mode only
  float yaw = 270.f, pitch = -12.f;    // yaw 270 looks down -z
  float flySpeed = 8.f;
  bool flyMode = false;
  bool keysDown[512] = {false};

  bool running = true;
  double tPrev = xs::platform::TimeSeconds();
  double acc = 0.0;
  const char* quitAfter = std::getenv("XS_QUIT_AFTER");
  const double quitLimit = quitAfter ? std::atof(quitAfter) : 0.0;
  double tStart = tPrev;
  double lastStat = -1.0;
  // headless test hooks: scripted held keys and a timed jump
  const char* holdKeys = std::getenv("XS_HOLD");
  const char* jumpAtEnv = std::getenv("XS_JUMP_AT");
  const double jumpAt = jumpAtEnv ? std::atof(jumpAtEnv) : -1.0;
  bool jumpDone = false;
  if (holdKeys)
    for (const char* p = holdKeys; *p; ++p) keysDown[(unsigned char)*p] = true;

  while (running) {
    double tNow = xs::platform::TimeSeconds();
    float dt = (float)(tNow - tPrev);
    tPrev = tNow;
    if (dt > 0.1f) dt = 0.1f;
    if (quitLimit > 0.0 && tNow - tStart > quitLimit) break;

    xs::platform::FrameEvents ev;
    ev.mouseCaptured = true;
    xs::platform::PollEvents(ev);
    if (ev.quit) break;
    if (ev.resized) {
      winW = ev.width;
      winH = ev.height;
      renderer->Resize(winW, winH);
    }
    for (int k = 0; k < ev.keyCount; k++) {
      const auto& ke = ev.keys[k];
      if (ke.key < 0 || ke.key >= 512) continue;
      if (ke.key == 27) { running = false; break; }
      if (ke.down && ke.key == 'r') ResetScene(scene);
      if (ke.down && ke.key == 'f') flyMode = !flyMode;
      if (ke.down && ke.key == ' ' && !flyMode) player->Jump(kJumpSpeed);
      keysDown[ke.key] = ke.down;
    }

    if (jumpAt >= 0.0 && !jumpDone && !flyMode && tNow - tStart >= jumpAt) {
      player->Jump(kJumpSpeed);
      jumpDone = true;
    }

    // camera orientation from mouse
    yaw -= ev.mouseX * 0.12f;
    pitch -= ev.mouseY * 0.12f;
    if (pitch > 89.f) pitch = 89.f;
    if (pitch < -89.f) pitch = -89.f;
    const float rad = 3.14159265f / 180.f;
    float sy = std::sin(yaw * rad), cy = std::cos(yaw * rad);
    float sp = std::sin(pitch * rad), cp = std::cos(pitch * rad);
    Vec3 fwd(cy * cp, sp, sy * cp);
    // horizontal basis for movement; right = forward x up
    Vec3 fwdH(cy, 0.f, sy);
    Vec3 rightH(-sy, 0.f, cy);
    bool sprint = keysDown[304];
    float spmul = sprint ? 2.f : 1.f;

    // character wish velocity (character mode) or fly movement
    Vec3 wish(0.f, 0.f, 0.f);
    if (keysDown['w']) wish = wish + fwdH;
    if (keysDown['s']) wish = wish - fwdH;
    if (keysDown['d']) wish = wish + rightH;
    if (keysDown['a']) wish = wish - rightH;
    float wl = wish.Length();
    if (wl > 1e-4f) wish = wish * (kWalkSpeed * spmul / wl);
    else wish = Vec3(0.f, 0.f, 0.f);

    if (flyMode) {
      // fly: W/S/A/D move on the world plane (same as the P2 camera)
      Vec3 mv = wish * (1.f / (kWalkSpeed * spmul));  // unit-length or zero
      camPos[0] += mv.x * flySpeed * spmul * dt;
      camPos[2] += mv.z * flySpeed * spmul * dt;
      if (keysDown[' ']) camPos[1] += flySpeed * spmul * dt;
      if (keysDown[306]) camPos[1] -= flySpeed * spmul * dt;
    }

    // fixed-step simulation: controller first (queries world), then world step
    acc += dt;
    int steps = 0;
    while (acc >= kFixedDt && steps < 4) {
      player->SetWishVelocity(flyMode ? Vec3(0.f, 0.f, 0.f) : wish);
      player->Tick(kFixedDt);
      scene.env->Step(kFixedDt);
      acc -= kFixedDt;
      steps++;
    }
    if (acc > 0.25) acc = 0.0;

    // dynamic vertices: crates, then the controller capsule as a box
    MeshSink out;
    for (const auto& v : scene.crates) {
      float m[9];
      QuatToBasis(v.obj->GetRotation(), m);
      Vec3 t = v.obj->GetPosition();
      if (v.kind == 0) PushBox(out, m, t, v.hx, v.hy, v.hz, v.col);
      else PushSphere(out, t, v.hx, v.col);
    }
    // pendulum: rod from pivot to ball, ball as sphere
    if (scene.ball) {
      const float orange[3] = {1.f, 0.55f, 0.1f};
      const float gray[3] = {0.6f, 0.6f, 0.65f};
      Vec3 bp = scene.ball->GetPosition();
      PushSphere(out, bp, 0.5f, orange);
      Vec3 rod = bp - scene.pivot;
      float len = rod.Length();
      if (len > 1e-4f) {
        Vec3 d = rod * (1.f / len);
        // basis with column 1 along the rod; x' = z-axis, so the rod lies in xy
        float m[9] = {0.f, d.x, -d.y, 0.f, d.y, d.x, 1.f, d.z, 0.f};
        PushBox(out, m, scene.pivot + rod * 0.5f, 0.04f, 0.5f * len, 0.04f, gray);
      }
    }
    const Vec3 feet = player->GetFeetPosition();
    {
      float ident[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
      float yellow[3] = {1.f, 0.85f, 0.2f};
      Vec3 center = feet + Vec3(0.f, kCapsuleRadius + 0.5f * kCapsuleHeight, 0.f);
      PushBox(out, ident, center, kCapsuleRadius,
              kCapsuleRadius + 0.5f * kCapsuleHeight, kCapsuleRadius, yellow);
    }
    if (!out.indices.empty())
      renderer->UpdateDynamicMesh(dynMesh, out.verts.data(), out.verts.size() * 4,
                                  out.indices.data(), out.indices.size());

    // periodic stats line
    if (tNow - tStart - lastStat > 1.98) {
      lastStat = tNow - tStart;
      int below = 0, asleepCount = 0;
      for (const auto& v : scene.crates) {
        if (v.obj->GetPosition().y < -1.5f) below++;
        if (v.obj->IsAsleep()) asleepCount++;
      }
      std::printf("[phys] t=%.1f bodies=%zu asleep=%d belowGround=%d | player feet=(%.2f,%.2f,%.2f) grounded=%d\n",
                  tNow - tStart, scene.crates.size(), asleepCount, below,
                  feet.x, feet.y, feet.z, player->IsOnGround() ? 1 : 0);
      if (scene.ball) {
        Vec3 bp = scene.ball->GetPosition();
        std::printf("[phys] pendulum ball=(%.2f,%.2f,%.2f) angle=%.3f rad\n",
                    bp.x, bp.y, bp.z, scene.hinge ? scene.hinge->GetCurrentValue() : 0.f);
      }
    }

    // camera: fly = free; character = orbit behind the capsule
    Vec3 eye, target;
    if (flyMode) {
      eye = Vec3(camPos[0], camPos[1], camPos[2]);
      target = eye + fwd;
    } else {
      // third person, low and close: eye level about 1.5 m, 3 m behind the player
      target = feet + Vec3(0.f, 1.1f, 0.f);
      eye = target - fwd * 3.f;
    }
    xs::Mat4 view = xs::Mat4::LookAt(eye, target, Vec3(0, 1, 0));
    xs::Mat4 proj = xs::Mat4::Perspective(75.f, (float)winW / (float)winH, 0.1f, 200.f);
    xs::Mat4 vp = proj * view;

    renderer->BeginFrame(0.16f, 0.24f, 0.42f);
    renderer->DrawMesh(staticGpuMesh, 0, vp, 1, 1, 1, false);
    if (!out.indices.empty()) renderer->DrawMesh(dynMesh, 0, vp, 1, 1, 1, false);
    renderer->EndFrame();
    xs::platform::SwapBuffers();
  }

  // PPM capture hook (CI/verification)
  {
    const char* shot = std::getenv("XS_SCREENSHOT");
    if (shot && *shot) {
      using PFN_rd_t = void (*)(int, int, int, int, unsigned, unsigned, void*);
      PFN_rd_t rd = (PFN_rd_t)xs::platform::GlProcAddress("glReadPixels");
      if (rd) {
        std::vector<uint8_t> rgb((size_t)winW * winH * 3);
        rd(0, 0, winW, winH, 0x1907, 0x1401, rgb.data());
        std::vector<uint8_t> flipped(rgb.size());
        for (int y = 0; y < winH; y++)
          std::memcpy(flipped.data() + (size_t)y * winW * 3,
                      rgb.data() + (size_t)(winH - 1 - y) * winW * 3,
                      (size_t)winW * 3);
        FILE* f = std::fopen(shot, "wb");
        if (f) {
          std::fprintf(f, "P6\n%d %d\n255\n", winW, winH);
          std::fwrite(flipped.data(), 1, flipped.size(), f);
          std::fclose(f);
          std::printf("[phys] screenshot saved: %s\n", shot);
        }
      }
    }
  }
  xs::platform::ShutdownWindow();
  std::printf("clean exit\n");
  return 0;
}
