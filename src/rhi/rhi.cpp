// XSource RHI: the renderer factory. The backends are optional pieces of the
// build (waf --renderer=, CMake's Vulkan detection): an API whose backend was
// not compiled in gives nullptr and the caller falls back or reports it.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/build_config.hpp"
#include "xsource/rhi.hpp"

#ifndef XS_HAS_VULKAN
#define XS_HAS_VULKAN 0
#endif

namespace xs::rhi {

IRenderer* CreateRenderer(Api api) {
#if XS_HAS_GL
  if (api == Api::OpenGL2) return CreateGlRenderer();
#endif
#if XS_HAS_VULKAN
  if (api == Api::Vulkan12) return CreateVulkanRenderer();
#endif
  (void)api;
  return nullptr;  // a backend this build did not compile in
}

}  // namespace xs::rhi
