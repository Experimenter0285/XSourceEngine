// xsource: Vulkan renderer (the IRenderer interface of rhi.hpp).
// One frame is in flight at a time. Static meshes live in host-visible buffers;
// dynamic meshes (text, UI) are copied into a per-frame arena at every update, so
// two updates of one mesh in one frame each draw their own data, as the OpenGL
// path does. Textures are uploaded through staging buffers with a synchronous copy.
// The shaders are the GLSL files in src/rhi/shaders, compiled to SPIR-V at build time.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
// volk loads the Vulkan loader at run time. The full build must start on a
// machine without vulkan-1.dll/libvulkan too: the system analyzer then picks
// OpenGL instead of the program dying in the dynamic loader.
#include "volk.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The Vulkan structs are aggregate-initialised with sType only; the remaining
// members are zero by the C++ rules, which is what Vk*CreateInfo wants.
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#include "vk_shaders.hpp"
#include "xsource/memory_stats.hpp"
#include "xsource/platform.hpp"
#include "xsource/rhi.hpp"

namespace xs::rhi {
namespace {

constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkDeviceSize kArenaBytes = 32u << 20;  // dynamic geometry per frame
constexpr uint32_t kMaxSets = 8192;              // descriptor sets (texture pairs)
constexpr uint32_t kBindings = 13;                // the sampler slots of a set

// temporary frame diagnostics (env XS_VKDIAG): per-frame draw counters and the
// command submit results, for locating a silent black frame
static uint64_t g_diagDraws = 0, g_diagDynDraws = 0, g_diagNullSets = 0;
static uint64_t g_diagEmptyMesh = 0, g_diagNoBuffer = 0, g_diagMissMesh = 0;
static uint64_t g_diagNoFrame = 0;
static int g_diagFrame = 0;

struct Buffer {
  VkBuffer buf = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  uint8_t* mapped = nullptr;
  bool coherent = true;  // false: a cached readback buffer that needs an invalidate before the CPU reads it
};

struct Image {
  VkImage img = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  uint32_t mips = 1;  // > 1: a mip chain, sampled with samplerMip_
  int w = 0, h = 0;
  VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
};

struct Mesh {
  Buffer vbo, ibo;               // static meshes
  // dynamic meshes: the first update of a frame goes into the mesh's own
  // buffer, which keeps the data across frames (a sleeping prop is not
  // re-uploaded, as the OpenGL path's per-mesh buffer keeps it); a second
  // update in the same frame goes into the frame arena (a text mesh drawn
  // several times with different content)
  bool dynamic = false;
  Buffer own;
  bool inArena = false;
  uint64_t frame = 0;            // the frame of the last update
  VkDeviceSize vOff = 0, iOff = 0;
  uint32_t indexCount = 0;
};

// push constants of the lit and plain pipelines
struct PushLit {
  float viewProj[16];
  float flashPos[4];   // xyz, w: on
  float flashDir[4];   // xyz, w: far
  float flashCone[4];  // cos outer, cos inner, linear attenuation
  float tone[4];       // x: the HDR tone map scale
};
// the world pipeline's push block: the lit one, then the eye, $envmaptint and
// the material's switches (a 256-byte push range: the desktop GPUs' usual limit)
struct PushWorld {
  PushLit lit;
  float eye[4];
  float envTint[4];
  float flags[4];
  float detail[4];
  float extra[4];
  float water1[4];
  float water2[4];
  float fog[4];  // the world's range fog: x start, y end, z maxdensity; the
                 // color rides water2.rgb and the on-flag water2.a (free on
                 // the non-water draws, as in the shader)
};
struct PushPlain {
  float viewProj[16];
  float tint[4];  // rgb tint; w = 1 when the draw blends
};
// the post-process passes (post_downsample / post_blur)
struct PushPost {
  float a[4];
  float b[4];
  float c[4];
};
// the temporal resolve's push block (invVP, prevVP, blend/clamp/reset, jitter, texel)
struct PushTaa {
  float inv[16];
  float prev[16];
  float params[4];
  float jitter[4];
  float texel[2];
};
uint32_t Align(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

class VulkanRenderer final : public IRenderer {
 public:
  ~VulkanRenderer() override { Shutdown(); }

  bool Init(void* (*)(const char*), int& outMajor, int& outMinor) override {
    outMajor = 1;
    outMinor = 1;
    if (volkInitialize() != VK_SUCCESS) {
      std::fprintf(stderr, "[vk] the Vulkan loader is not installed\n");
      return false;
    }
    const uint32_t loaderVersion = volkGetInstanceVersion();
    if (loaderVersion < VK_API_VERSION_1_1) {
      std::fprintf(stderr, "[vk] loader %u.%u, Vulkan 1.1 is required\n",
                   VK_API_VERSION_MAJOR(loaderVersion), VK_API_VERSION_MINOR(loaderVersion));
      return false;
    }
    if (!CreateInstance() || !CreateSurface() || !PickDevice() || !CreateDevice()) return false;
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queueFamily_;
    if (vkCreateCommandPool(device_, &pci, nullptr, &cmdPool_) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = cmdPool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &cai, &cmd_) != VK_SUCCESS) return false;
    if (vkAllocateCommandBuffers(device_, &cai, &uploadCmd_) != VK_SUCCESS) return false;

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (vkCreateFence(device_, &fci, nullptr, &inFlight_) != VK_SUCCESS ||
        vkCreateSemaphore(device_, &sci, nullptr, &imageAvailable_) != VK_SUCCESS)
      return false;

    if (!CreateSampler() || !CreateDescriptors() || !CreateRenderPass() || !CreatePipelines())
      return false;
    arena_ = MakeBuffer(kArenaBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    if (!arena_.buf) return false;

    // the defaults: a magenta and black checker for missing textures, and the
    // lightmap that means "full brightness" (the lit shader doubles it)
    ImageRgba checker;
    checker.w = checker.h = 2;
    checker.pixels = {255, 0, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 255, 255};
    defaultTex_ = CreateTexture(checker);
    ImageRgba white;
    white.w = white.h = 1;
    white.pixels = {128, 128, 128, 255};
    whiteLm_ = CreateTexture(white);
    {
      ImageRgba one;
      one.w = one.h = 1;
      one.pixels = {255, 255, 255, 255};
      whiteTex_ = CreateTexture(one);
      one.pixels = {128, 128, 255, 255};  // a flat tangent-space normal
      flatNormal_ = CreateTexture(one);
      one.pixels = {0, 0, 0, 255};
      blackTex_ = CreateTexture(one);
    }

    std::printf("[vk] device: %s\n", deviceName_.c_str());
    return true;
  }

  // write the compiled pipelines once, right after creation: xs_demo's static
  // app object is never destructed, so the renderer destructor cannot do it
  void SavePipelineCache() {
    if (!pipelineCache_ || !device_) return;
    size_t bytes = 0;
    if (vkGetPipelineCacheData(device_, pipelineCache_, &bytes, nullptr) != VK_SUCCESS || !bytes) return;
    std::vector<uint8_t> data(bytes);
    if (vkGetPipelineCacheData(device_, pipelineCache_, &bytes, data.data()) != VK_SUCCESS) return;
    if (std::FILE* f = std::fopen("xs_vk_pipeline.cache.tmp", "wb")) {
      std::fwrite(data.data(), 1, bytes, f);
      std::fclose(f);
      std::remove("xs_vk_pipeline.cache");
      std::rename("xs_vk_pipeline.cache.tmp", "xs_vk_pipeline.cache");
    }
  }

  void Shutdown() override {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& kv : meshes_) {
      FreeBuffer(kv.second.vbo);
      FreeBuffer(kv.second.ibo);
      FreeBuffer(kv.second.own);
    }
    meshes_.clear();
    for (Buffer& b : retiredBufs_) FreeBuffer(b);
    retiredBufs_.clear();
    for (auto& kv : textures_) FreeImage(kv.second);
    textures_.clear();
    DestroySwapchain();
    if (renderPass_) vkDestroyRenderPass(device_, renderPass_, nullptr);
    if (loadPass_) vkDestroyRenderPass(device_, loadPass_, nullptr);
    if (loadDepthPass_) vkDestroyRenderPass(device_, loadDepthPass_, nullptr);
    loadPass_ = loadDepthPass_ = VK_NULL_HANDLE;
    refract_ = Image{};  // freed with the textures
    if (monitorFb_) vkDestroyFramebuffer(device_, monitorFb_, nullptr);
    monitorFb_ = VK_NULL_HANDLE;
    if (monitorRp_) vkDestroyRenderPass(device_, monitorRp_, nullptr);
    monitorRp_ = VK_NULL_HANDLE;
    monitorColor_ = Image{};  // freed with the textures
    FreeImage(monitorDepth_);
    for (int i = 0; i < 2; i++) {
      if (smallFb_[i]) vkDestroyFramebuffer(device_, smallFb_[i], nullptr);
      smallFb_[i] = VK_NULL_HANDLE;
      FreeImage(small_[i]);
    }
    FreeBuffer(lumaRead_);
    FreeBuffer(upload_);
    if (gpuPool_) vkDestroyQueryPool(device_, gpuPool_, nullptr);
    gpuPool_ = VK_NULL_HANDLE;
    if (postRp_) vkDestroyRenderPass(device_, postRp_, nullptr);
    postRp_ = VK_NULL_HANDLE;
    if (taaPipe_) vkDestroyPipeline(device_, taaPipe_, nullptr);
    taaPipe_ = VK_NULL_HANDLE;
    if (taaPipeLayout_) vkDestroyPipelineLayout(device_, taaPipeLayout_, nullptr);
    taaPipeLayout_ = VK_NULL_HANDLE;
    if (taaDescPool_) vkDestroyDescriptorPool(device_, taaDescPool_, nullptr);
    taaDescPool_ = VK_NULL_HANDLE;
    if (taaDescLayout_) vkDestroyDescriptorSetLayout(device_, taaDescLayout_, nullptr);
    taaDescLayout_ = VK_NULL_HANDLE;
    if (taaRp_) vkDestroyRenderPass(device_, taaRp_, nullptr);
    taaRp_ = VK_NULL_HANDLE;
    if (taaFs_) vkDestroyShaderModule(device_, taaFs_, nullptr);
    taaFs_ = VK_NULL_HANDLE;
    if (samplerClamp_) vkDestroySampler(device_, samplerClamp_, nullptr);
    samplerClamp_ = VK_NULL_HANDLE;
    for (VkPipeline p : {litPipe_, litCullPipe_, litBlendPipe_, litAddPipe_, plainOpaque_, plainBlend_,
                         uiTransparent_, uiAdditive_, worldPipe_, worldCullPipe_, worldBlendPipe_, worldAddPipe_,
                         postDown_, postBlur_, postAdd_})
      if (p) vkDestroyPipeline(device_, p, nullptr);
    if (pipeLayout_) vkDestroyPipelineLayout(device_, pipeLayout_, nullptr);
    if (descPool_) vkDestroyDescriptorPool(device_, descPool_, nullptr);
    if (descLayout_) vkDestroyDescriptorSetLayout(device_, descLayout_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    if (samplerMip_) vkDestroySampler(device_, samplerMip_, nullptr);
    for (VkShaderModule m : {litVs_, litFs_, plainVs_, plainFs_, uiVs_, uiFs_, postVs_, postDownFs_, postBlurFs_,
                             postAddFs_})
      if (m) vkDestroyShaderModule(device_, m, nullptr);
    FreeBuffer(arena_);
    FreeBuffer(captureBuf_);
    if (imageAvailable_) vkDestroySemaphore(device_, imageAvailable_, nullptr);
    if (inFlight_) vkDestroyFence(device_, inFlight_, nullptr);
    if (cmdPool_) vkDestroyCommandPool(device_, cmdPool_, nullptr);
    if (pipelineCache_) {
      size_t bytes = 0;
      if (vkGetPipelineCacheData(device_, pipelineCache_, &bytes, nullptr) == VK_SUCCESS && bytes) {
        std::vector<uint8_t> data(bytes);
        if (vkGetPipelineCacheData(device_, pipelineCache_, &bytes, data.data()) == VK_SUCCESS) {
          if (std::FILE* f = std::fopen("xs_vk_pipeline.cache.tmp", "wb")) {
            std::fwrite(data.data(), 1, bytes, f);
            std::fclose(f);
            std::remove("xs_vk_pipeline.cache");
            std::rename("xs_vk_pipeline.cache.tmp", "xs_vk_pipeline.cache");
          }
        }
      }
      vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
      pipelineCache_ = VK_NULL_HANDLE;
    }
    // The device and up (surface, instance) are left as-is: destroying any of
    // them walks into the broken NVIDIA 580 wayland teardown (wl_proxy_*
    // segfault). The OS reclaims them at process exit.
    device_ = VK_NULL_HANDLE;
    instance_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
    instance_ = VK_NULL_HANDLE;
  }

  void SetVsync(bool on) override {
    if (on == vsync_) return;
    vsync_ = on;
    needRecreate_ = true;  // the presentation mode is part of the swapchain
  }

  void Resize(int w, int h) override {
    if (w != extentW_ || h != extentH_) needRecreate_ = true;
  }

  void BeginFrame(float r, float g, float b) override {
    if (!device_) return;
    // a frame begun inside another one (the loading screen of a level change
    // started mid-frame): the open frame is submitted first, otherwise the wait
    // for its fence below never returns
    if (frameActive_) EndFrame();
    if (filterDirty_) ApplyFilterChange();
    if (!frameActive_ && g_diagNoFrame)
      std::printf("[vk] frame %d: BeginFrame after %llu silent draw refusals\n", g_diagFrame,
                  (unsigned long long)g_diagNoFrame);
    if (needRecreate_ || !swapchain_) {
      if (!RecreateSwapchain()) {
        std::printf("[vk] frame %d: BeginFrame bails (no swapchain)\n", g_diagFrame);
        return;  // minimised: no frame
      }
    }
    vkWaitForFences(device_, 1, &inFlight_, VK_TRUE, UINT64_MAX);
    if (cookieDirty_) {
      cookieDirty_ = false;
      ResetDescriptorSets();
    }
    frameNo_++;
    uploadUsed_ = 0;  // the last frame's texture copies are done
    for (Buffer& b : retiredBufs_) FreeBuffer(b);  // dynamic mesh buffers outgrown last frame
    retiredBufs_.clear();
    if (lumaPending_ && lumaRead_.mapped && smallW_ > 0) {  // the last frame's exposure meter
      const size_t n = (size_t)smallW_ * (size_t)smallH_;
      Invalidate(lumaRead_);
      lumaCpu_.resize(n);
      for (size_t i = 0; i < n; i++) lumaCpu_[i] = lumaRead_.mapped[i * 4 + 3];
      lumaW_ = smallW_;
      lumaH_ = smallH_;
      lumaReady_ = true;
      lumaPending_ = false;
    }
    if (postWanted_) {
      postWanted_ = false;
      EnsurePostImages();
    }
    if (refractWanted_) {
      refractWanted_ = false;
      EnsureRefractImage();
    }
    if (!deferredFree_.empty()) {  // textures dropped during the last frame
      for (Image& img : deferredFree_) FreeImage(img);
      deferredFree_.clear();
      ResetDescriptorSets();
    }
    uint32_t idx = 0;
    const VkResult ar = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, imageAvailable_,
                                              VK_NULL_HANDLE, &idx);
    if (ar == VK_ERROR_OUT_OF_DATE_KHR) {
      std::printf("[vk] frame %d: acquire OUT_OF_DATE\n", g_diagFrame);
      needRecreate_ = true;
      return;
    }
    if (ar != VK_SUCCESS) std::printf("[vk] frame %d: acquire=%d\n", g_diagFrame, (int)ar);
    vkResetFences(device_, 1, &inFlight_);
    imageIndex_ = idx;
    arenaUsed_ = 0;

    ReadGpuTimestamps();
    vkResetCommandBuffer(cmd_, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);
    gpuCount_ = 0;
    if (gpuOn_ && gpuPool_) {
      vkCmdResetQueryPool(cmd_, gpuPool_, 0, kGpuMarks);
      gpuNames_[0] = "frame start";
      vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, gpuPool_, 0);
      gpuCount_ = 1;
    }

    // the main render pass begins with the first draw (MainPass), so a shadow
    // pass can be recorded in front of it
    clearColor_[0] = r; clearColor_[1] = g; clearColor_[2] = b;
    mainPass_ = false;
    shadowPass_ = false;
    shadowReady_ = false;
    frameActive_ = true;
  }

  // begins the frame's main render pass once (the clear and the viewport)
  void MainPass() {
    if (!frameActive_ || mainPass_ || monitorPass_) return;  // the camera feed draws into its own pass
    if (shadowPass_) EndShadowPass();
    VkClearValue clears[2];
    clears[0].color = {{clearColor_[0], clearColor_[1], clearColor_[2], 1.f}};
    clears[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = renderPass_;
    rpb.framebuffer = framebuffers_[imageIndex_];
    rpb.renderArea.extent = extent_;
    rpb.clearValueCount = 2;
    rpb.pClearValues = clears;
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    SetMainViewport();
    mainPass_ = true;
  }

  void SetMainViewport() {
    // a negative viewport height turns Vulkan's y axis to the OpenGL orientation
    VkViewport vp{};
    vp.x = 0.f;
    vp.y = (float)extent_.height;
    vp.width = (float)extent_.width;
    vp.height = -(float)extent_.height;
    vp.minDepth = 0.f;
    vp.maxDepth = 1.f;
    VkRect2D sc{{0, 0}, extent_};
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &sc);
  }

  // ---- HDR tone map scale and bloom ----------------------------------------
  void SetToneMapScale(float scale) override { tone_ = scale > 0.f ? scale : 1.f; }
  void SetWorldFog(const float color[3], float start, float end, float density,
                   const float eye[3]) override {
    litFog_[0] = start; litFog_[1] = end; litFog_[2] = density; litFog_[3] = 1.f;
    litFogColor_[0] = color[0]; litFogColor_[1] = color[1]; litFogColor_[2] = color[2];
    litEye_[0] = eye[0]; litEye_[1] = eye[1]; litEye_[2] = eye[2];
  }

  void SetLitBlend(int mode, float alpha, float alphaRef) override {
    litBlend_ = mode;
    litAlpha_ = alpha;
    litRef_ = alphaRef;
  }

  // (outside a frame) the quarter-size targets of the post process
  // (_rt_SmallFB0/1), their framebuffers and the meter's host buffer
  void EnsurePostImages() {
    if (!postRp_) return;
    const int w = std::max(1, (int)extent_.width / 4), h = std::max(1, (int)extent_.height / 4);
    if (smallW_ == w && smallH_ == h && small_[0].img && small_[1].img) return;
    vkDeviceWaitIdle(device_);
    for (int i = 0; i < 2; i++) {
      if (smallFb_[i]) vkDestroyFramebuffer(device_, smallFb_[i], nullptr);
      smallFb_[i] = VK_NULL_HANDLE;
      FreeImage(small_[i]);
    }
    FreeBuffer(lumaRead_);
    smallW_ = smallH_ = 0;
    for (int i = 0; i < 2; i++) {
      small_[i] = MakeImage(w, h, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
      if (!small_[i].img) return;
      VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
      fi.renderPass = postRp_;
      fi.attachmentCount = 1;
      fi.pAttachments = &small_[i].view;
      fi.width = (uint32_t)w;
      fi.height = (uint32_t)h;
      fi.layers = 1;
      if (vkCreateFramebuffer(device_, &fi, nullptr, &smallFb_[i]) != VK_SUCCESS) return;
    }
    lumaRead_ = MakeBuffer((VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    smallW_ = w;
    smallH_ = h;
    lumaPending_ = lumaReady_ = false;
    ResetDescriptorSets();
  }

  void EnsureRefractImage() {
    const int w = (int)extent_.width, h = (int)extent_.height;
    if (refract_.img && refractW_ == w && refractH_ == h) return;
    vkDeviceWaitIdle(device_);
    if (refractTex_) textures_.erase(refractTex_);
    FreeImage(refract_);
    refract_ = MakeImage(w, h, 1);
    if (!refract_.img) return;
    if (!refractTex_) refractTex_ = nextTex_++;
    textures_[refractTex_] = refract_;
    refractW_ = w;
    refractH_ = h;
    refractLayoutReady_ = false;
    ResetDescriptorSets();
  }

  void EnsureTaaImages() {
    const int w = (int)extent_.width, h = (int)extent_.height;
    if (taaHistory_[0].img && taaW_ == w && taaH_ == h) return;
    vkDeviceWaitIdle(device_);
    for (int i = 0; i < 2; i++) {
      if (taaFb_[i]) vkDestroyFramebuffer(device_, taaFb_[i], nullptr);
      taaFb_[i] = VK_NULL_HANDLE;
      FreeImage(taaHistory_[i]);
    }
    for (int i = 0; i < 2; i++) {
      taaHistory_[i] = MakeImage(w, h, 1,
                                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
      if (!taaHistory_[i].img) return;
      VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
      fi.renderPass = taaRp_;
      fi.attachmentCount = 1;
      fi.pAttachments = &taaHistory_[i].view;
      fi.width = (uint32_t)w;
      fi.height = (uint32_t)h;
      fi.layers = 1;
      if (vkCreateFramebuffer(device_, &fi, nullptr, &taaFb_[i]) != VK_SUCCESS) return;
    }
    taaW_ = w;
    taaH_ = h;
    taaIndex_ = 0;
    taaValid_ = false;
    ResetDescriptorSets();
  }

  void UpdateTaaSet() {
    VkDescriptorImageInfo info[3] = {
        {samplerClamp_, refract_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {samplerClamp_, depthView_, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        {samplerClamp_, taaHistory_[taaIndex_].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet wr[3]{};
    for (int i = 0; i < 3; i++) {
      wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      wr[i].dstSet = taaSet_;
      wr[i].dstBinding = (uint32_t)i;
      wr[i].descriptorCount = 1;
      wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      wr[i].pImageInfo = &info[i];
    }
    vkUpdateDescriptorSets(device_, 3, wr, 0, nullptr);
  }

  void DoTaa(const TaaParams& p) {
    if (!taaRp_ || !taaPipe_ || !taaPipeLayout_ || !refract_.img || !depthView_ || !frameActive_) return;
    EnsureTaaImages();
    if (!taaHistory_[0].img || taaW_ != (int)extent_.width || taaH_ != (int)extent_.height) return;
    const int write = taaIndex_ ^ 1;
    Barrier(cmd_, depthImg_, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    Barrier(cmd_, taaHistory_[taaIndex_].img,
            taaValid_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_ACCESS_SHADER_READ_BIT);
    UpdateTaaSet();
    VkClearValue clear{};
    clear.color = {{0.f, 0.f, 0.f, 1.f}};
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = taaRp_;
    rpb.framebuffer = taaFb_[write];
    rpb.renderArea.extent = extent_;
    rpb.clearValueCount = 1;
    rpb.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0.f, 0.f, (float)extent_.width, (float)extent_.height, 0.f, 1.f};
    VkRect2D sc{{0, 0}, extent_};
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &sc);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, taaPipe_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, taaPipeLayout_, 0, 1, &taaSet_, 0, nullptr);
    PushTaa pc{};
    std::memcpy(pc.inv, p.invViewProj.m, sizeof pc.inv);
    std::memcpy(pc.prev, p.prevViewProj.m, sizeof pc.prev);
    pc.params[0] = p.blend;
    pc.params[1] = p.clampScale;
    pc.params[2] = (p.reset || !taaValid_) ? 1.f : 0.f;
    pc.jitter[0] = p.jitter[0];
    pc.jitter[1] = p.jitter[1];
    pc.jitter[2] = p.prevJitter[0];
    pc.jitter[3] = p.prevJitter[1];
    pc.texel[0] = 1.f / (float)taaW_;
    pc.texel[1] = 1.f / (float)taaH_;
    vkCmdPushConstants(cmd_, taaPipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof pc, &pc);
    vkCmdDraw(cmd_, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd_);
    // the resolved history image goes to the swapchain; the post/bloom then
    // samples the history image instead of the pre-TAA frame copy
    Barrier(cmd_, taaHistory_[write].img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    Barrier(cmd_, images_[imageIndex_], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit b{};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.dstSubresource = b.srcSubresource;
    b.srcOffsets[1] = {(int)extent_.width, (int)extent_.height, 1};
    b.dstOffsets[1] = b.srcOffsets[1];
    vkCmdBlitImage(cmd_, taaHistory_[write].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   images_[imageIndex_], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_NEAREST);
    Barrier(cmd_, taaHistory_[write].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    Barrier(cmd_, images_[imageIndex_], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    taaIndex_ = write;
    taaValid_ = true;
  }

  uint32_t GrabFrameTexture() override {
    if (!frameActive_ || !loadPass_ || shadowPass_ || monitorPass_) return 0;
    MainPass();
    if (!refract_.img || refractW_ != (int)extent_.width || refractH_ != (int)extent_.height) {
      refractWanted_ = true;  // made at the next BeginFrame (no pool reset mid-frame)
      return 0;
    }
    vkCmdEndRenderPass(cmd_);
    CopyFrameToRefract();
    // the continuation keeps the depth: the water is depth-tested against the
    // world drawn so far, so the load pass must load the depth too
    VkClearValue clears[2];
    clears[0].color = {{0.f, 0.f, 0.f, 1.f}};
    clears[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = loadDepthPass_ ? loadDepthPass_ : loadPass_;
    rpb.framebuffer = framebuffers_[imageIndex_];
    rpb.renderArea.extent = extent_;
    rpb.clearValueCount = 2;
    rpb.pClearValues = clears;
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    SetMainViewport();
    return refractTex_;
  }

  // the frame so far into refract_ (_rt_FullFrameFB); the main pass ended
  // before, the swapchain image is left in COLOR_ATTACHMENT_OPTIMAL
  void CopyFrameToRefract() {
    const VkImage sc = images_[imageIndex_];
    Barrier(cmd_, sc, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    Barrier(cmd_, refract_.img,
            refractLayoutReady_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit b{};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.dstSubresource = b.srcSubresource;
    b.srcOffsets[1] = {(int)extent_.width, (int)extent_.height, 1};
    b.dstOffsets[1] = {refractW_, refractH_, 1};
    vkCmdBlitImage(cmd_, sc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, refract_.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &b, VK_FILTER_NEAREST);
    Barrier(cmd_, refract_.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    refractLayoutReady_ = true;
    Barrier(cmd_, sc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  }

  // one quarter-size pass: target i, the source view, one full-screen triangle
  void PostPass(int target, VkPipeline pipe, VkImageView src, const PushPost& pc) {
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = postRp_;
    rpb.framebuffer = smallFb_[target];
    rpb.renderArea.extent = {(uint32_t)smallW_, (uint32_t)smallH_};
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0.f, 0.f, (float)smallW_, (float)smallH_, 0.f, 1.f};
    VkRect2D sc{{0, 0}, {(uint32_t)smallW_, (uint32_t)smallH_}};
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &sc);
    VkDescriptorSet set = SetFor(src, ViewOf(whiteLm_), {}, true);
    if (set) {
      vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
      vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &set, 0, nullptr);
      vkCmdPushConstants(cmd_, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                         sizeof pc, &pc);
      vkCmdDraw(cmd_, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd_);
  }

  bool PostProcess(const PostParams& p) override {
    if (!frameActive_ || !loadPass_ || shadowPass_ || monitorPass_) return false;
    const bool taa = p.taa.enabled && taaPipe_ && taaRp_;
    if (!taa && !p.bloom && !p.meter) return false;
    if ((p.bloom || p.meter) && (!postRp_ || !postDown_ || !postBlur_ || !postAdd_)) return false;
    MainPass();
    const int sw = std::max(1, (int)extent_.width / 4), sh = std::max(1, (int)extent_.height / 4);
    bool ready = true;
    if (!refract_.img || refractW_ != (int)extent_.width || refractH_ != (int)extent_.height) {
      refractWanted_ = true;  // made at the next BeginFrame (no pool reset mid-frame)
      ready = false;
    }
    if ((p.bloom || p.meter) &&
        (!small_[0].img || !small_[1].img || smallW_ != sw || smallH_ != sh)) {
      postWanted_ = true;
      ready = false;
    }
    if (!ready) return false;
    vkCmdEndRenderPass(cmd_);
    CopyFrameToRefract();
    if (taa) DoTaa(p.taa);
    const VkImageView postSrc = taa ? taaHistory_[taaIndex_].view : refract_.view;
    // the downsample: four taps one full-size texel around the centre of each
    // 4 x 4 block (each bilinear tap averages 2 x 2), the bloom shape
    const float tx = 1.f / (float)extent_.width, ty = 1.f / (float)extent_.height;
    PushPost down{{-tx, -ty, tx, -ty}, {-tx, ty, tx, ty},
                  {p.bloomTint[0], p.bloomTint[1], p.bloomTint[2], p.bloomTint[3]}};
    if (p.bloom || p.meter) PostPass(0, postDown_, postSrc, down);
    if (p.meter && lumaRead_.buf) {  // the meter: _rt_SmallFB0 to the host, read after the fence
      Barrier(cmd_, small_[0].img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      VkBufferImageCopy cpy{};
      cpy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      cpy.imageExtent = {(uint32_t)sw, (uint32_t)sh, 1};
      vkCmdCopyImageToBuffer(cmd_, small_[0].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, lumaRead_.buf, 1, &cpy);
      Barrier(cmd_, small_[0].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
              VK_ACCESS_SHADER_READ_BIT);
      lumaPending_ = true;
    }
    if (p.bloom) {
      // BlurFilterX into _rt_SmallFB1, BlurFilterY back into _rt_SmallFB0 times
      // the bloom amount. Source steps the Y pass by 1 / width too (BlurFilterY
      // reads GetActualWidth for dY): kept, the vertical blur is the narrower one
      const float stepX = 1.f / (float)sw;
      PushPost bx{{stepX, 0.f, 0.f, 0.f}, {1.f, 1.f, 1.f, 1.f}, {0.f, 0.f, 0.f, 0.f}};
      PostPass(1, postBlur_, small_[0].view, bx);
      PushPost by{{0.f, stepX, 0.f, 0.f}, {p.bloomAmount, p.bloomAmount, p.bloomAmount, 1.f}, {0.f, 0.f, 0.f, 0.f}};
      PostPass(0, postBlur_, small_[1].view, by);
    }
    // the frame goes on in the same image (the continuation pass loads it)
    VkClearValue clears[2];
    clears[0].color = {{0.f, 0.f, 0.f, 1.f}};
    clears[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = loadPass_;
    rpb.framebuffer = framebuffers_[imageIndex_];
    rpb.renderArea.extent = extent_;
    rpb.clearValueCount = 2;
    rpb.pClearValues = clears;
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    if (p.bloom) {
      // Engine_Post: the bloom added over the frame; an unflipped viewport keeps
      // the quarter target's rows (row 0 = the top) in place
      VkViewport vp{0.f, 0.f, (float)extent_.width, (float)extent_.height, 0.f, 1.f};
      VkRect2D sc{{0, 0}, extent_};
      vkCmdSetViewport(cmd_, 0, 1, &vp);
      vkCmdSetScissor(cmd_, 0, 1, &sc);
      VkDescriptorSet set = SetFor(small_[0].view, ViewOf(whiteLm_), {}, true);
      if (set) {
        PushPost none{};
        vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, postAdd_);
        vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd_, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof none, &none);
        vkCmdDraw(cmd_, 3, 1, 0, 0);
      }
    }
    SetMainViewport();
    return true;
  }

  bool ReadLumaMeter(std::vector<uint8_t>& lum, int& w, int& h) override {
    if (!lumaReady_) return false;
    lum = lumaCpu_;
    w = lumaW_;
    h = lumaH_;
    return true;
  }

  // ---- GPU timestamps (EnableGpuTiming / GpuMarker / GpuTimings) ------------
  void EnableGpuTiming(bool on) override {
    if (on && !gpuPool_ && device_ && timestampPeriod_ > 0.f) {
      VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
      qi.queryCount = kGpuMarks;
      if (vkCreateQueryPool(device_, &qi, nullptr, &gpuPool_) != VK_SUCCESS) gpuPool_ = VK_NULL_HANDLE;
    }
    gpuOn_ = on && gpuPool_;
  }
  void GpuMarker(const char* name) override {
    if (!gpuOn_ || !frameActive_ || gpuCount_ >= kGpuMarks || gpuCount_ == 0) return;
    vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpuPool_, gpuCount_);
    gpuNames_[gpuCount_++] = name;
  }
  // after the fence: the last frame's timestamps into the per-phase sums (the
  // time from a marker to the next is booked to the earlier one's name)
  void ReadGpuTimestamps() {
    if (!gpuPool_ || gpuSubmitted_ < 2) return;
    uint64_t ts[kGpuMarks];
    if (vkGetQueryPoolResults(device_, gpuPool_, 0, gpuSubmitted_, sizeof ts, ts, sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
      return;
    for (uint32_t i = 0; i + 1 < gpuSubmitted_; i++) {
      const double ms = (double)(ts[i + 1] - ts[i]) * timestampPeriod_ * 1e-6;
      const std::string n = gpuSubmittedNames_[i];
      gpuSums_[n] += ms;
    }
    gpuFrames_++;
    gpuSubmitted_ = 0;
  }
  bool GpuTimings(std::string& out) override {
    if (gpuFrames_ == 0) return false;
    std::vector<std::pair<double, std::string>> rows;
    double total = 0.0;
    for (auto& kv : gpuSums_) {
      rows.push_back({kv.second / gpuFrames_, kv.first});
      total += kv.second;
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    char buf[160];
    std::snprintf(buf, sizeof buf, "gpu %.2f ms:", total / gpuFrames_);
    out = buf;
    for (const auto& r : rows) {
      std::snprintf(buf, sizeof buf, " %s %.2f", r.second.c_str(), r.first);
      out += buf;
    }
    gpuSums_.clear();
    gpuFrames_ = 0;
    return true;
  }

  uint32_t CreateTextureHalf(int w, int h, const uint16_t* rgba) override {
    if (!device_ || w <= 0 || h <= 0 || !rgba) return 0;
    Image image = MakeImage(w, h, 1, 0, VK_FORMAT_R16G16B16A16_SFLOAT);
    if (!image.img) return 0;
    const VkDeviceSize bytes = (VkDeviceSize)w * h * 8;
    Buffer staging = MakeBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    if (!staging.buf) {
      FreeImage(image);
      return 0;
    }
    std::memcpy(staging.mapped, rgba, (size_t)bytes);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    VkCommandBuffer cb = OneTimeBegin();
    Barrier(cb, image.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(cb, staging.buf, image.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Barrier(cb, image.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    OneTimeEnd(cb);
    FreeBuffer(staging);
    const uint32_t hnd = nextTex_++;
    textures_[hnd] = image;
    return hnd;
  }

  // the shadow depth target (created for the asked size)
  bool EnsureShadowTarget(int size) {
    if (shadow_.img && shadowSize_ == size) return true;
    vkDeviceWaitIdle(device_);
    if (shadowFb_) vkDestroyFramebuffer(device_, shadowFb_, nullptr);
    shadowFb_ = VK_NULL_HANDLE;
    FreeImage(shadow_);
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = kDepthFormat;
    ii.extent = {(uint32_t)size, (uint32_t)size, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ii, nullptr, &shadow_.img) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, shadow_.img, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(device_, &ai, nullptr, &shadow_.mem) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, shadow_.img, shadow_.mem, 0);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = shadow_.img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = kDepthFormat;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCreateImageView(device_, &vi, nullptr, &shadow_.view);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = shadowRp_;
    fi.attachmentCount = 1;
    fi.pAttachments = &shadow_.view;
    fi.width = fi.height = (uint32_t)size;
    fi.layers = 1;
    vkCreateFramebuffer(device_, &fi, nullptr, &shadowFb_);
    shadowSize_ = size;
    shadowReady_ = false;
    ResetDescriptorSets();  // the sets carry the shadow view
    return shadowFb_ != VK_NULL_HANDLE;
  }

  bool BeginShadowPass(int size, const Mat4& lightViewProj) override {
    if (!frameActive_ || mainPass_ || !shadowRp_ || !shadowPipe_ || size < 64) return false;
    if (!EnsureShadowTarget(size)) return false;
    VkClearValue clear{};
    clear.depthStencil = {1.f, 0};
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = shadowRp_;
    rpb.framebuffer = shadowFb_;
    rpb.renderArea.extent = {(uint32_t)size, (uint32_t)size};
    rpb.clearValueCount = 1;
    rpb.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0.f, (float)size, (float)size, -(float)size, 0.f, 1.f};
    VkRect2D sc{{0, 0}, {(uint32_t)size, (uint32_t)size}};
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &sc);
    shadowVP_ = lightViewProj;
    shadowPass_ = true;
    return true;
  }

  void EndShadowPass() override {
    if (!shadowPass_) return;
    vkCmdEndRenderPass(cmd_);
    shadowPass_ = false;
    shadowReady_ = true;
    if (flash_.flashPos[3] > 0.5f) flash_.flashPos[3] = 2.f;  // the lit draws compare now
  }

  // ---- the render target camera's feed (_rt_camera, point_camera + func_monitor)
  // An offscreen colour target (the camera's `resolution` square) with its own
  // depth image; the pass is compatible with the main one (same attachments'
  // formats), so every world/lit pipeline draws into it as is. The colour
  // handle stays in textures_ forever (Source's CRenderTargetManager).
  bool EnsureMonitorTarget(int w, int h) {
    if (monitorColor_.img && monitorW_ == w && monitorH_ == h) return true;
    vkDeviceWaitIdle(device_);
    if (monitorFb_) vkDestroyFramebuffer(device_, monitorFb_, nullptr);
    monitorFb_ = VK_NULL_HANDLE;
    if (monitorTex_) textures_.erase(monitorTex_);
    FreeImage(monitorColor_);
    FreeImage(monitorDepth_);
    monitorColor_ = MakeImage(w, h, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, colorFormat_);
    if (!monitorColor_.img) return false;
    VkImageCreateInfo di{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    di.imageType = VK_IMAGE_TYPE_2D;
    di.format = kDepthFormat;
    di.extent = {(uint32_t)w, (uint32_t)h, 1};
    di.mipLevels = 1;
    di.arrayLayers = 1;
    di.samples = VK_SAMPLE_COUNT_1_BIT;
    di.tiling = VK_IMAGE_TILING_OPTIMAL;
    di.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    di.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &di, nullptr, &monitorDepth_.img) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, monitorDepth_.img, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(device_, &ai, nullptr, &monitorDepth_.mem) != VK_SUCCESS)
      return false;
    vkBindImageMemory(device_, monitorDepth_.img, monitorDepth_.mem, 0);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = monitorDepth_.img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = kDepthFormat;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCreateImageView(device_, &vi, nullptr, &monitorDepth_.view);
    if (!monitorRp_) {
      VkAttachmentDescription att[2]{};
      att[0].format = colorFormat_;
      att[0].samples = VK_SAMPLE_COUNT_1_BIT;
      att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      att[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;  // sampled by the monitors
      att[1].format = kDepthFormat;
      att[1].samples = VK_SAMPLE_COUNT_1_BIT;
      att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      att[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
      VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
      VkSubpassDescription sub{};
      sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
      sub.colorAttachmentCount = 1;
      sub.pColorAttachments = &colorRef;
      sub.pDepthStencilAttachment = &depthRef;
      VkSubpassDependency dep{};
      dep.srcSubpass = VK_SUBPASS_EXTERNAL;
      dep.dstSubpass = 0;
      dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
      dep.dstStageMask = dep.srcStageMask;
      dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
      rpi.attachmentCount = 2;
      rpi.pAttachments = att;
      rpi.subpassCount = 1;
      rpi.pSubpasses = &sub;
      rpi.dependencyCount = 1;
      rpi.pDependencies = &dep;
      if (vkCreateRenderPass(device_, &rpi, nullptr, &monitorRp_) != VK_SUCCESS) return false;
    }
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = monitorRp_;
    fi.attachmentCount = 2;
    VkImageView atts[2] = {monitorColor_.view, monitorDepth_.view};
    fi.pAttachments = atts;
    fi.width = (uint32_t)w;
    fi.height = (uint32_t)h;
    fi.layers = 1;
    if (vkCreateFramebuffer(device_, &fi, nullptr, &monitorFb_) != VK_SUCCESS) return false;
    if (!monitorTex_) monitorTex_ = nextTex_++;
    textures_[monitorTex_] = monitorColor_;
    monitorW_ = w;
    monitorH_ = h;
    return true;
  }

  bool BeginCameraRender(int w, int h) override {
    if (!frameActive_ || mainPass_ || shadowPass_ || monitorPass_) return false;
    if (w < 8 || h < 8) return false;
    if (!EnsureMonitorTarget(w, h)) return false;
    VkClearValue clears[2];
    clears[0].color = {{clearColor_[0], clearColor_[1], clearColor_[2], 1.f}};
    clears[1].depthStencil = {1.f, 0};
    VkRenderPassBeginInfo rpb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpb.renderPass = monitorRp_;
    rpb.framebuffer = monitorFb_;
    rpb.renderArea.extent = {(uint32_t)w, (uint32_t)h};
    rpb.clearValueCount = 2;
    rpb.pClearValues = clears;
    vkCmdBeginRenderPass(cmd_, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    // the same y-flipped viewport as the main pass keeps every draw's
    // coordinates upside down (OpenGL orientation) as it is there
    VkViewport vp{};
    vp.y = (float)h;
    vp.width = (float)w;
    vp.height = -(float)h;
    VkRect2D sc{{0, 0}, {(uint32_t)w, (uint32_t)h}};
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &sc);
    monitorPass_ = true;
    return true;
  }

  uint32_t EndCameraRender() override {
    if (!monitorPass_) return 0;
    vkCmdEndRenderPass(cmd_);
    monitorPass_ = false;
    return monitorTex_;
  }

  void EndFrame() override {
    if (!frameActive_) {
      std::printf("[vk] frame %d: EndFrame skips (frameActive=%d, refusals=%llu)\n",
                  g_diagFrame, (int)frameActive_, (unsigned long long)g_diagNoFrame);
      g_diagFrame++;
      g_diagNoFrame = 0;
      return;
    }
    MainPass();  // a frame without draws still clears and presents
    GpuMarker("end");
    frameActive_ = false;
    vkCmdEndRenderPass(cmd_);
    // screenshot request: the presented image copied into the capture buffer
    // (recorded here, in the frame's own command buffer, no second acquire)
    if (captureBuf_.buf) {
      VkImageMemoryBarrier bar[2]{};
      const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      bar[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      bar[0].srcQueueFamilyIndex = bar[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      bar[0].image = images_[imageIndex_];
      bar[0].subresourceRange = range;
      bar[0].oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;  // the render pass's final layout
      bar[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      bar[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      bar[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                           &bar[0]);
      VkBufferImageCopy cpy{};
      cpy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      cpy.imageExtent = {extent_.width, extent_.height, 1};
      vkCmdCopyImageToBuffer(cmd_, images_[imageIndex_],
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, captureBuf_.buf, 1, &cpy);
      bar[1] = bar[0];
      bar[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      bar[1].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
      bar[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      bar[1].dstAccessMask = 0;
      vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &bar[1]);
    }
    vkEndCommandBuffer(cmd_);
    VkCommandBuffer cbs[2] = {cmd_, cmd_};
    uint32_t ncb = 1;
    if (uploadOpen_) {  // the texture updates of this frame run first
      vkEndCommandBuffer(uploadCmd_);
      uploadOpen_ = false;
      cbs[0] = uploadCmd_;
      ncb = 2;
    }
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &imageAvailable_;
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = ncb;
    si.pCommandBuffers = cbs;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &renderFinished_[imageIndex_];
    const VkResult sr = vkQueueSubmit(queue_, 1, &si, inFlight_);
    gpuSubmitted_ = gpuCount_;
    for (uint32_t i = 0; i < gpuCount_; i++) gpuSubmittedNames_[i] = gpuNames_[i];
    // a failed submit is always reported; the per-frame counters only with XS_VKDIAG
    static const bool diag = std::getenv("XS_VKDIAG") != nullptr;
    if (sr != VK_SUCCESS || (diag && g_diagFrame < 8))
      std::printf("[vk] frame %d: submit=%d draws=%llu dyn=%llu nullSet=%llu emptyMesh=%llu "
                  "noBuf=%llu missMesh=%llu noFrame=%llu\n",
                  g_diagFrame, (int)sr, (unsigned long long)g_diagDraws,
                  (unsigned long long)g_diagDynDraws, (unsigned long long)g_diagNullSets,
                  (unsigned long long)g_diagEmptyMesh, (unsigned long long)g_diagNoBuffer,
                  (unsigned long long)g_diagMissMesh, (unsigned long long)g_diagNoFrame);
    g_diagDraws = g_diagDynDraws = g_diagNullSets = 0;
    g_diagEmptyMesh = g_diagNoBuffer = g_diagMissMesh = g_diagNoFrame = 0;
    g_diagFrame++;

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &renderFinished_[imageIndex_];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &imageIndex_;
    const VkResult pr = vkQueuePresentKHR(queue_, &pi);
    if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR)
      std::printf("[vk] frame %d: present=%d\n", g_diagFrame, (int)pr);
    if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) needRecreate_ = true;
  }

  uint32_t CreateTexture(const ImageRgba& img) override {
    if (img.w <= 0 || img.h <= 0 || img.pixels.size() < (size_t)img.w * img.h * 4) return 0;
    // the levels: the image itself, then its mip chain for world materials.
    // Build 0023: a chain built by the engine's workers (img.mipChain) is used
    // as is, so the main thread only copies and submits it
    std::vector<ImageRgba> chain;
    const std::vector<ImageRgba>* below = &img.mipChain;
    if (below->empty()) {
      if (img.mipmaps) BuildMipChain(img, chain);
      below = &chain;
    }
    std::vector<const ImageRgba*> levels = {&img};
    for (const ImageRgba& m : *below) levels.push_back(&m);
    VkDeviceSize total = 0;
    for (const ImageRgba* l : levels) total += (VkDeviceSize)l->w * l->h * 4;
    Image image = MakeImage(img.w, img.h, (uint32_t)levels.size());
    if (!image.img) return 0;
    Buffer staging = MakeBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    if (!staging.buf) {
      FreeImage(image);
      return 0;
    }
    std::vector<VkBufferImageCopy> copies;
    VkDeviceSize off = 0;
    for (size_t i = 0; i < levels.size(); i++) {
      const size_t bytes = (size_t)levels[i]->w * levels[i]->h * 4;
      std::memcpy(staging.mapped + off, levels[i]->pixels.data(), bytes);
      VkBufferImageCopy copy{};
      copy.bufferOffset = off;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)i, 0, 1};
      copy.imageExtent = {(uint32_t)levels[i]->w, (uint32_t)levels[i]->h, 1};
      copies.push_back(copy);
      off += bytes;
    }
    VkCommandBuffer cb = OneTimeBegin();
    Barrier(cb, image.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, image.mips);
    vkCmdCopyBufferToImage(cb, staging.buf, image.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           (uint32_t)copies.size(), copies.data());
    Barrier(cb, image.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT, image.mips);
    OneTimeEnd(cb);
    FreeBuffer(staging);
    const uint32_t h = nextTex_++;
    textures_[h] = image;
    if (image.mips > 1) mipViews_.insert(image.view);
    return h;
  }

  // the copy goes into the frame's upload command buffer, submitted ahead of the
  // frame's own: its barrier waits for the earlier frame's reads (submission
  // order), and this frame's draws see the new texels
  bool UpdateTexture(uint32_t handle, const ImageRgba& img) override {
    auto it = textures_.find(handle);
    if (it == textures_.end() || !frameActive_) return false;
    const Image& im = it->second;
    if (im.mips != 1 || im.format != VK_FORMAT_R8G8B8A8_UNORM || im.w != img.w || im.h != img.h ||
        img.pixels.size() < (size_t)img.w * img.h * 4)
      return false;
    const VkDeviceSize bytes = (VkDeviceSize)img.w * img.h * 4;
    const VkDeviceSize at = Align((uint32_t)uploadUsed_, 16);
    if (!upload_.buf || at + bytes > upload_.size) {
      if (upload_.buf) retiredBufs_.push_back(upload_);  // the copies recorded this frame still read it
      upload_ = MakeBuffer(std::max<VkDeviceSize>(bytes * 2, std::max<VkDeviceSize>(upload_.size * 2, 1u << 20)),
                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      uploadUsed_ = 0;
      if (!upload_.buf) return false;
      return UpdateTexture(handle, img);
    }
    std::memcpy(upload_.mapped + at, img.pixels.data(), (size_t)bytes);
    uploadUsed_ = at + bytes;
    if (!uploadOpen_) {
      vkResetCommandBuffer(uploadCmd_, 0);
      VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      vkBeginCommandBuffer(uploadCmd_, &bi);
      uploadOpen_ = true;
    }
    Barrier(uploadCmd_, im.img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = at;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {(uint32_t)img.w, (uint32_t)img.h, 1};
    vkCmdCopyBufferToImage(uploadCmd_, upload_.buf, im.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Barrier(uploadCmd_, im.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    return true;
  }

  void DestroyTexture(uint32_t handle) override {
    auto it = textures_.find(handle);
    if (it == textures_.end()) return;
    mipViews_.erase(it->second.view);
    if (frameActive_) {
      // the frame being recorded may already use this texture (a glyph atlas
      // re-uploaded mid-frame): resetting the descriptor pool now invalidates
      // the command buffer (VK_ERROR_DEVICE_LOST on submit). Free it after the
      // frame instead; the old sets stay valid until then.
      deferredFree_.push_back(it->second);
      textures_.erase(it);
      return;
    }
    vkDeviceWaitIdle(device_);
    FreeImage(it->second);
    textures_.erase(it);
    // descriptor sets may name the freed view: drop them all (rebuilt on demand)
    ResetDescriptorSets();
  }

  uint32_t CreateMesh(const void* vdata, size_t vbytes, const void* idata, size_t icount) override {
    // static geometry lives in device-local memory (video memory), filled once
    // through a staging buffer: read from host memory over the bus, the world
    // pass took about three times the GPU time of the OpenGL path (whose
    // driver keeps GL_STATIC_DRAW buffers in video memory)
    Mesh m;
    m.vbo = MakeDeviceBuffer(std::max<size_t>(vbytes, 4), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vdata, vbytes);
    m.ibo = MakeDeviceBuffer(std::max<size_t>(icount * 4, 4), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, idata, icount * 4);
    if (!m.vbo.buf || !m.ibo.buf) {
      FreeBuffer(m.vbo);
      FreeBuffer(m.ibo);
      return 0;
    }
    m.indexCount = (uint32_t)icount;
    const uint32_t h = nextMesh_++;
    meshes_[h] = m;
    return h;
  }

  void DestroyMesh(uint32_t handle) override {
    auto it = meshes_.find(handle);
    if (it == meshes_.end()) return;
    vkDeviceWaitIdle(device_);
    FreeBuffer(it->second.vbo);
    FreeBuffer(it->second.ibo);
    FreeBuffer(it->second.own);
    meshes_.erase(it);
  }

  void DrawMesh(uint32_t mesh, uint32_t texture, const Mat4& vp, float r, float g, float b,
                bool blend) override {
    if (!frameActive_) return;
    MainPass();
    const Mesh* m = FindMesh(mesh);
    if (!m) return;
    VkDescriptorSet set = SetFor(ViewOf(texture ? texture : defaultTex_), ViewOf(whiteLm_));
    PushPlain pc{};
    std::memcpy(pc.viewProj, vp.m, sizeof pc.viewProj);
    pc.tint[0] = r * tone_;
    pc.tint[1] = g * tone_;
    pc.tint[2] = b * tone_;
    pc.tint[3] = blend ? 1.f : 0.f;
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, blend ? plainBlend_ : plainOpaque_);
    Draw(*m, set, &pc, sizeof pc);
  }

  uint32_t CreateDynamicMesh(size_t maxVBytes, size_t maxICount) override {
    (void)maxVBytes;
    (void)maxICount;
    Mesh m;
    m.dynamic = true;
    const uint32_t h = nextMesh_++;
    meshes_[h] = m;
    return h;
  }

  uint32_t CreateLitMesh(const void* vdata, size_t vbytes, const void* idata,
                         size_t icount) override {
    return CreateMesh(vdata, vbytes, idata, icount);  // the layout is the caller's
  }

  void SetCullBackFaces(bool on) override { cull_ = on; }
  void SetFlashlight(bool on, const float pos[3], const float dir[3], float fovDeg, float farZ,
                     float linearAtten) override {
    flash_ = PushLit{};
    if (!on) return;
    const float half = fovDeg * 0.5f * 3.14159265f / 180.f;
    flash_.flashPos[0] = pos[0]; flash_.flashPos[1] = pos[1]; flash_.flashPos[2] = pos[2];
    flash_.flashPos[3] = shadowReady_ ? 2.f : 1.f;  // 2: the shadow map of this frame is valid
    flash_.flashDir[0] = dir[0]; flash_.flashDir[1] = dir[1]; flash_.flashDir[2] = dir[2];
    flash_.flashDir[3] = farZ;
    flash_.flashCone[0] = 0.35f;  // r_flashlightshadowatten
    flash_.flashCone[1] = cookieTex_ ? 1.f : 0.f;
    flash_.flashCone[2] = linearAtten;
    flash_.flashCone[3] = std::tan(half);
  }
  void SetFlashlightTexture(uint32_t texture) override {
    if (texture == cookieTex_) return;
    cookieTex_ = texture;
    if (!frameActive_) ResetDescriptorSets();  // the sets carry the cookie view
    else cookieDirty_ = true;
  }

  void DrawLitMesh(uint32_t mesh, uint32_t texture, uint32_t lightmap, const Mat4& vp) override {
    if (!frameActive_) {
      g_diagNoFrame++;
      return;
    }
    const Mesh* m = FindMesh(mesh);
    if (!m) return;
    VkDescriptorSet set = SetFor(ViewOf(texture ? texture : defaultTex_),
                                 ViewOf(lightmap ? lightmap : whiteLm_));
    PushLit pc{};
    std::memcpy(pc.flashPos, flash_.flashPos, sizeof pc.flashPos * 3);
    if (shadowPass_) {  // the depth pass: the light's view, the depth-only pipeline
      std::memcpy(pc.viewProj, shadowVP_.m, sizeof pc.viewProj);
      vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipe_);
      Draw(*m, set, &pc, sizeof pc);
      return;
    }
    MainPass();
    std::memcpy(pc.viewProj, vp.m, sizeof pc.viewProj);
    pc.tone[0] = tone_;
    pc.tone[1] = (float)litBlend_;
    pc.tone[2] = litAlpha_;
    pc.tone[3] = litRef_;
    VkPipeline pipe = cull_ && litCullPipe_ ? litCullPipe_ : litPipe_;
    if (litBlend_ == 1 && litBlendPipe_) pipe = litBlendPipe_;
    if (litBlend_ == 2 && litAddPipe_) pipe = litAddPipe_;
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    Draw(*m, set, &pc, sizeof pc);
  }

  uint32_t CreateWorldMesh(const void* vdata, size_t vbytes, const void* idata, size_t icount) override {
    return CreateMesh(vdata, vbytes, idata, icount);
  }

  void DrawWorldMesh(uint32_t mesh, const WorldMaterial& mt, const Mat4& vp) override {
    // Source's fog is a render state, not a material property: a prop's
    // WorldMaterial has no fog of its own, so fall back to the frame's
    // env_fog_controller block (world draws carry the same values explicitly)
    WorldMaterial wm = mt;
    if (!wm.fogOn && !wm.water && litFog_[3] > 0.5f) {
      wm.fogOn = true;
      wm.fogStart = litFog_[0];
      wm.fogEnd = litFog_[1];
      wm.fogMaxDensity = litFog_[2];
      wm.fogColor[0] = litFogColor_[0]; wm.fogColor[1] = litFogColor_[1]; wm.fogColor[2] = litFogColor_[2];
    }
    // the pending index ranges belong to this draw only
    curRanges_ = ranges_;
    curRangeCount_ = rangeCount_;
    rangeCount_ = 0;
    if (!frameActive_) {
      g_diagNoFrame++;
      return;
    }
    const Mesh* m = FindMesh(mesh);
    if (!m) return;
    if (shadowPass_) {  // the flashlight's depth pass reads the position only
      DrawLitMeshRaw(*m, wm.base, wm.lightmap, vp, true);
      return;
    }
    MainPass();
    const bool full = worldVs_ && worldFs_;
    auto V = [&](uint32_t h) { return h ? ViewOf(h) : VK_NULL_HANDLE; };
    VkDescriptorSet set =
        full ? SetFor(ViewOf(wm.base ? wm.base : defaultTex_), ViewOf(wm.lightmap ? wm.lightmap : whiteLm_),
                      {V(wm.base2), V(wm.bump), V(wm.env), V(wm.mask), V(wm.bump2), V(wm.detail),
                       V(wm.selfIllumMask), V(wm.refraction), V(wm.overlay)})
             : SetFor(ViewOf(wm.base ? wm.base : defaultTex_), ViewOf(wm.lightmap ? wm.lightmap : whiteLm_));
    PushWorld pc{};
    std::memcpy(pc.lit.flashPos, flash_.flashPos, sizeof pc.lit.flashPos * 3);
    std::memcpy(pc.lit.viewProj, vp.m, sizeof pc.lit.viewProj);
    pc.lit.tone[0] = tone_;
    pc.lit.tone[1] = (float)litBlend_;
    pc.lit.tone[2] = litAlpha_;
    pc.lit.tone[3] = litRef_;
    pc.eye[0] = wm.eye[0]; pc.eye[1] = wm.eye[1]; pc.eye[2] = wm.eye[2];
    pc.eye[3] = wm.envSaturation + (wm.maskFromBumpAlpha ? 10.f : 0.f);
    const float* et = (!wm.hasEnv && wm.hasPhong) ? wm.phongTint : wm.envTint;
    pc.envTint[0] = et[0]; pc.envTint[1] = et[1]; pc.envTint[2] = et[2];
    pc.envTint[3] = wm.envContrast;
    pc.flags[0] = (wm.hasBase2 && wm.base2 ? 1.f : 0.f) + (wm.bump2 ? 2.f : 0.f);
    pc.detail[0] = wm.detailScale;
    pc.detail[1] = wm.detailFactor;
    pc.detail[2] = wm.detail ? (float)wm.detailMode : -1.f;
    pc.detail[3] = wm.selfIllum ? 1.f : 0.f;
    const float* ex = wm.water ? wm.fogColor : wm.selfIllumTint;
    pc.extra[0] = ex[0]; pc.extra[1] = ex[1]; pc.extra[2] = ex[2];
    pc.extra[3] = wm.water ? 1.f : 0.f;
    // water1 doubles as the scanline's ride (UnlitTwoTexture's $texture2, the
    // TextureScroll proxy's offset of this frame): the flag in .y turns it on
    if (wm.hasOverlay && !wm.water) {
      pc.water1[0] = wm.overlayOffset;
      pc.water1[1] = 1.f;
      pc.water1[2] = pc.water1[3] = 0.f;
    } else {
      for (int i = 0; i < 4; i++) pc.water1[i] = wm.scroll[i];
    }
    if (!wm.water && wm.hasPhong) {
      pc.water1[2] = wm.phongExponent;  // free scroll2 slot: phong gloss
      pc.water1[3] = wm.phongBoost * (wm.phongBaseAlphaMask ? -1.f : 1.f);
    }
    if (wm.water) {
      pc.water2[0] = wm.refractAmount;
      pc.water2[1] = wm.reflectAmount;
      pc.water2[2] = (float)(monitorPass_ ? monitorW_ : extent_.width);
      pc.water2[3] = (float)(monitorPass_ ? monitorH_ : extent_.height);
    } else {
      // the non-water draws carry the world fog's color/on-flag in water2
      // (the shader only reads it there on that path)
      pc.water2[0] = wm.fogColor[0];
      pc.water2[1] = wm.fogColor[1];
      pc.water2[2] = wm.fogColor[2];
      pc.water2[3] = wm.fogOn ? 1.f : 0.f;
      pc.fog[0] = wm.fogStart;
      pc.fog[1] = wm.fogEnd;
      pc.fog[2] = wm.fogMaxDensity;
    }
    pc.flags[1] = wm.hasBump && wm.bump ? 1.f : 0.f;
    pc.flags[2] = wm.bumpLightmaps ? 1.f : 0.f;
    pc.flags[3] = wm.hasEnv && wm.env ? 1.f : 0.f;
    VkPipeline pipe = cull_ && worldCullPipe_ ? worldCullPipe_ : worldPipe_;
    if (litBlend_ == 1 && worldBlendPipe_) pipe = worldBlendPipe_;
    if (litBlend_ == 2 && worldAddPipe_) pipe = worldAddPipe_;
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    drawRanges_ = true;
    Draw(*m, set, &pc, full ? sizeof pc : sizeof(PushLit));
    drawRanges_ = false;
  }

  void SetIndexRanges(const uint32_t* firstCount, size_t n) override {
    ranges_ = firstCount;
    rangeCount_ = firstCount ? n : 0;
  }

  // the flashlight depth pass of a world mesh: the shadow pipeline reads the
  // position at offset 0 with the lit stride, so world meshes skip it (the
  // world is drawn into the depth map by its lit groups only)
  void DrawLitMeshRaw(const Mesh& m, uint32_t base, uint32_t lightmap, const Mat4&, bool) {
    if (!shadowWorldPipe_) return;
    VkDescriptorSet set = SetFor(ViewOf(base ? base : defaultTex_), ViewOf(lightmap ? lightmap : whiteLm_));
    PushWorld pc{};
    std::memcpy(pc.lit.flashPos, flash_.flashPos, sizeof pc.lit.flashPos * 3);
    std::memcpy(pc.lit.viewProj, shadowVP_.m, sizeof pc.lit.viewProj);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowWorldPipe_);
    Draw(m, set, &pc, sizeof(PushLit));
  }

  void ClearDepth() override {
    if (!frameActive_) return;
    MainPass();
    VkClearAttachment att{};
    att.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    att.clearValue.depthStencil = {1.f, 0};
    VkClearRect rect{};
    rect.rect = {{0, 0}, monitorPass_ ? VkExtent2D{monitorW_, monitorH_} : extent_};
    rect.layerCount = 1;
    vkCmdClearAttachments(cmd_, 1, &att, 1, &rect);
  }

  void Draw2DMesh(uint32_t mesh, uint32_t texture, const Mat4& ortho, bool additive) override {
    if (!frameActive_) {
      g_diagNoFrame++;
      return;
    }
    MainPass();
    const Mesh* m = FindMesh(mesh);
    if (!m) {
      g_diagMissMesh++;
      return;
    }
    VkDescriptorSet set = SetFor(ViewOf(texture ? texture : defaultTex_), ViewOf(whiteLm_));
    PushPlain pc{};  // the 2D shader reads only the viewProj half
    std::memcpy(pc.viewProj, ortho.m, sizeof pc.viewProj);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      additive ? uiAdditive_ : uiTransparent_);
    Draw(*m, set, &pc, sizeof pc);
  }

  // screenshot: the presented image is copied into a host-visible buffer inside
  // every frame that has the capture buffer allocated (only when XS_SCREENSHOT
  // asks for a capture; CI/verification runs). CaptureFrame waits for the GPU
  // and reads the buffer: no second acquire of a swapchain image (the NVIDIA
  // path crashes there).
  bool CaptureFrame(std::vector<uint8_t>& rgb, int& outW, int& outH, int, int) override {
    if (!device_ || !captureBuf_.buf || extent_.width == 0) return false;
    vkDeviceWaitIdle(device_);
    const bool bgra = colorFormat_ == VK_FORMAT_B8G8R8A8_UNORM ||
                      colorFormat_ == VK_FORMAT_B8G8R8A8_SRGB;
    const int w = (int)extent_.width, h = (int)extent_.height;
    rgb.assign((size_t)w * h * 3, 0);
    Invalidate(captureBuf_);
    const uint8_t* src = captureBuf_.mapped;
    if (getenv("XS_VKDIAG")) {  // the staged frame's byte statistics
      const size_t n = (size_t)w * h * 4;
      const uint8_t* p = src;
      uint8_t mn = 255, mx = 0;
      uint64_t zeros = 0;
      for (const uint8_t* q = p; q < p + n; q++) {
        if (*q < mn) mn = *q;
        if (*q > mx) mx = *q;
      }
      // sample zero count at 1/64 stride
      for (size_t i = 0; i < n; i += 64)
        if (!p[i]) zeros++;
      std::printf("[vk] capture %dx%d: min=%u max=%u zeros=%llu/%llu\n", w, h, (unsigned)mn,
                  (unsigned)mx, (unsigned long long)zeros, (unsigned long long)(n / 64));
    }
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const uint8_t* s = src + ((size_t)y * w + x) * 4;
        uint8_t* d = rgb.data() + ((size_t)y * w + x) * 3;
        d[0] = bgra ? s[2] : s[0];
        d[1] = s[1];
        d[2] = bgra ? s[0] : s[2];
      }
    outW = w;
    outH = h;
    return true;
  }

  void UpdateDynamicMesh(uint32_t mesh, const void* vdata, size_t vbytes, const void* idata,
                         size_t icount) override {
    auto it = meshes_.find(mesh);
    if (it == meshes_.end() || !it->second.dynamic) return;
    Mesh& m = it->second;
    const VkDeviceSize iOff = Align((uint32_t)vbytes, 16);
    const VkDeviceSize need = iOff + (VkDeviceSize)icount * 4;
    if (m.frame != frameNo_ || !frameActive_) {
      // the first update of this frame: into the mesh's own buffer. Outside a
      // frame the GPU may still read it, so the last submit is waited for.
      if (!frameActive_ && device_) vkWaitForFences(device_, 1, &inFlight_, VK_TRUE, UINT64_MAX);
      if (!m.own.buf || m.own.size < need) {
        if (m.own.buf) retiredBufs_.push_back(m.own);  // a recorded draw may still name it
        m.own = MakeBuffer(std::max<VkDeviceSize>(need + need / 4, 256),
                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        if (!m.own.buf) {
          m.indexCount = 0;
          return;
        }
      }
      if (vbytes) std::memcpy(m.own.mapped, vdata, vbytes);
      if (icount) std::memcpy(m.own.mapped + iOff, idata, icount * 4);
      m.vOff = 0;
      m.iOff = iOff;
      m.inArena = false;
    } else {  // again in the same frame: the arena keeps the earlier draw's data
      const uint32_t vOff = Align((uint32_t)arenaUsed_, 16);
      const uint32_t aOff = Align((uint32_t)(vOff + vbytes), 16);
      const size_t end = (size_t)aOff + icount * 4;
      if (end > kArenaBytes) {
        static int reported = 0;
        if (reported++ < 3) std::fprintf(stderr, "[vk] dynamic geometry arena is full\n");
        return;
      }
      if (vbytes) std::memcpy(arena_.mapped + vOff, vdata, vbytes);
      if (icount) std::memcpy(arena_.mapped + aOff, idata, icount * 4);
      m.vOff = vOff;
      m.iOff = aOff;
      m.inArena = true;
      arenaUsed_ = end;
    }
    m.indexCount = (uint32_t)icount;
    m.frame = frameNo_;
  }

 private:
  // ---- setup -----------------------------------------------------------------

  bool CreateInstance() {
    std::vector<std::string> exts = xs::platform::VulkanInstanceExtensions();
    if (exts.empty()) {
      std::fprintf(stderr, "[vk] the window reports no Vulkan instance extensions\n");
      return false;
    }
    std::vector<const char*> names;
    for (const std::string& e : exts) names.push_back(e.c_str());
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "XSource";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "XSource";
    app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = (uint32_t)names.size();
    ci.ppEnabledExtensionNames = names.data();
    const VkResult r = vkCreateInstance(&ci, nullptr, &instance_);
    if (r != VK_SUCCESS) {
      std::fprintf(stderr, "[vk] vkCreateInstance failed: %d\n", (int)r);
      return false;
    }
    volkLoadInstance(instance_);
    return true;
  }

  bool CreateSurface() {
    void* surf = nullptr;
    if (!xs::platform::CreateVulkanSurface((void*)instance_, &surf) || !surf) {
      std::fprintf(stderr, "[vk] cannot create a surface for the window\n");
      return false;
    }
    surface_ = (VkSurfaceKHR)surf;
    return true;
  }

  bool PickDevice() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devs(count);
    vkEnumeratePhysicalDevices(instance_, &count, devs.data());
    VkPhysicalDevice best = VK_NULL_HANDLE;
    uint32_t bestFamily = 0;
    int bestScore = -1;
    for (VkPhysicalDevice d : devs) {
      // a queue family that draws and presents to the surface, and the swapchain
      uint32_t qn = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
      std::vector<VkQueueFamilyProperties> qf(qn);
      vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, qf.data());
      int family = -1;
      for (uint32_t i = 0; i < qn && family < 0; i++) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
        if (present && (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family = (int)i;
      }
      if (family < 0) continue;
      uint32_t en = 0;
      vkEnumerateDeviceExtensionProperties(d, nullptr, &en, nullptr);
      std::vector<VkExtensionProperties> ext(en);
      vkEnumerateDeviceExtensionProperties(d, nullptr, &en, ext.data());
      bool swap = false;
      for (const auto& e : ext)
        if (std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) swap = true;
      if (!swap) continue;
      VkPhysicalDeviceProperties props{};
      vkGetPhysicalDeviceProperties(d, &props);
      if (props.apiVersion < VK_API_VERSION_1_1) continue;  // the analyzer's rule: Vulkan 1.1+
      const int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
      if (score > bestScore) {
        bestScore = score;
        best = d;
        bestFamily = (uint32_t)family;
      }
    }
    if (best == VK_NULL_HANDLE) {
      std::fprintf(stderr, "[vk] no device can draw to the window\n");
      return false;
    }
    physDev_ = best;
    queueFamily_ = bestFamily;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physDev_, &props);
    deviceName_ = props.deviceName;
    maxAniso_ = props.limits.maxSamplerAnisotropy;
    maxPush_ = props.limits.maxPushConstantsSize;
    timestampPeriod_ = props.limits.timestampComputeAndGraphics ? props.limits.timestampPeriod : 0.f;
    VkPhysicalDeviceFeatures feats{};
    vkGetPhysicalDeviceFeatures(physDev_, &feats);
    hasAniso_ = feats.samplerAnisotropy == VK_TRUE;
    vkGetPhysicalDeviceMemoryProperties(physDev_, &memProps_);
    return true;
  }

  bool CreateDevice() {
    const float prio = 1.f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = queueFamily_;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    const char* exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = 1;
    di.ppEnabledExtensionNames = exts;
    VkPhysicalDeviceFeatures want{};
    want.samplerAnisotropy = hasAniso_ ? VK_TRUE : VK_FALSE;  // the anisotropic texture filtering
    di.pEnabledFeatures = &want;
    if (vkCreateDevice(physDev_, &di, nullptr, &device_) != VK_SUCCESS) {
      std::fprintf(stderr, "[vk] vkCreateDevice failed\n");
      return false;
    }
    // device-level entry points (vkCmd*, vkQueue*, ...) come from the device
    volkLoadDevice(device_);
    // A serialized VkPipelineCache avoids recompiling all 17 pipelines on every
    // start (the driver validates the data, so a stale cache is harmless).
    {
      std::vector<uint8_t> initial;
      if (std::FILE* f = std::fopen("xs_vk_pipeline.cache", "rb")) {
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        if (n > 0 && n < 16 * 1024 * 1024) {
          initial.resize((size_t)n);
          std::rewind(f);
          if (std::fread(initial.data(), 1, (size_t)n, f) != (size_t)n) initial.clear();
        }
        std::fclose(f);
      }
      VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
      ci.initialDataSize = initial.size();
      ci.pInitialData = initial.empty() ? nullptr : initial.data();
      if (vkCreatePipelineCache(device_, &ci, nullptr, &pipelineCache_) != VK_SUCCESS)
        pipelineCache_ = VK_NULL_HANDLE;
    }
    return true;
  }

  uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags want) const {
    for (uint32_t i = 0; i < memProps_.memoryTypeCount; i++)
      if ((bits & (1u << i)) && (memProps_.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
  }

  // a host-visible, persistently mapped buffer. readback: the GPU writes it and
  // the CPU reads it, so cached memory is preferred (reading the uncached,
  // write-combined kind costs milliseconds for a quarter-size frame)
  Buffer MakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool readback = false) {
    Buffer b;
    b.size = size;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bi, nullptr, &b.buf) != VK_SUCCESS) return Buffer{};
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, b.buf, &req);
    uint32_t type = UINT32_MAX;
    if (readback) {
      type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
      if (type == UINT32_MAX) {
        type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (type != UINT32_MAX) b.coherent = false;
      }
    }
    if (type == UINT32_MAX)
      type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(device_, &ai, nullptr, &b.mem) != VK_SUCCESS) {
      vkDestroyBuffer(device_, b.buf, nullptr);
      return Buffer{};
    }
    vkBindBufferMemory(device_, b.buf, b.mem, 0);
    void* p = nullptr;
    vkMapMemory(device_, b.mem, 0, size, 0, &p);
    b.mapped = static_cast<uint8_t*>(p);
    mem::Add(mem::Kind::Buffer, (uint64_t)size, false);
    return b;
  }

  // a device-local buffer with its contents copied in through a staging buffer
  // (falls back to a host-visible one when the device has no such memory)
  Buffer MakeDeviceBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, size_t bytes) {
    Buffer b;
    b.size = size;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bi, nullptr, &b.buf) != VK_SUCCESS) return Buffer{};
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, b.buf, &req);
    const uint32_t type = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(device_, &ai, nullptr, &b.mem) != VK_SUCCESS) {
      vkDestroyBuffer(device_, b.buf, nullptr);
      Buffer h = MakeBuffer(size, usage);
      if (h.mapped && bytes) std::memcpy(h.mapped, data, bytes);
      return h;
    }
    vkBindBufferMemory(device_, b.buf, b.mem, 0);
    mem::Add(mem::Kind::Buffer, (uint64_t)size, true);
    if (bytes && data) {
      Buffer staging = MakeBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      if (!staging.buf) {
        FreeBuffer(b);
        return Buffer{};
      }
      std::memcpy(staging.mapped, data, bytes);
      VkCommandBuffer cb = OneTimeBegin();
      VkBufferCopy c{0, 0, bytes};
      vkCmdCopyBuffer(cb, staging.buf, b.buf, 1, &c);
      VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
      vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &mb, 0,
                           nullptr, 0, nullptr);
      OneTimeEnd(cb);
      FreeBuffer(staging);
    }
    return b;
  }

  // a non-coherent readback buffer: make the GPU's writes visible to the CPU
  void Invalidate(const Buffer& b) {
    if (b.coherent || !b.mem) return;
    VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    r.memory = b.mem;
    r.size = VK_WHOLE_SIZE;
    vkInvalidateMappedMemoryRanges(device_, 1, &r);
  }

  void FreeBuffer(Buffer& b) {
    if (!device_) return;
    if (b.size) mem::Sub(mem::Kind::Buffer, (uint64_t)b.size, b.mapped == nullptr);
    if (b.mapped) vkUnmapMemory(device_, b.mem);
    if (b.buf) vkDestroyBuffer(device_, b.buf, nullptr);
    if (b.mem) vkFreeMemory(device_, b.mem, nullptr);
    b = Buffer{};
  }

  // a device-local image with a colour view (RGBA8 textures unless told otherwise)
  Image MakeImage(int w, int h, uint32_t mips = 1, VkImageUsageFlags extraUsage = 0,
                  VkFormat format = VK_FORMAT_R8G8B8A8_UNORM) {
    Image im;
    im.mips = mips;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent = {(uint32_t)w, (uint32_t)h, 1};
    ii.mipLevels = mips;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | extraUsage;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ii, nullptr, &im.img) != VK_SUCCESS) return Image{};
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, im.img, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(device_, &ai, nullptr, &im.mem) != VK_SUCCESS) {
      vkDestroyImage(device_, im.img, nullptr);
      return Image{};
    }
    vkBindImageMemory(device_, im.img, im.mem, 0);
    im.w = w;
    im.h = h;
    im.format = format;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1};
    vkCreateImageView(device_, &vi, nullptr, &im.view);
    mem::Add(mem::Kind::Texture, (uint64_t)w * (uint64_t)h * 4u * (uint64_t)mips, true);
    return im;
  }

  void FreeImage(Image& im) {
    if (!device_) return;
    if (im.w && im.h)
      mem::Sub(mem::Kind::Texture, (uint64_t)im.w * (uint64_t)im.h * 4u * (uint64_t)im.mips, true);
    if (im.view) vkDestroyImageView(device_, im.view, nullptr);
    if (im.img) vkDestroyImage(device_, im.img, nullptr);
    if (im.mem) vkFreeMemory(device_, im.mem, nullptr);
    im = Image{};
  }

  void Barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to,
               VkPipelineStageFlags src, VkPipelineStageFlags dst, VkAccessFlags srcAcc,
               VkAccessFlags dstAcc, uint32_t levels = 1) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    b.srcAccessMask = srcAcc;
    b.dstAccessMask = dstAcc;
    vkCmdPipelineBarrier(cb, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
  }

  // a command buffer for a synchronous upload; OneTimeEnd waits for it
  VkCommandBuffer OneTimeBegin() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = cmdPool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &ai, &cb);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &bi);
    return cb;
  }

  void OneTimeEnd(VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    vkQueueSubmit(queue_, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue_);
    vkFreeCommandBuffers(device_, cmdPool_, 1, &cb);
  }

  bool CreateSampler() {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = VK_FILTER_LINEAR;   // the OpenGL path: linear, repeat, no mipmaps
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.maxLod = 0.f;
    if (vkCreateSampler(device_, &si, nullptr, &sampler_) != VK_SUCCESS) return false;
    // the render targets' sampler (Source creates them CLAMPS | CLAMPT): no
    // bloom wrapping from one screen edge to the other
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device_, &si, nullptr, &samplerClamp_) != VK_SUCCESS) samplerClamp_ = VK_NULL_HANDLE;
    return CreateMipSampler();
  }

  // the sampler of mipmapped textures: the filtering mode and picmip of
  // SetTextureFiltering (minLod = picmip drops the top levels)
  bool CreateMipSampler() {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = filterMode_ == 0 ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.minLod = (float)picmip_;
    si.maxLod = VK_LOD_CLAMP_NONE;
    if (hasAniso_ && filterMode_ >= 2) {
      si.anisotropyEnable = VK_TRUE;
      si.maxAnisotropy = std::min((float)filterMode_, maxAniso_);
    }
    return vkCreateSampler(device_, &si, nullptr, &samplerMip_) == VK_SUCCESS;
  }

  void SetTextureFiltering(int mode, int picmip) override {
    mode = std::clamp(mode, 0, 16);
    picmip = std::clamp(picmip, 0, 4);
    if (mode == filterMode_ && picmip == picmip_) return;
    filterMode_ = mode;
    picmip_ = picmip;
    if (!device_) return;
    if (frameActive_) { filterDirty_ = true; return; }  // the sets in flight keep the old one
    ApplyFilterChange();
  }

  void ApplyFilterChange() {
    filterDirty_ = false;
    vkDeviceWaitIdle(device_);
    if (samplerMip_) vkDestroySampler(device_, samplerMip_, nullptr);
    samplerMip_ = VK_NULL_HANDLE;
    CreateMipSampler();
    ResetDescriptorSets();  // every set names the sampler: rebuilt on demand
  }

  // set 0: binding 0 = diffuse, binding 1 = lightmap (both combined image samplers)
  bool CreateDescriptors() {
    // diffuse, lightmap, flashlight cookie, its shadow; the world's material:
    // $basetexture2, $bumpmap, the envmap, the envmap mask
    VkDescriptorSetLayoutBinding bind[kBindings]{};
    for (uint32_t i = 0; i < kBindings; i++) {
      bind[i].binding = i;
      bind[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      bind[i].descriptorCount = 1;
      bind[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = kBindings;
    li.pBindings = bind;
    if (vkCreateDescriptorSetLayout(device_, &li, nullptr, &descLayout_) != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxSets * kBindings};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = kMaxSets;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(device_, &pi, nullptr, &descPool_) != VK_SUCCESS) return false;

    worldPush_ = maxPush_ >= sizeof(PushWorld);
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            (uint32_t)(worldPush_ ? sizeof(PushWorld) : std::max(sizeof(PushPlain), sizeof(PushLit)))};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &descLayout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    return vkCreatePipelineLayout(device_, &pl, nullptr, &pipeLayout_) == VK_SUCCESS;
  }

  // a set: diffuse and lightmap, then the world material's slots in binding
  // order 4..12 ($basetexture2, $bumpmap, envmap, envmap mask, $bumpmap2,
  // $detail, self-illumination mask, refraction, UnlitTwoTexture's $texture2);
  // null slots take defaults
  // clamp0: binding 0 is sampled clamped to its edges (the post-process passes)
  VkDescriptorSet SetFor(VkImageView diffuse, VkImageView lightmap, const std::array<VkImageView, 9>& ex = {},
                         bool clamp0 = false) {
    std::array<VkImageView, 9> e = ex;
    const uint32_t defaults[9] = {whiteTex_, flatNormal_, blackTex_, whiteTex_, flatNormal_,
                                  whiteTex_, blackTex_, blackTex_, whiteTex_};
    for (int i = 0; i < 9; i++)
      if (!e[(size_t)i]) e[(size_t)i] = ViewOf(defaults[i]);
    std::array<VkImageView, 12> key;
    key[0] = diffuse;
    key[1] = lightmap;
    for (int i = 0; i < 9; i++) key[(size_t)i + 2] = e[(size_t)i];
    key[11] = clamp0 ? reinterpret_cast<VkImageView>(uintptr_t{1}) : VK_NULL_HANDLE;
    auto it = sets_.find(key);
    if (it != sets_.end()) return it->second;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = descPool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &descLayout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device_, &ai, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
    auto smp = [&](VkImageView v) { return mipViews_.count(v) ? samplerMip_ : sampler_; };
    VkDescriptorImageInfo info[kBindings]{};
    info[0] = {clamp0 && samplerClamp_ ? samplerClamp_ : smp(diffuse), diffuse, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    info[1] = {sampler_, lightmap, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    info[2] = {sampler_, ViewOf(cookieTex_ ? cookieTex_ : whiteLm_), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    info[3] = shadow_.view ? VkDescriptorImageInfo{sampler_, shadow_.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}
                           : VkDescriptorImageInfo{sampler_, ViewOf(whiteLm_), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (int i = 0; i < 9; i++)
      info[4 + i] = {i == 2 || i == 7 ? sampler_ : smp(e[(size_t)i]), e[(size_t)i],
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w[kBindings]{};
    for (uint32_t i = 0; i < kBindings; i++) {
      w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w[i].dstSet = set;
      w[i].dstBinding = i;
      w[i].descriptorCount = 1;
      w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      w[i].pImageInfo = &info[i];
    }
    vkUpdateDescriptorSets(device_, kBindings, w, 0, nullptr);
    sets_[key] = set;
    return set;
  }

  void ResetDescriptorSets() {
    if (!device_ || !descPool_) return;
    vkResetDescriptorPool(device_, descPool_, 0);
    sets_.clear();
  }

  VkImageView ViewOf(uint32_t handle) const {
    auto it = textures_.find(handle);
    if (it != textures_.end()) return it->second.view;
    if (handle && std::getenv("XS_VKDIAG")) {  // a texture the caller destroyed or never had
      static std::unordered_set<uint32_t> told;
      if (told.insert(handle).second) std::printf("[vk] unknown texture handle %u (drawn as the checker)\n", handle);
    }
    auto d = textures_.find(defaultTex_);
    return d != textures_.end() ? d->second.view : VK_NULL_HANDLE;
  }

  const Mesh* FindMesh(uint32_t h) const {
    auto it = meshes_.find(h);
    return it == meshes_.end() ? nullptr : &it->second;
  }

  // binds the mesh and the descriptor set, pushes the constants, draws
  void Draw(const Mesh& m, VkDescriptorSet set, const void* push, size_t pushBytes) {
    if (!set) {
      g_diagNullSets++;
      return;
    }
    if (m.indexCount == 0) {
      g_diagEmptyMesh++;
      return;
    }
    if (m.dynamic && m.inArena && m.frame != frameNo_) {  // arena data of an earlier frame: gone
      g_diagNoBuffer++;
      return;
    }
    VkBuffer vb = m.dynamic ? (m.inArena ? arena_.buf : m.own.buf) : m.vbo.buf;
    VkBuffer ib = m.dynamic ? (m.inArena ? arena_.buf : m.own.buf) : m.ibo.buf;
    const VkDeviceSize vo = m.dynamic ? m.vOff : 0;
    const VkDeviceSize io = m.dynamic ? m.iOff : 0;
    if (!vb || !ib) {
      g_diagNoBuffer++;
      return;
    }
    g_diagDraws++;
    if (m.dynamic) g_diagDynDraws++;
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &set, 0,
                            nullptr);
    vkCmdPushConstants(cmd_, pipeLayout_,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       (uint32_t)pushBytes, push);
    vkCmdBindVertexBuffers(cmd_, 0, 1, &vb, &vo);
    vkCmdBindIndexBuffer(cmd_, ib, io, VK_INDEX_TYPE_UINT32);
    if (drawRanges_ && curRangeCount_ && curRanges_) {  // the visible faces' index runs (SetIndexRanges)
      for (size_t i = 0; i < curRangeCount_; i++)
        vkCmdDrawIndexed(cmd_, curRanges_[i * 2 + 1], 1, curRanges_[i * 2], 0, 0);
      return;
    }
    vkCmdDrawIndexed(cmd_, m.indexCount, 1, 0, 0, 0);
  }

  VkShaderModule Module(const unsigned char* code, unsigned long size) {
    std::vector<uint32_t> words(size / 4);
    std::memcpy(words.data(), code, words.size() * 4);
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = words.size() * 4;
    si.pCode = words.data();
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(device_, &si, nullptr, &m);
    return m;
  }

  bool CreateRenderPass() {
    // the colour format: B8G8R8A8 when the surface offers it (no gamma curve, as OpenGL)
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physDev_, surface_, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physDev_, surface_, &n, formats.data());
    if (formats.empty()) return false;
    colorFormat_ = formats[0].format;
    colorSpace_ = formats[0].colorSpace;
    for (const auto& f : formats)
      if (f.format == VK_FORMAT_B8G8R8A8_UNORM) {
        colorFormat_ = f.format;
        colorSpace_ = f.colorSpace;
        break;
      }
    VkAttachmentDescription att[2]{};
    att[0].format = colorFormat_;
    att[0].samples = VK_SAMPLE_COUNT_1_BIT;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    att[1].format = kDepthFormat;
    att[1].samples = VK_SAMPLE_COUNT_1_BIT;
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;  // kept: the water continues on the same depth
    att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &colorRef;
    sub.pDepthStencilAttachment = &depthRef;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                       VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = dep.srcStageMask;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 2;
    rpi.pAttachments = att;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1;
    rpi.pDependencies = &dep;
    if (vkCreateRenderPass(device_, &rpi, nullptr, &renderPass_) != VK_SUCCESS) return false;
    // the continuation: the colour as the bloom copy left it (transfer source),
    // loaded; compatible with the main pass, so every pipeline draws in it
    // (the dependencies must stay identical for the compatibility: the copy's
    // read is fenced by an explicit barrier into COLOR_ATTACHMENT_OPTIMAL)
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    vkCreateRenderPass(device_, &rpi, nullptr, &loadPass_);
    // the continuation that keeps the depth too (after the water's frame copy)
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    vkCreateRenderPass(device_, &rpi, nullptr, &loadDepthPass_);
    return true;
  }

  bool CreatePipelines() {
    litVs_ = Module(xs_lit_vert, xs_lit_vert_size);
    litFs_ = Module(xs_lit_frag, xs_lit_frag_size);
    plainVs_ = Module(xs_plain_vert, xs_plain_vert_size);
    plainFs_ = Module(xs_plain_frag, xs_plain_frag_size);
    uiVs_ = Module(xs_2d_vert, xs_2d_vert_size);
    uiFs_ = Module(xs_2d_frag, xs_2d_frag_size);
    if (!litVs_ || !litFs_ || !plainVs_ || !plainFs_ || !uiVs_ || !uiFs_) return false;
    litPipe_ = MakePipeline(litVs_, litFs_, LitMeshLayout::kStride, true, false);
    litCullPipe_ = MakePipeline(litVs_, litFs_, LitMeshLayout::kStride, true, false, false, false, true);
    // the translucent and additive materials (no depth write, both sides)
    litBlendPipe_ = MakePipeline(litVs_, litFs_, LitMeshLayout::kStride, true, true, false);
    litAddPipe_ = MakePipeline(litVs_, litFs_, LitMeshLayout::kStride, true, true, true);
    // the world's surfaces: the material shader when the push range allows it,
    // else the lit program reading the first part of the world vertex
    if (worldPush_) {
      worldVs_ = Module(xs_world_vert, xs_world_vert_size);
      worldFs_ = Module(xs_world_frag, xs_world_frag_size);
    }
    {
      const bool full = worldVs_ && worldFs_;
      VkShaderModule vs = full ? worldVs_ : litVs_, fs = full ? worldFs_ : litFs_;
      const size_t st = WorldMeshLayout::kStride;
      worldPipe_ = MakePipeline(vs, fs, st, true, false, false, false, false, false, full);
      worldCullPipe_ = MakePipeline(vs, fs, st, true, false, false, false, true, false, full);
      worldBlendPipe_ = MakePipeline(vs, fs, st, true, true, false, false, false, false, full);
      worldAddPipe_ = MakePipeline(vs, fs, st, true, true, true, false, false, false, full);
    }
    // the shadow pass: one depth attachment, cleared, left readable for the lit pass
    {
      VkAttachmentDescription a{};
      a.format = kDepthFormat;
      a.samples = VK_SAMPLE_COUNT_1_BIT;
      a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
      VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
      VkSubpassDescription sub{};
      sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
      sub.pDepthStencilAttachment = &ref;
      VkSubpassDependency dep[2]{};
      dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
      dep[0].dstSubpass = 0;
      dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      dep[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
      dep[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
      dep[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      dep[1].srcSubpass = 0;
      dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
      dep[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
      dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      dep[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
      rpi.attachmentCount = 1;
      rpi.pAttachments = &a;
      rpi.subpassCount = 1;
      rpi.pSubpasses = &sub;
      rpi.dependencyCount = 2;
      rpi.pDependencies = dep;
      vkCreateRenderPass(device_, &rpi, nullptr, &shadowRp_);
      shadowFs_ = Module(xs_shadow_frag, xs_shadow_frag_size);
      if (shadowRp_ && shadowFs_) {
        shadowPipe_ = MakePipeline(litVs_, shadowFs_, LitMeshLayout::kStride, true, false, false, false,
                                   false, true);
        // the world's meshes in the depth pass: the same inputs at the world stride
        shadowWorldPipe_ = MakePipeline(litVs_, shadowFs_, WorldMeshLayout::kStride, true, false, false, false,
                                        false, true);
      }
    }
    plainOpaque_ = MakePipeline(plainVs_, plainFs_, MeshLayout::kStride, false, false);
    plainBlend_ = MakePipeline(plainVs_, plainFs_, MeshLayout::kStride, false, true);
    // the 2D pass: Source's BG_NORMAL (SRC_ALPHA / ONE_MINUS_SRC_ALPHA) and
    // BG_ADDITIVE (SRC_ALPHA / ONE) UI quads
    uiTransparent_ = MakePipeline(uiVs_, uiFs_, Mesh2DLayout::kStride, false, true, false, true);
    uiAdditive_ = MakePipeline(uiVs_, uiFs_, Mesh2DLayout::kStride, false, true, true, true);
    CreatePostPipelines();  // optional: without them PostProcess reports unavailable
    SavePipelineCache();
    return litPipe_ && plainOpaque_ && plainBlend_ && uiTransparent_ && uiAdditive_;
  }

  // the post process: a render pass for the quarter-size RGBA8 targets (the
  // contents discarded on load, left readable), the downsample and blur
  // pipelines in it, and the bloom add in the main pass
  void CreatePostPipelines() {
    VkAttachmentDescription a{};
    a.format = VK_FORMAT_R8G8B8A8_UNORM;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep[2]{};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;  // earlier reads of the target (sampling, the meter copy)
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0;  // the result sampled by the next pass
    dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1;
    rpi.pAttachments = &a;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 2;
    rpi.pDependencies = dep;
    if (vkCreateRenderPass(device_, &rpi, nullptr, &postRp_) != VK_SUCCESS) {
      postRp_ = VK_NULL_HANDLE;
      return;
    }
    postVs_ = Module(xs_post_vert, xs_post_vert_size);
    postDownFs_ = Module(xs_post_downsample_frag, xs_post_downsample_frag_size);
    postBlurFs_ = Module(xs_post_blur_frag, xs_post_blur_frag_size);
    postAddFs_ = Module(xs_post_add_frag, xs_post_add_frag_size);
    if (!postVs_ || !postDownFs_ || !postBlurFs_ || !postAddFs_) return;
    postDown_ = MakePostPipeline(postDownFs_, postRp_, false);
    postBlur_ = MakePostPipeline(postBlurFs_, postRp_, false);
    postAdd_ = MakePostPipeline(postAddFs_, renderPass_, true);

    // temporal AA: its own single-colour pass, 3 samplers and push block
    VkAttachmentDescription ta{};
    ta.format = VK_FORMAT_R8G8B8A8_UNORM;
    ta.samples = VK_SAMPLE_COUNT_1_BIT;
    ta.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    ta.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ta.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ta.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    ta.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ta.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference tref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription tsub{};
    tsub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    tsub.colorAttachmentCount = 1;
    tsub.pColorAttachments = &tref;
    VkSubpassDependency tdep[2]{};
    tdep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    tdep[0].dstSubpass = 0;
    tdep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    tdep[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    tdep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    tdep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    tdep[1].srcSubpass = 0;
    tdep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    tdep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    tdep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    tdep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    tdep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo trpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    trpi.attachmentCount = 1;
    trpi.pAttachments = &ta;
    trpi.subpassCount = 1;
    trpi.pSubpasses = &tsub;
    trpi.dependencyCount = 2;
    trpi.pDependencies = tdep;
    if (vkCreateRenderPass(device_, &trpi, nullptr, &taaRp_) != VK_SUCCESS) {
      taaRp_ = VK_NULL_HANDLE;
      return;
    }
    taaFs_ = Module(xs_taa_frag, xs_taa_frag_size);
    if (!taaFs_) return;
    VkDescriptorSetLayoutBinding tb[3]{};
    for (uint32_t i = 0; i < 3; i++) {
      tb[i].binding = i;
      tb[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      tb[i].descriptorCount = 1;
      tb[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo tli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    tli.bindingCount = 3;
    tli.pBindings = tb;
    if (vkCreateDescriptorSetLayout(device_, &tli, nullptr, &taaDescLayout_) != VK_SUCCESS) return;
    VkDescriptorPoolSize tps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3};
    VkDescriptorPoolCreateInfo tpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    tpi.maxSets = 1;
    tpi.poolSizeCount = 1;
    tpi.pPoolSizes = &tps;
    if (vkCreateDescriptorPool(device_, &tpi, nullptr, &taaDescPool_) != VK_SUCCESS) return;
    VkDescriptorSetAllocateInfo tai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    tai.descriptorPool = taaDescPool_;
    tai.descriptorSetCount = 1;
    tai.pSetLayouts = &taaDescLayout_;
    if (vkAllocateDescriptorSets(device_, &tai, &taaSet_) != VK_SUCCESS) return;
    VkPushConstantRange tpcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                             (uint32_t)sizeof(PushTaa)};
    VkPipelineLayoutCreateInfo tpl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    tpl.setLayoutCount = 1;
    tpl.pSetLayouts = &taaDescLayout_;
    tpl.pushConstantRangeCount = 1;
    tpl.pPushConstantRanges = &tpcr;
    if (vkCreatePipelineLayout(device_, &tpl, nullptr, &taaPipeLayout_) != VK_SUCCESS) return;
    taaPipe_ = MakePostPipeline(taaFs_, taaRp_, false, taaPipeLayout_);
  }

  // a full-screen triangle pipeline: no vertex input, no depth, no culling;
  // additive: ONE + ONE on the colour, the destination alpha kept
  VkPipeline MakePostPipeline(VkShaderModule fs, VkRenderPass rp, bool additive,
                              VkPipelineLayout layout = VK_NULL_HANDLE) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = postVs_;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                         VK_COLOR_COMPONENT_A_BIT;
    if (additive) {
      cba.blendEnable = VK_TRUE;
      cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
      cba.colorBlendOp = VK_BLEND_OP_ADD;
      cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      cba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds2{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds2.dynamicStateCount = 2;
    ds2.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vp;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds;
    gi.pColorBlendState = &cb;
    gi.pDynamicState = &ds2;
    gi.layout = layout ? layout : pipeLayout_;
    gi.renderPass = rp;
    gi.subpass = 0;
    VkPipeline pl = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_, pipelineCache_, 1, &gi, nullptr, &pl) != VK_SUCCESS)
      return VK_NULL_HANDLE;
    return pl;
  }

  // lit: pos3 uv2 col3 lm2 (40 bytes); plain: pos3 uv2 col3 (32 bytes)
  VkPipeline MakePipeline(VkShaderModule vs, VkShaderModule fs, size_t stride, bool lit,
                          bool blend, bool additive = false, bool mesh2d = false,
                          bool cullBack = false, bool shadow = false, bool world = false) {
    if (!pipeLayout_ || !renderPass_) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkVertexInputBindingDescription bind{};
    bind.binding = 0;
    bind.stride = (uint32_t)stride;
    bind.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription attr[8]{};
    if (mesh2d) {
      // Mesh2DLayout: pos2 uv2 rgba
      attr[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
      attr[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, 8};
      attr[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16};
    } else {
      attr[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
      attr[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, 12};
      // the plain layouts' colour is rgba (the vertex alpha fades blended draws)
      attr[2] = {2, 0, lit ? VK_FORMAT_R32G32B32_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT, 20};
      attr[3] = {3, 0, VK_FORMAT_R32G32_SFLOAT, 32};
      if (world) {  // WorldMeshLayout: normal, tangent S, tangent T, (bump step, blend)
        attr[4] = {4, 0, VK_FORMAT_R32G32B32_SFLOAT, 40};
        attr[5] = {5, 0, VK_FORMAT_R32G32B32_SFLOAT, 52};
        attr[6] = {6, 0, VK_FORMAT_R32G32B32_SFLOAT, 64};
        attr[7] = {7, 0, VK_FORMAT_R32G32_SFLOAT, 76};
      }
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = mesh2d ? 3u : (world ? 8u : (lit ? 4u : 3u));
    vi.pVertexAttributeDescriptions = attr;

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    // culling: front faces clockwise on the screen (the viewport is flipped to
    // the OpenGL orientation, so this matches the OpenGL path's GL_CW)
    rs.cullMode = cullBack ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.f;
    // the blended plain draws are the shadows and decals: the polygons sit a
    // hair off their surface, and the negative bias pulls them toward the
    // viewer so the coplanar floor never wins the depth test (Source's
    // decal/shadow depth bias; the same offset on the GL path)
    if (blend && !lit && !mesh2d) {
      rs.depthBiasEnable = VK_TRUE;
      rs.depthBiasConstantFactor = -1.f;
      rs.depthBiasSlopeFactor = -1.f;
    }
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    if (mesh2d) {
      // the 2D pass runs after ClearDepth and relies purely on the painter's
      // order inside the mesh; no depth involvement
      ds.depthTestEnable = VK_FALSE;
      ds.depthWriteEnable = VK_FALSE;
    } else {
      ds.depthTestEnable = VK_TRUE;
      ds.depthWriteEnable = blend ? VK_FALSE : VK_TRUE;  // a blended material writes no depth
      ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;  // GL_LEQUAL
    }
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (blend) {
      cba.blendEnable = VK_TRUE;
      cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      cba.dstColorBlendFactor = additive ? VK_BLEND_FACTOR_ONE
                                         : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      cba.colorBlendOp = VK_BLEND_OP_ADD;
      cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      cba.dstAlphaBlendFactor = additive ? VK_BLEND_FACTOR_ZERO
                                         : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      cba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = shadow ? 0u : 1u;  // the depth pass has no colour target
    cb.pAttachments = &cba;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds2{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds2.dynamicStateCount = 2;
    ds2.pDynamicStates = dyn;

    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vp;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds;
    gi.pColorBlendState = &cb;
    gi.pDynamicState = &ds2;
    gi.layout = pipeLayout_;
    gi.renderPass = shadow ? shadowRp_ : renderPass_;
    gi.subpass = 0;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device_, pipelineCache_, 1, &gi, nullptr, &p) != VK_SUCCESS)
      return VK_NULL_HANDLE;
    return p;
  }

  // the swapchain, its depth buffer and framebuffers, built for the window's size
  bool RecreateSwapchain() {
    vkDeviceWaitIdle(device_);
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physDev_, surface_, &caps);
    int ww = 0, hh = 0;
    xs::platform::WindowSize(ww, hh);
    if (ww <= 0 || hh <= 0) {  // minimised
      std::printf("[vk] recreate: bail (window %dx%d)\n", ww, hh);
      DestroySwapchain();
      return false;
    }
    VkExtent2D ext{};
    if (caps.currentExtent.width != 0xFFFFFFFFu) {
      ext = caps.currentExtent;
    } else {
      ext.width = std::min(std::max((uint32_t)ww, caps.minImageExtent.width), caps.maxImageExtent.width);
      ext.height = std::min(std::max((uint32_t)hh, caps.minImageExtent.height), caps.maxImageExtent.height);
    }
    if (ext.width == 0 || ext.height == 0) {
      std::printf("[vk] recreate: bail (ext %ux%u cur %ux%u)\n", ext.width, ext.height,
                  caps.currentExtent.width, caps.currentExtent.height);
      return false;
    }

    VkSwapchainKHR old = swapchain_;
    swapchain_ = VK_NULL_HANDLE;
    DestroySwapchainResources();
    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface = surface_;
    sc.minImageCount = imageCount;
    sc.imageFormat = colorFormat_;
    sc.imageColorSpace = colorSpace_;
    sc.imageExtent = ext;
    sc.imageArrayLayers = 1;
    sc.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    // screenshots copy the presented image: allowed when the surface supports it
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
      sc.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    sc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc.preTransform = caps.currentTransform;
    sc.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                            : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    sc.presentMode = PresentMode(physDev_, surface_, vsync_);
    sc.clipped = VK_TRUE;
    sc.oldSwapchain = old;
    const VkResult scr = vkCreateSwapchainKHR(device_, &sc, nullptr, &swapchain_);
    if (scr != VK_SUCCESS) {
      std::printf("[vk] recreate: swapchain create failed (%d)\n", (int)scr);
      return false;
    }
    if (old) vkDestroySwapchainKHR(device_, old, nullptr);

    uint32_t n = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &n, nullptr);
    images_.resize(n);
    vkGetSwapchainImagesKHR(device_, swapchain_, &n, images_.data());
    extent_ = ext;
    extentW_ = (int)ext.width;
    extentH_ = (int)ext.height;

    // the capture staging for the screenshot hook (only when asked)
    if (getenv("XS_SCREENSHOT")) {
      FreeBuffer(captureBuf_);
      captureBuf_ = MakeBuffer((VkDeviceSize)ext.width * ext.height * 4,
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    }

    // depth buffer
    VkImageCreateInfo di{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    di.imageType = VK_IMAGE_TYPE_2D;
    di.format = kDepthFormat;
    di.extent = {ext.width, ext.height, 1};
    di.mipLevels = 1;
    di.arrayLayers = 1;
    di.samples = VK_SAMPLE_COUNT_1_BIT;
    di.tiling = VK_IMAGE_TILING_OPTIMAL;
    di.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    di.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &di, nullptr, &depthImg_) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, depthImg_, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(device_, &ai, nullptr, &depthMem_) != VK_SUCCESS)
      return false;
    vkBindImageMemory(device_, depthImg_, depthMem_, 0);
    VkImageViewCreateInfo dv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    dv.image = depthImg_;
    dv.viewType = VK_IMAGE_VIEW_TYPE_2D;
    dv.format = kDepthFormat;
    dv.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &dv, nullptr, &depthView_) != VK_SUCCESS) return false;

    views_.resize(n);
    framebuffers_.resize(n);
    renderFinished_.resize(n);
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < n; i++) {
      VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      iv.image = images_[i];
      iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
      iv.format = colorFormat_;
      iv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      if (vkCreateImageView(device_, &iv, nullptr, &views_[i]) != VK_SUCCESS) return false;
      VkImageView attachments[2] = {views_[i], depthView_};
      VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
      fi.renderPass = renderPass_;
      fi.attachmentCount = 2;
      fi.pAttachments = attachments;
      fi.width = ext.width;
      fi.height = ext.height;
      fi.layers = 1;
      if (vkCreateFramebuffer(device_, &fi, nullptr, &framebuffers_[i]) != VK_SUCCESS) return false;
      if (vkCreateSemaphore(device_, &sci, nullptr, &renderFinished_[i]) != VK_SUCCESS) return false;
    }
    needRecreate_ = false;
    return true;
  }

  // the parts that depend on the image count and size (not the swapchain itself)
  void DestroySwapchainResources() {
    for (VkFramebuffer f : framebuffers_) vkDestroyFramebuffer(device_, f, nullptr);
    for (VkImageView v : views_) vkDestroyImageView(device_, v, nullptr);
    for (VkSemaphore s : renderFinished_) vkDestroySemaphore(device_, s, nullptr);
    framebuffers_.clear();
    views_.clear();
    renderFinished_.clear();
    if (depthView_) vkDestroyImageView(device_, depthView_, nullptr);
    if (depthImg_) vkDestroyImage(device_, depthImg_, nullptr);
    if (depthMem_) vkFreeMemory(device_, depthMem_, nullptr);
    depthView_ = VK_NULL_HANDLE;
    depthImg_ = VK_NULL_HANDLE;
    depthMem_ = VK_NULL_HANDLE;
    for (int i = 0; i < 2; i++) {
      if (taaFb_[i]) vkDestroyFramebuffer(device_, taaFb_[i], nullptr);
      taaFb_[i] = VK_NULL_HANDLE;
      FreeImage(taaHistory_[i]);
    }
    taaW_ = taaH_ = 0;
    taaValid_ = false;
    images_.clear();
  }

  void DestroySwapchain() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    DestroySwapchainResources();
    if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
  }

  // ---- state ---------------------------------------------------------------------

  // vsync on: FIFO (always available). Off: the first of immediate, mailbox, FIFO.
  static VkPresentModeKHR PresentMode(VkPhysicalDevice dev, VkSurfaceKHR surf, bool vsync) {
    if (vsync) return VK_PRESENT_MODE_FIFO_KHR;
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(dev, surf, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(dev, surf, &n, modes.data());
    for (VkPresentModeKHR want : {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR})
      for (VkPresentModeKHR m : modes)
        if (m == want) return want;
    return VK_PRESENT_MODE_FIFO_KHR;
  }

  VkInstance instance_ = VK_NULL_HANDLE;
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
  VkPhysicalDevice physDev_ = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties memProps_{};
  VkDevice device_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  uint32_t queueFamily_ = 0;
  std::string deviceName_;

  VkCommandPool cmdPool_ = VK_NULL_HANDLE;
  VkCommandBuffer cmd_ = VK_NULL_HANDLE;
  VkFence inFlight_ = VK_NULL_HANDLE;
  VkSemaphore imageAvailable_ = VK_NULL_HANDLE;
  bool frameActive_ = false;
  uint32_t imageIndex_ = 0;
  size_t arenaUsed_ = 0;
  Buffer arena_;

  VkFormat colorFormat_ = VK_FORMAT_B8G8R8A8_UNORM;
  VkColorSpaceKHR colorSpace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkRenderPass renderPass_ = VK_NULL_HANDLE;
  VkRenderPass loadPass_ = VK_NULL_HANDLE;
  VkRenderPass loadDepthPass_ = VK_NULL_HANDLE;  // the main pass continued (colour loaded): after the bloom copy
  float tone_ = 1.f;
  float litFog_[4] = {0.f, 1.f, 1.f, 0.f};
  float litFogColor_[3] = {0.f, 0.f, 0.f};
  float litEye_[3] = {0.f, 0.f, 0.f};
  int litBlend_ = 0;
  float litAlpha_ = 1.f, litRef_ = 0.5f;
  VkPipeline litBlendPipe_ = VK_NULL_HANDLE, litAddPipe_ = VK_NULL_HANDLE;
  // the post process (PostProcess): _rt_SmallFB0/1 and their pass, the
  // pipelines, the exposure meter's readback
  Image small_[2];
  VkFramebuffer smallFb_[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
  int smallW_ = 0, smallH_ = 0;
  VkRenderPass postRp_ = VK_NULL_HANDLE;
  VkShaderModule postVs_ = VK_NULL_HANDLE, postDownFs_ = VK_NULL_HANDLE, postBlurFs_ = VK_NULL_HANDLE,
                 postAddFs_ = VK_NULL_HANDLE;
  VkPipeline postDown_ = VK_NULL_HANDLE, postBlur_ = VK_NULL_HANDLE, postAdd_ = VK_NULL_HANDLE;
  // temporal AA: two history images, its own render pass/pipeline/descriptors
  VkRenderPass taaRp_ = VK_NULL_HANDLE;
  VkShaderModule taaFs_ = VK_NULL_HANDLE;
  VkPipeline taaPipe_ = VK_NULL_HANDLE;
  VkPipelineLayout taaPipeLayout_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout taaDescLayout_ = VK_NULL_HANDLE;
  VkDescriptorPool taaDescPool_ = VK_NULL_HANDLE;
  VkDescriptorSet taaSet_ = VK_NULL_HANDLE;
  Image taaHistory_[2];
  VkFramebuffer taaFb_[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
  int taaW_ = 0, taaH_ = 0, taaIndex_ = 0;
  bool taaValid_ = false;
  VkSampler samplerClamp_ = VK_NULL_HANDLE;
  Buffer lumaRead_;
  std::vector<uint8_t> lumaCpu_;
  int lumaW_ = 0, lumaH_ = 0;
  bool lumaPending_ = false, lumaReady_ = false, postWanted_ = false;
  uint64_t frameNo_ = 1;               // counts BeginFrame (the dynamic meshes' update frames)
  const uint32_t* ranges_ = nullptr;   // SetIndexRanges for the next world draw
  size_t rangeCount_ = 0;
  const uint32_t* curRanges_ = nullptr;  // the ones of the world draw in progress
  size_t curRangeCount_ = 0;
  bool drawRanges_ = false;
  static constexpr uint32_t kGpuMarks = 48;
  VkQueryPool gpuPool_ = VK_NULL_HANDLE;
  bool gpuOn_ = false;
  float timestampPeriod_ = 0.f;        // ns per tick (0: the queue has no timestamps)
  uint32_t gpuCount_ = 0, gpuSubmitted_ = 0;
  const char* gpuNames_[kGpuMarks] = {};
  const char* gpuSubmittedNames_[kGpuMarks] = {};
  std::map<std::string, double> gpuSums_;
  int gpuFrames_ = 0;
  std::vector<Buffer> retiredBufs_;    // dynamic mesh buffers outgrown during a frame
  VkCommandBuffer uploadCmd_ = VK_NULL_HANDLE;  // UpdateTexture's copies, submitted ahead of the frame
  bool uploadOpen_ = false;
  Buffer upload_;                      // their staging (reused after the fence)
  VkDeviceSize uploadUsed_ = 0;
  VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
  VkExtent2D extent_{};
  int extentW_ = 0, extentH_ = 0;
  bool needRecreate_ = true;
  bool vsync_ = true;
  std::vector<VkImage> images_;
  std::vector<VkImageView> views_;
  std::vector<VkFramebuffer> framebuffers_;
  std::vector<VkSemaphore> renderFinished_;
  VkImage depthImg_ = VK_NULL_HANDLE;
  VkDeviceMemory depthMem_ = VK_NULL_HANDLE;
  VkImageView depthView_ = VK_NULL_HANDLE;

  VkSampler sampler_ = VK_NULL_HANDLE;
  VkSampler samplerMip_ = VK_NULL_HANDLE;    // mipmapped textures (world materials)
  std::unordered_set<VkImageView> mipViews_; // the views sampled with it
  int filterMode_ = 1, picmip_ = 0;
  bool filterDirty_ = false, hasAniso_ = false;
  float maxAniso_ = 1.f;
  VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;  // serialized across runs
  VkDescriptorSetLayout descLayout_ = VK_NULL_HANDLE;
  VkDescriptorPool descPool_ = VK_NULL_HANDLE;
  VkPipelineLayout pipeLayout_ = VK_NULL_HANDLE;
  std::map<std::array<VkImageView, 12>, VkDescriptorSet> sets_;
  Image monitorColor_{};             // the camera feed's target (_rt_camera)
  Image monitorDepth_{};
  VkFramebuffer monitorFb_ = VK_NULL_HANDLE;
  VkRenderPass monitorRp_ = VK_NULL_HANDLE;
  uint32_t monitorTex_ = 0;
  int monitorW_ = 0, monitorH_ = 0;
  bool monitorPass_ = false;
  Image refract_;               // the water's copy of the frame
  uint32_t refractTex_ = 0;
  int refractW_ = 0, refractH_ = 0;
  bool refractLayoutReady_ = false, refractWanted_ = false;
  uint32_t whiteTex_ = 0, flatNormal_ = 0, blackTex_ = 0;  // the world material's default slots
  uint32_t maxPush_ = 128;
  bool worldPush_ = false;
  VkShaderModule worldVs_ = VK_NULL_HANDLE, worldFs_ = VK_NULL_HANDLE;
  VkPipeline shadowWorldPipe_ = VK_NULL_HANDLE;
  VkPipeline worldPipe_ = VK_NULL_HANDLE, worldCullPipe_ = VK_NULL_HANDLE, worldBlendPipe_ = VK_NULL_HANDLE,
             worldAddPipe_ = VK_NULL_HANDLE;
  VkShaderModule litVs_ = VK_NULL_HANDLE, litFs_ = VK_NULL_HANDLE;
  VkShaderModule plainVs_ = VK_NULL_HANDLE, plainFs_ = VK_NULL_HANDLE;
  VkShaderModule uiVs_ = VK_NULL_HANDLE, uiFs_ = VK_NULL_HANDLE;
  VkPipeline litCullPipe_ = VK_NULL_HANDLE;
  PushLit flash_{};  // the flashlight part of the lit push constants
  // the flashlight's shadow: its depth-only render pass, target and pipeline
  VkRenderPass shadowRp_ = VK_NULL_HANDLE;
  VkFramebuffer shadowFb_ = VK_NULL_HANDLE;
  VkPipeline shadowPipe_ = VK_NULL_HANDLE;
  VkShaderModule shadowFs_ = VK_NULL_HANDLE;
  Image shadow_;
  int shadowSize_ = 0;
  Mat4 shadowVP_;
  bool shadowPass_ = false, shadowReady_ = false, mainPass_ = false;
  float clearColor_[3] = {0.f, 0.f, 0.f};
  uint32_t cookieTex_ = 0;
  bool cookieDirty_ = false;
  bool cull_ = false;
  VkPipeline litPipe_ = VK_NULL_HANDLE, plainOpaque_ = VK_NULL_HANDLE, plainBlend_ = VK_NULL_HANDLE;
  VkPipeline uiTransparent_ = VK_NULL_HANDLE, uiAdditive_ = VK_NULL_HANDLE;
  Buffer captureBuf_{};   // screenshot staging (allocated on demand)
  bool wantCapture_ = false;

  std::unordered_map<uint32_t, Image> textures_;
  std::vector<Image> deferredFree_;  // freed after the frame that may use them
  std::unordered_map<uint32_t, Mesh> meshes_;
  uint32_t nextTex_ = 1, nextMesh_ = 1;
  uint32_t defaultTex_ = 0, whiteLm_ = 0;
};

}  // namespace

IRenderer* CreateVulkanRenderer() { return new VulkanRenderer(); }

}  // namespace xs::rhi
