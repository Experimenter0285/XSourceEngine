// XSource: what this build was configured with (waf configure / CMake). The
// build system defines the XS_* macros; this header turns them into constants
// the code reads, with the defaults of a full desktop build when a macro is
// missing (an IDE parse, a test compiled on its own).
//
//   XS_LEGACY=1          the legacy profile: OpenGL 2.0 / GLES 2.0, no HDR or
//                        bloom, no heavy shaders, simple water, light physics
//   XS_HAS_GL=0/1        the OpenGL backend is compiled in
//   XS_HAS_VULKAN=0/1    the Vulkan backend is compiled in
//
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once

#ifndef XS_LEGACY
#define XS_LEGACY 0
#endif
#ifndef XS_HAS_GL
#define XS_HAS_GL 1
#endif
#ifndef XS_HAS_VULKAN
#define XS_HAS_VULKAN 0
#endif

namespace xs::build {

inline constexpr bool kLegacy = XS_LEGACY != 0;
inline constexpr bool kHasGl = XS_HAS_GL != 0;
inline constexpr bool kHasVulkan = XS_HAS_VULKAN != 0;
inline constexpr int kPointerBits = (int)(sizeof(void*) * 8);

}  // namespace xs::build
