// xsource: RHI interface. First backend: OpenGL 2.0+/3.x core via proc loader.
// Vulkan and the OpenGL family (GL 2.0+, GLES, WebGL) follow the same interface.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

#include "xsource/math.hpp"
#include "xsource/pixels.hpp"

namespace xs::rhi {

enum class Api { OpenGL2, Vulkan12 };

// fixed vertex layout for single-texture blended draws (P2):
//   pos(3f) texUV(2f) color(4f)  = 36 bytes
// The vertex alpha multiplies the texel's alpha in blended draws (it fades
// decals/particles/blob shadows per vertex); opaque draws force alpha 1.
struct MeshLayout {
  static constexpr size_t kStride = 36;
  static constexpr int kPosOffset = 0;
  static constexpr int kUVOffset = 12;
  static constexpr int kColorOffset = 20;
};

// lightmapped world geometry (P4 lightmaps): pos3 uv2 col3 lm2 = 40 bytes
struct LitMeshLayout {
  static constexpr size_t kStride = 40;
  static constexpr int kPosOffset = 0;
  static constexpr int kUVOffset = 12;
  static constexpr int kColorOffset = 20;
  static constexpr int kLMOffset = 32;
};

// 2D / UI geometry (menus, HUD, console text): pos2 uv2 rgba = 32 bytes.
// Positions are window pixels; the shader projects them with an ortho matrix.
struct Mesh2DLayout {
  static constexpr size_t kStride = 32;
  static constexpr int kPosOffset = 0;
  static constexpr int kUVOffset = 8;
  static constexpr int kColorOffset = 16;
};

// the world's vertex (Source's brush and displacement surfaces): the lit
// layout's first 10 floats, then the surface normal, the tangent basis
// (TangentSpaceComputeBasis), the bumped lightmaps' atlas step and the
// WorldVertexTransition blend: pos3 uv2 col3 lm2 nrm3 tanS3 tanT3 bump1 alpha1
struct WorldMeshLayout {
  static constexpr size_t kFloats = 21;
  static constexpr size_t kStride = kFloats * 4;
};

// one world material's draw (the LightmappedGeneric / WorldVertexTransition
// parameters XSource renders); textures 0 take the renderer's defaults
struct WorldMaterial {
  uint32_t base = 0, lightmap = 0;
  uint32_t base2 = 0;      // $basetexture2 (blended by the vertex alpha)
  uint32_t bump = 0;       // $bumpmap (tangent-space normal map)
  uint32_t env = 0;        // the cubemap as an octahedral 2D map
  uint32_t mask = 0;       // the envmap mask (rgb); 0 = white
  uint32_t bump2 = 0;      // $bumpmap2 (WorldVertexTransition: blended like the base)
  bool hasBase2 = false, hasBump = false, bumpLightmaps = false, hasEnv = false;
  bool maskFromBumpAlpha = false;  // $normalmapalphaenvmapmask
  float envTint[3] = {1.f, 1.f, 1.f};
  float envContrast = 0.f, envSaturation = 1.f;  // $envmapcontrast, $envmapsaturation
  // Source's Phong term, the first PBR stage (GGX from Godot's forward
  // lighting): $phong, $phongexponent, $phongboost, $phongtint. The flashlight
  // is the direct light; the envmap remains the reflection term.
  bool hasPhong = false;
  bool phongBaseAlphaMask = false;  // $basemapalphaphongmask
  float phongExponent = 8.f;
  float phongBoost = 1.f;
  float phongTint[3] = {1.f, 1.f, 1.f};
  // $detail: the texture, $detailscale, $detailblendfactor, $detailblendmode (-1: none)
  uint32_t detail = 0;
  float detailScale = 4.f, detailFactor = 1.f;
  int detailMode = -1;
  // $selfillum: the mask (r: base alpha or $selfillummask) and $selfillumtint
  bool selfIllum = false;
  uint32_t selfIllumMask = 0;
  float selfIllumTint[3] = {1.f, 1.f, 1.f};
  // the Water shader: $normalmap in `bump`, the cubemap in `env`, the frame
  // behind in `refraction`, $fogcolor, $refractamount, $reflectamount, the
  // two scroll offsets of this frame
  bool water = false;
  uint32_t refraction = 0;
  // `fogColor`: the Water shader's $fogcolor; for the other draws it carries
  // the world fog's color of this frame (env_fog_controller), the values in
  // `fogOn/fogStart/fogEnd/fogMaxDensity` switching the range fog on
  float fogColor[3] = {0.1f, 0.15f, 0.15f};
  bool fogOn = false;
  float fogStart = 0.f, fogEnd = 0.f, fogMaxDensity = 1.f;
  float refractAmount = 0.5f, reflectAmount = 1.f;
  float scroll[4] = {0.f, 0.f, 0.f, 0.f};
  float eye[3] = {0.f, 0.f, 0.f};
  // the UnlitTwoTexture shader's $texture2 (the Combine monitors' scanline
  // over the _rt_camera feed, base = base * texture2): sampled at
  // (u, fract(v - overlayOffset)), the offset being the TextureScroll proxy's
  // scroll of this frame
  uint32_t overlay = 0;
  bool hasOverlay = false;
  float overlayOffset = 0.f;
};

struct IRenderer {
  virtual ~IRenderer() {}

  // procLoader must return GL (or backend) function pointers; assumed current context
  virtual bool Init(void* (*procLoader)(const char* name), int& outMajor, int& outMinor) = 0;
  virtual void Shutdown() = 0;

  virtual void Resize(int w, int h) = 0;
  virtual void BeginFrame(float clearR, float clearG, float clearB) = 0;
  virtual void EndFrame() = 0; // note: present is caller's job (platform.SwapBuffers)

  // textures: RGBA8; uTex = [0..1] uv space
  virtual uint32_t CreateTexture(const ImageRgba& img) = 0;
  virtual void DestroyTexture(uint32_t handle) = 0;
  // new texels for an RGBA8 texture of the same size and no mip chain (the RTT
  // shadows, the glyph atlas): no new texture, nothing waits for the GPU.
  // False when the backend cannot (the caller re-creates the texture).
  virtual bool UpdateTexture(uint32_t handle, const ImageRgba& img) {
    (void)handle;
    (void)img;
    return false;
  }

  // meshes: vertex data in fixed layout; indices 32-bit
  virtual uint32_t CreateMesh(const void* vdata, size_t vbytes, const void* idata,
                              size_t icount) = 0;
  virtual void DestroyMesh(uint32_t handle) = 0;

  // draw: mask = mesh; textures bound per-draw for batching simplicity (P2)
  virtual void DrawMesh(uint32_t mesh, uint32_t texture, const Mat4& viewProj,
                        float r, float g, float b, bool blend) = 0;

  // dynamic mesh (physics debug / transient geometry, P3): allocate max sizes
  // once, then update with varying content each frame (GL_DYNAMIC_DRAW).
  virtual uint32_t CreateDynamicMesh(size_t maxVBytes, size_t maxICount) = 0;

  // lit meshes: diffuse texture times lightmap atlas page (texture 0 and 1).
  // `lightmap` 0 means "no lightmap" (full brightness).
  virtual uint32_t CreateLitMesh(const void* vdata, size_t vbytes, const void* idata,
                                 size_t icount) = 0;
  virtual void DrawLitMesh(uint32_t mesh, uint32_t texture, uint32_t lightmap,
                           const Mat4& viewProj) = 0;
  // 2D pass (UI over the world): vertices in Mesh2DLayout, positions in window
  // pixels; `ortho` is a top-left-origin projection. Source's two HUD blend
  // modes: normal transparent (SRC_ALPHA / ONE_MINUS_SRC_ALPHA) and additive
  // glow digits (SRC_ALPHA / ONE). The painter's order inside the mesh is kept.
  virtual void Draw2DMesh(uint32_t mesh, uint32_t texture, const Mat4& ortho,
                          bool additive) = 0;

  // clears the depth buffer only (UI drawn after the world)
  virtual void ClearDepth() = 0;
  virtual void UpdateDynamicMesh(uint32_t mesh, const void* vdata, size_t vbytes,
                                 const void* idata, size_t icount) = 0;
  // vertical sync of the presented frames (the OpenGL path follows the platform's
  // swap interval instead, so this is a no-op there)
  virtual void SetVsync(bool on) { (void)on; }
  // mat_wireframe: draw the mesh edges as lines (Source FCVAR_CHEAT cvar).
  // The backends that cannot do it stay silent (no-op), the demo prints a note.
  virtual void SetWireframe(bool on) { (void)on; }
  // back-face culling of the lit meshes (Source culls every surface but $nocull
  // materials). Front faces are wound clockwise on the screen: the BSP face
  // order (clockwise seen from the front); the caller orients other geometry so.
  virtual void SetCullBackFaces(bool on) { (void)on; }
  // the filtering of mipmapped textures (Source mat_trilinear / mat_forceaniso /
  // mat_picmip): mode 0 bilinear, 1 trilinear, 2..16 anisotropic (with
  // trilinear); picmip skips that many top mip levels (lower texture detail)
  virtual void SetTextureFiltering(int mode, int picmip) { (void)mode; (void)picmip; }
  // the player's flashlight on the lit meshes drawn after this call: a spot at
  // `pos` along `dir` (world space), cone of fovDeg, light fading out to farZ,
  // attenuation linear/distance (Source's r_flashlight* model: constant 0,
  // linear 100, quadratic 0, far 750, fov 45). Off: on = false.
  // the flashlight's shadow map (Source: r_flashlightdepthtexture): the lit meshes
  // drawn between BeginShadowPass and EndShadowPass only write their depth as
  // seen through lightViewProj (masked texels cut out); the lit draws after it
  // compare against that depth. Call after SetFlashlight (the pass uses its
  // position and reach) and before any other draw of the frame. False: no pass
  // (the backend has none, or the frame's main drawing already began).
  virtual bool BeginShadowPass(int size, const Mat4& lightViewProj) {
    (void)size; (void)lightViewProj;
    return false;
  }
  virtual void EndShadowPass() {}
  // the flashlight's projected texture (Source: effects/flashlight001), 0 = a plain spot
  // HDR (Source's integer HDR on the PC: every 3D pixel shader multiplies its
  // result by the tone map scale before the 8-bit target); 1 = off
  virtual void SetToneMapScale(float scale) { (void)scale; }
  // the world's surfaces (WorldMeshLayout) with their material's textures
  virtual uint32_t CreateWorldMesh(const void* vdata, size_t vbytes, const void* idata, size_t icount) {
    (void)vdata; (void)vbytes; (void)idata; (void)icount;
    return 0;
  }
  virtual void DrawWorldMesh(uint32_t mesh, const WorldMaterial& m, const Mat4& viewProj) {
    (void)mesh; (void)m; (void)viewProj;
  }
  // the next DrawWorldMesh draws only these {first index, index count} pairs
  // of its mesh (the visible faces of a world batch: Source draws each
  // material's surface list of the frame); n == 0 draws the whole mesh. The
  // array must stay alive until that draw, which consumes it.
  virtual void SetIndexRanges(const uint32_t* firstCount, size_t n) {
    (void)firstCount;
    (void)n;
  }
  // the offscreen render of a render target camera (_rt_camera, Source's
  // point_camera + func_monitor): BeginCameraRender opens a target the size of
  // the camera's render (the point camera's `resolution`, square); the draws
  // until EndCameraRender go there (the pipelines are reused, the caller draws
  // the scene from the camera's view), and EndCameraRender returns the feed as
  // a texture handle (0 = unavailable this frame or unsupported). Because the
  // main view may start right after, EndCameraRender ends the pass; the clear
  // is the BeginFrame colour. The handle stays valid across frames (Source's
  // CRenderTargetManager keeps the RT texture alive too).
  virtual bool BeginCameraRender(int w, int h) {
    (void)w; (void)h;
    return false;
  }
  virtual uint32_t EndCameraRender() { return 0; }
  // the frame drawn so far copied into a screen-sized texture (the water's
  // refraction); the frame continues on top. 0 when unavailable
  virtual uint32_t GrabFrameTexture() { return 0; }
  // the lit draws' blending (the material's $translucent / $additive / $alpha
  // and the $alphatestreference cut): mode 0 opaque (texels under alphaRef
  // cut), 1 alpha blend, 2 additive; blended draws write no depth
  // Source's env_fog_controller range fog for the lit (prop/model) shader:
  // the same start/end/maxdensity/color the world shader uses this frame
  virtual void SetWorldFog(const float color[3], float start, float end, float density,
                           const float eye[3]) {
    (void)color; (void)start; (void)end; (void)density; (void)eye;
  }
  virtual void SetLitBlend(int mode, float alpha = 1.f, float alphaRef = 0.5f) {
    (void)mode; (void)alpha; (void)alphaRef;
  }
  // RGBA16F textures (the HDR lightmap pages, the HDR skies): w*h*4 half
  // floats (xs::FloatToHalf), linear filtering, no mip chain. 0 when the
  // backend has no float textures (the caller falls back to RGBA8).
  virtual uint32_t CreateTextureHalf(int w, int h, const uint16_t* rgba) {
    (void)w; (void)h; (void)rgba;
    return 0;
  }
  // Source's integer-HDR post process of the 3D view (the client's
  // DoEnginePostProcessing, HDR_TYPE_INTEGER path): the frame drawn so far is
  // copied (_rt_FullFrameFB) and downsampled to a quarter (_rt_SmallFB0: the
  // bloom shape in rgb, the exposure meter's luminance in alpha), blurred along
  // x (_rt_SmallFB1) and y (back into _rt_SmallFB0, times bloomAmount), and the
  // bloom is added to the frame (Engine_Post); the frame continues on top (the
  // UI). Call once, after the 3D view and the view model. False: unavailable
  // this frame (the targets are being made, or the backend has no post pass).
  // camera-only temporal antialiasing (no motion vectors): the current depth
  // is reprojected with the previous view-projection, the history is clamped to
  // the 3x3 neighbourhood and rejected on a depth/UV discontinuity.
  struct TaaParams {
    bool enabled = false;
    Mat4 invViewProj;       // inverse of the current unjittered VP
    Mat4 prevViewProj;      // the previous unjittered VP
    float jitter[2] = {0.f, 0.f};      // current subpixel offset, pixels
    float prevJitter[2] = {0.f, 0.f};  // the previous frame's offset
    float blend = 0.1f;     // history weight (0..1)
    float clampScale = 1.f; // neighbourhood clamp expansion
    bool reset = false;     // drop the history (map change, resize, teleport)
  };
  struct PostParams {
    bool bloom = false;         // add the bloom
    float bloomAmount = 1.f;    // BlurFilterY's $bloomamount (GetBloomAmount)
    float bloomTint[4] = {0.3f, 0.59f, 0.11f, 2.2f};  // r_bloomtint{r,g,b,exponent}
    bool meter = false;         // keep the quarter-size luminance for ReadLumaMeter
    TaaParams taa;              // optional temporal resolve before the bloom
  };
  virtual bool PostProcess(const PostParams& p) { (void)p; return false; }
  // the latest finished meter readback (an earlier frame's PostProcess with
  // meter): one byte per texel, 255 * L^(1/2.2) of the linear luminance, w x h
  // texels of the quarter-size target. False when none is ready yet.
  virtual bool ReadLumaMeter(std::vector<uint8_t>& lum, int& w, int& h) {
    (void)lum; (void)w; (void)h;
    return false;
  }
  virtual void SetFlashlightTexture(uint32_t texture) { (void)texture; }
  virtual void SetFlashlight(bool on, const float pos[3], const float dir[3], float fovDeg,
                             float farZ, float linearAtten) {
    (void)on; (void)pos; (void)dir; (void)fovDeg; (void)farZ; (void)linearAtten;
  }
  // GPU timing of the frame's phases (the GPU side of the vprof budget): a
  // timestamp is written at each marker of a frame; GpuTimings gives the
  // average GPU milliseconds between consecutive markers since the last call
  // ("name ms ..."), false when the backend has no timer or nothing was timed.
  virtual void EnableGpuTiming(bool on) { (void)on; }
  virtual void GpuMarker(const char* name) { (void)name; }
  virtual bool GpuTimings(std::string& out) {
    (void)out;
    return false;
  }
  // RGB8 readback of the presented frame (screenshot hook); false when the
  // backend cannot or the frame is not ready. wantW/wantH is the caller's
  // window size, used when the backend cannot query its own.
  virtual bool CaptureFrame(std::vector<uint8_t>& rgb, int& outW, int& outH,
                            int wantW = 0, int wantH = 0) {
    (void)rgb; (void)outW; (void)wantW; (void)wantH;
    return false;
  }
};

// creates a renderer; api may be unsupported -> returns nullptr
IRenderer* CreateRenderer(Api api);
// the backends (src/rhi/rhi_gl.cpp, rhi_vulkan.cpp); each exists only when the
// build compiled it in (XS_HAS_GL, XS_HAS_VULKAN; see xsource/build_config.hpp)
IRenderer* CreateGlRenderer();
IRenderer* CreateVulkanRenderer();

} // namespace xs::rhi
