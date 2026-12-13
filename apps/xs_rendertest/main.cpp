// xs_rendertest: minimal renderer smoke test - draw one triangle, capture PPM.
// Verifies the GL path (shader compile, attribs, draw) in isolation.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "xsource/platform.hpp"
#include "xsource/rhi.hpp"

#include <SDL.h>

int main(int argc, char** argv) {
  const char* shotPath = argc > 1 ? argv[1] : "/tmp/opencode/rendertest.ppm";
  int winW = 320, winH = 240;
  if (!xs::platform::CreateWindow("rendertest", winW, winH, winW, winH)) return 1;
  auto renderer = std::unique_ptr<xs::rhi::IRenderer>(
      xs::rhi::CreateRenderer(xs::rhi::Api::OpenGL2));
  int maj = 0, minr = 0;
  if (!renderer || !renderer->Init(xs::platform::GlProcAddress, maj, minr)) return 2;
  renderer->Resize(winW, winH);

  // print driver identities (TEMP diagnostics)
  {
    using GS = const unsigned char* (*)(unsigned);
    GS gs = (GS)xs::platform::GlProcAddress("glGetString");
    std::printf("[diag] GL_VERSION  : %s\n", gs ? (const char*)gs(0x1F02) : "?");
    std::printf("[diag] GL_RENDERER : %s\n", (const char*)gs(0x1F01));
    std::printf("[diag] GL_VENDOR   : %s\n", (const char*)gs(0x1F00));
    SDL_version sv;
    SDL_GetVersion(&sv);
    std::printf("[diag] SDL %d.%d.%d video driver: %s\n", sv.major, sv.minor,
                sv.patch, SDL_GetCurrentVideoDriver());
  }

  // vertex layout: pos3 uv2 col3 = 8 floats
  // triangle covering center
  float v[3 * 8] = {
      // x      y     z     u   v     r    g    b
      -0.5f, -0.5f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,  //
      0.5f,  -0.5f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f,  //
      0.f,   0.8f,  0.f, 0.5f, 1.f, 0.f, 0.f, 1.f, //
  };
  uint32_t idx[3] = {0, 1, 2};
  uint32_t mesh = renderer->CreateMesh(v, sizeof(v), idx, 3);

  xs::Mat4 vp = xs::Mat4::Identity();
  renderer->BeginFrame(0.1f, 0.1f, 0.1f);
  renderer->DrawMesh(mesh, 0, vp, 1.f, 1.f, 1.f, false);
  renderer->EndFrame();

  using PFN_rd_t = void (*)(int, int, int, int, unsigned, unsigned, void*);
  PFN_rd_t rd = (PFN_rd_t)xs::platform::GlProcAddress("glReadPixels");
  std::vector<uint8_t> rgb((size_t)winW * winH * 3);
  rd(0, 0, winW, winH, 0x1907, 0x1401, rgb.data());
  std::vector<uint8_t> flipped(rgb.size());
  for (int y = 0; y < winH; y++)
    std::memcpy(flipped.data() + (size_t)y * winW * 3,
                rgb.data() + (size_t)(winH - 1 - y) * winW * 3, (size_t)winW * 3);
  FILE* f = std::fopen(shotPath, "wb");
  std::fprintf(f, "P6\n%d %d\n255\n", winW, winH);
  std::fwrite(flipped.data(), 1, flipped.size(), f);
  std::fclose(f);
  std::printf("[rendertest] saved %s\n", shotPath);
  xs::platform::ShutdownWindow();
  return 0;
}
