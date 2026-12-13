// xsource: OpenGL 2.0+ / 3.x core renderer backend
// Dual shader path (GLSL 120 compat / 330 core), chosen at init by probing
// the GL version. Functions are resolved through a proc loader, so the
// backend stays context-agnostic (desktop GL works today, ES possible later).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>
#include <string>
#include <vector>

#include "xsource/build_config.hpp"
#include "xsource/memory_stats.hpp"
#include "xsource/rhi.hpp"

namespace xs::rhi {

namespace {

// ---- GL typedefs (used subset) ---------------------------------------
#define GL_ENUMS                                   \
  /* buffers */                                    \
  X_(GL_ARRAY_BUFFER, 0x8892)                      \
  X_(GL_ELEMENT_ARRAY_BUFFER, 0x8893)              \
  X_(GL_STATIC_DRAW, 0x88E4)                       \
  X_(GL_DYNAMIC_DRAW, 0x88E8)                      \
  X_(GL_FLOAT, 0x1406)                             \
  X_(GL_UNSIGNED_INT, 0x1405)                      \
  X_(GL_UNSIGNED_BYTE, 0x1401)                     \
  X_(GL_TRIANGLES, 0x0004)                         \
  /* textures */                                   \
  X_(GL_TEXTURE_2D, 0x0DE1)                        \
  X_(GL_TEXTURE0, 0x84C0)                          \
  X_(GL_TEXTURE1, 0x84C1)                          \
  X_(GL_RGBA, 0x1908)                              \
  X_(GL_LINEAR, 0x2601)                            \
  X_(GL_NEAREST, 0x2600)                           \
  X_(GL_TEXTURE_MIN_FILTER, 0x2801)                \
  X_(GL_TEXTURE_MAG_FILTER, 0x2800)                \
  X_(GL_TEXTURE_WRAP_S, 0x2802)                    \
  X_(GL_TEXTURE_WRAP_T, 0x2803)                    \
  X_(GL_REPEAT, 0x2901)                            \
  X_(GL_LINEAR_MIPMAP_NEAREST, 0x2701)             \
  X_(GL_LINEAR_MIPMAP_LINEAR, 0x2703)              \
  X_(GL_TEXTURE_BASE_LEVEL, 0x813C)                \
  X_(GL_TEXTURE_MAX_LEVEL, 0x813D)                 \
  X_(GL_TEXTURE_MAX_ANISOTROPY, 0x84FE)            \
  X_(GL_MAX_TEXTURE_MAX_ANISOTROPY, 0x84FF)        \
  /* shaders */                                    \
  X_(GL_VERTEX_SHADER, 0x8B31)                     \
  X_(GL_FRAGMENT_SHADER, 0x8B30)                   \
  X_(GL_COMPILE_STATUS, 0x8B81)                    \
  X_(GL_LINK_STATUS, 0x8B82)                       \
  X_(GL_INFO_LOG_LENGTH, 0x8B84)                   \
  /* state */                                      \
  X_(GL_BLEND, 0x0BE2)                             \
  X_(GL_LINE_SMOOTH, 0x0B20)                       \
  X_(GL_CULL_FACE, 0x0B44)                         \
  X_(GL_CW, 0x0900)                                \
  X_(GL_BACK, 0x0405)                              \
  X_(GL_FRONT_AND_BACK, 0x0408)                    \
  X_(GL_LINE, 0x1B01)                              \
  X_(GL_FILL, 0x1B02)                              \
  X_(GL_DEPTH_TEST, 0x0B71)                        \
  X_(GL_LEQUAL, 0x0203)                            \
  X_(GL_SRC_ALPHA, 0x0302)                         \
  X_(GL_ONE_MINUS_SRC_ALPHA, 0x0303)               \
  X_(GL_ONE, 0x0001)                               \
  X_(GL_COLOR_BUFFER_BIT, 0x4000)                  \
  X_(GL_DEPTH_BUFFER_BIT, 0x0100)                  \
  X_(GL_MULTISAMPLE, 0x809D)                       \
  X_(GL_POLYGON_OFFSET_FILL, 0x8038)

#define X_(name, val) static constexpr unsigned name = val;
GL_ENUMS
#undef X_

using PFNglCreateShader = unsigned (*)(unsigned);
using PFNglShaderSource = void (*)(unsigned, unsigned, const char**, const int*);
using PFNglCompileShader = void (*)(unsigned);
using PFNglGetShaderiv = void (*)(unsigned, unsigned, int*);
using PFNglGetShaderInfoLog = void (*)(unsigned, int, int*, char*);
using PFNglCreateProgram = unsigned (*)(void);
using PFNglAttachShader = void (*)(unsigned, unsigned);
using PFNglLinkProgram = void (*)(unsigned);
using PFNglGetProgramiv = void (*)(unsigned, unsigned, int*);
using PFNglGetProgramInfoLog = void (*)(unsigned, int, int*, char*);
using PFNglDeleteShader = void (*)(unsigned);
using PFNglBindAttribLocation = void (*)(unsigned, unsigned, const char*);
using PFNglGenBuffers = void (*)(int, unsigned*);
using PFNglDeleteBuffers = void (*)(int, const unsigned*);
using PFNglBindBuffer = void (*)(unsigned, unsigned);
using PFNglBufferData = void (*)(unsigned, long long, const void*, unsigned);
using PFNglVertexAttribPointer = void (*)(unsigned, int, unsigned, unsigned char, int,
                                          const void*);
using PFNglEnableVertexAttribArray = void (*)(unsigned);
using PFNglDisableVertexAttribArray = void (*)(unsigned);
using PFNglDrawElements = void (*)(unsigned, int, unsigned, const void*);
using PFNglGenTextures = void (*)(int, unsigned*);
using PFNglDeleteTextures = void (*)(int, const unsigned*);
using PFNglBindTexture = void (*)(unsigned, unsigned);
using PFNglTexImage2D = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned,
                                 const void*);
using PFNglTexParameteri = void (*)(unsigned, unsigned, unsigned);
using PFNglActiveTexture = void (*)(unsigned);
using PFNglUseProgram = void (*)(unsigned);
using PFNglGetUniformLocation = int (*)(unsigned, const char*);
using PFNglUniformMatrix4fv = void (*)(int, unsigned char, unsigned char, const float*);
using PFNglUniform1i = void (*)(int, int);
using PFNglUniform3f = void (*)(int, float, float, float);
using PFNglUniform4f = void (*)(int, float, float, float, float);
using PFNglEnable = void (*)(unsigned);
using PFNglDisable = void (*)(unsigned);
using PFNglDepthFunc = void (*)(unsigned);
using PFNglBlendFunc = void (*)(unsigned, unsigned);
using PFNglBlendFuncSeparate = void (*)(unsigned, unsigned, unsigned, unsigned);
using PFNglUniform1f = void (*)(int, float);
using PFNglReadPixels = void (*)(int, int, int, int, unsigned, unsigned, void*);
using PFNglDepthMask = void (*)(unsigned char);
using PFNglPolygonOffset = void (*)(float, float);
using PFNglGetIntegerv = void (*)(unsigned, int*);
using PFNglClearColor = void (*)(float, float, float, float);
using PFNglClear = void (*)(unsigned);
using PFNglViewport = void (*)(int, int, int, int);
using PFNglGetString = const unsigned char* (*)(unsigned);
using PFNglFrontFace = void (*)(unsigned);
using PFNglPolygonMode = void (*)(unsigned, unsigned);
using PFNglGenVertexArrays = void (*)(int, unsigned*);
using PFNglBindVertexArray = void (*)(unsigned);
using PFNglDeleteVertexArrays = void (*)(int, const unsigned*);
using PFNglBindTextures = void (*)(unsigned, int, const unsigned*);
using PFNglIsEnabled = unsigned char (*)(unsigned);
using PFNglGetError = unsigned (*)(void);
using PFNglGenFramebuffers = void (*)(int, unsigned*);
using PFNglBindFramebuffer = void (*)(unsigned, unsigned);
using PFNglFramebufferTexture2D = void (*)(unsigned, unsigned, unsigned, unsigned, int);
using PFNglBlitFramebuffer = void (*)(int, int, int, int, int, int, int, int, unsigned, unsigned);
using PFNglCopyTexSubImage2D = void (*)(unsigned, int, int, int, int, int, int, int);
using PFNglCheckFramebufferStatus = unsigned (*)(unsigned);
using PFNglDrawBuffer = void (*)(unsigned);
using PFNglReadBuffer = void (*)(unsigned);
using PFNglUniform2f = void (*)(int, float, float);
using PFNglDrawArrays = void (*)(unsigned, int, int);
using PFNglTexSubImage2D = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
using PFNglMultiDrawElements = void (*)(unsigned, const int*, unsigned, const void* const*, int);
using PFNglGenQueries = void (*)(int, unsigned*);
using PFNglQueryCounter = void (*)(unsigned, unsigned);
using PFNglGetQueryObjectiv = void (*)(unsigned, unsigned, int*);
using PFNglGetQueryObjectui64v = void (*)(unsigned, unsigned, unsigned long long*);
using PFNglGetBufferSubData = void (*)(unsigned, long long, long long, void*);

#define XS_GL_FUNCS(X)                                        \
  X(glCreateShader, PFNglCreateShader)                        \
  X(glShaderSource, PFNglShaderSource)                        \
  X(glCompileShader, PFNglCompileShader)                      \
  X(glGetShaderiv, PFNglGetShaderiv)                          \
  X(glGetShaderInfoLog, PFNglGetShaderInfoLog)                \
  X(glCreateProgram, PFNglCreateProgram)                      \
  X(glAttachShader, PFNglAttachShader)                        \
  X(glLinkProgram, PFNglLinkProgram)                          \
  X(glGetProgramiv, PFNglGetProgramiv)                        \
  X(glGetProgramInfoLog, PFNglGetProgramInfoLog)              \
  X(glDeleteShader, PFNglDeleteShader)                        \
  X(glBindAttribLocation, PFNglBindAttribLocation)            \
  X(glGenBuffers, PFNglGenBuffers)                            \
  X(glDeleteBuffers, PFNglDeleteBuffers)                      \
  X(glBindBuffer, PFNglBindBuffer)                            \
  X(glBufferData, PFNglBufferData)                            \
  X(glVertexAttribPointer, PFNglVertexAttribPointer)          \
  X(glEnableVertexAttribArray, PFNglEnableVertexAttribArray)  \
  X(glDisableVertexAttribArray, PFNglDisableVertexAttribArray) \
  X(glDrawElements, PFNglDrawElements)                        \
  X(glGenTextures, PFNglGenTextures)                          \
  X(glDeleteTextures, PFNglDeleteTextures)                    \
  X(glBindTexture, PFNglBindTexture)                          \
  X(glTexImage2D, PFNglTexImage2D)                            \
  X(glTexParameteri, PFNglTexParameteri)                      \
  X(glActiveTexture, PFNglActiveTexture)                      \
  X(glUseProgram, PFNglUseProgram)                            \
  X(glGetUniformLocation, PFNglGetUniformLocation)            \
  X(glUniformMatrix4fv, PFNglUniformMatrix4fv)                \
  X(glUniform1i, PFNglUniform1i)                              \
  X(glUniform3f, PFNglUniform3f)                              \
  X(glUniform4f, PFNglUniform4f)                              \
  X(glEnable, PFNglEnable)                                    \
  X(glDisable, PFNglDisable)                                  \
  X(glDepthFunc, PFNglDepthFunc)                              \
  X(glBlendFunc, PFNglBlendFunc)                              \
  X(glBlendFuncSeparate, PFNglBlendFuncSeparate)              \
  X(glUniform1f, PFNglUniform1f)                              \
  X(glDepthMask, PFNglDepthMask)                              \
  X(glPolygonOffset, PFNglPolygonOffset)                      \
  X(glReadPixels, PFNglReadPixels)                            \
  X(glGetIntegerv, PFNglGetIntegerv)                          \
  X(glClearColor, PFNglClearColor)                            \
  X(glClear, PFNglClear)                                      \
  X(glViewport, PFNglViewport)                                \
  X(glGetString, PFNglGetString)                              \
  X(glFrontFace, PFNglFrontFace)                              \
  X(glPolygonMode, PFNglPolygonMode)                          \
  X(glGetError, PFNglGetError)                    \
  X(glIsEnabled, PFNglIsEnabled)                              \
  X(glCopyTexSubImage2D, PFNglCopyTexSubImage2D)                \
  X(glDrawBuffer, PFNglDrawBuffer)                            \
  X(glReadBuffer, PFNglReadBuffer)                            \
  X(glUniform2f, PFNglUniform2f)                              \
  X(glDrawArrays, PFNglDrawArrays)                            \
  X(glTexSubImage2D, PFNglTexSubImage2D)                      \
  X(glMultiDrawElements, PFNglMultiDrawElements)              \
  X(glGetBufferSubData, PFNglGetBufferSubData)

#define XS_GRAB(name, type) static type pfn_##name = nullptr;
XS_GL_FUNCS(XS_GRAB)
#undef XS_GRAB
// GL 4.4's multi-bind, loaded separately: the core 3.3 path must still start
// when it is absent (then the world pass binds the 12 samplers one by one)
static PFNglBindTextures pfn_glBindTextures = nullptr;
// GL 3.0 VAO/FBO entry points are optional in the legacy build: a Windows 7 /
// Intel HD driver that exposes only OpenGL 2.x has no core VAO/FBO names. The
// legacy renderer then uses the immediate vertex-array path and disables
// post/camera/shadow FBOs. The full build requires these entry points.
using PFNglGenVertexArrays = void (*)(int, unsigned*);
using PFNglBindVertexArray = void (*)(unsigned);
using PFNglDeleteVertexArrays = void (*)(int, const unsigned*);
using PFNglGenFramebuffers = void (*)(int, unsigned*);
using PFNglBindFramebuffer = void (*)(unsigned, unsigned);
using PFNglFramebufferTexture2D = void (*)(unsigned, unsigned, unsigned, unsigned, int);
using PFNglCheckFramebufferStatus = unsigned (*)(unsigned);
static PFNglGenVertexArrays pfn_glGenVertexArrays = nullptr;
static PFNglBindVertexArray pfn_glBindVertexArray = nullptr;
static PFNglDeleteVertexArrays pfn_glDeleteVertexArrays = nullptr;
static PFNglGenFramebuffers pfn_glGenFramebuffers = nullptr;
static PFNglBindFramebuffer pfn_glBindFramebuffer = nullptr;
static PFNglFramebufferTexture2D pfn_glFramebufferTexture2D = nullptr;
static PFNglCheckFramebufferStatus pfn_glCheckFramebufferStatus = nullptr;
// The camera feed's depth target: the renderbuffer calls are core GL 3.0, but
// they are loaded apart (like the multi-bind above) so a bare GL 2.1 keeps
// starting; the camera pass then bails as the shadow pass does without FBOs
using PFNglGenRenderbuffers = void (*)(unsigned, unsigned*);
using PFNglBindRenderbuffer = void (*)(unsigned, unsigned);
using PFNglRenderbufferStorage = void (*)(unsigned, unsigned, int, int);
using PFNglFramebufferRenderbuffer = void (*)(unsigned, unsigned, unsigned, unsigned);
static PFNglGenRenderbuffers pfn_glGenRenderbuffers = nullptr;
static PFNglBindRenderbuffer pfn_glBindRenderbuffer = nullptr;
static PFNglRenderbufferStorage pfn_glRenderbufferStorage = nullptr;
static PFNglFramebufferRenderbuffer pfn_glFramebufferRenderbuffer = nullptr;
// GL 3.3 timer queries (the GPU side of the vprof budget), optional
static PFNglGenQueries pfn_glGenQueries = nullptr;
static PFNglQueryCounter pfn_glQueryCounter = nullptr;
static PFNglGetQueryObjectiv pfn_glGetQueryObjectiv = nullptr;
static PFNglGetQueryObjectui64v pfn_glGetQueryObjectui64v = nullptr;

// ---- shaders -----------------------------------------------------------
// vertex layout: aPos(3), aUV(2), aCol(4); uniform: uViewProj, uTex, uTint
static const char* kVertexShader120 =
    "attribute vec3 aPos;\n"
    "attribute vec2 aUV;\n"
    "attribute vec4 aCol;\n"
    "uniform mat4 uViewProj;\n"
    "varying vec2 vUV;\n"
    "varying vec4 vCol;\n"
    "void main() {\n"
    "  gl_Position = uViewProj * vec4(aPos, 1.0);\n"
    "  vUV = aUV; vCol = aCol;\n"
    "}\n";
static const char* kFragmentShader120 =
    "uniform sampler2D uTex;\n"
    "uniform vec3 uTint;\n"
    "uniform float uBlend;\n"
    "varying vec2 vUV;\n"
    "varying vec4 vCol;\n"
    "void main() {\n"
    "  vec4 t = texture2D(uTex, vUV);\n"
    "  gl_FragColor = vec4(t.rgb * vCol.rgb * uTint, uBlend > 0.5 ? t.a * vCol.a : 1.0);\n"
    "}\n";
static const char* kVertexShader330 =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos;\n"
    "layout(location=1) in vec2 aUV;\n"
    "layout(location=2) in vec4 aCol;\n"
    "uniform mat4 uViewProj;\n"
    "out vec2 vUV;\n"
    "out vec4 vCol;\n"
    "void main() {\n"
    "  gl_Position = uViewProj * vec4(aPos, 1.0);\n"
    "  vUV = aUV; vCol = aCol;\n"
    "}\n";
static const char* kFragmentShader330 =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "in vec4 vCol;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec3 uTint;\n"
    "uniform float uBlend;\n"
    "out vec4 FragColor;\n"
    "void main() {\n"
    "  vec4 t = texture(uTex, vUV);\n"
    "  FragColor = vec4(t.rgb * vCol.rgb * uTint, uBlend > 0.5 ? t.a * vCol.a : 1.0);\n"
    "}\n";

// lit world geometry: aPos(3), aUV(2), aCol(3), aLM(2); diffuse * lightmap
static const char* kLitVertex120 =
    "attribute vec3 aPos;\n"
    "attribute vec2 aUV;\n"
    "attribute vec3 aCol;\n"
    "attribute vec2 aLM;\n"
    "uniform mat4 uViewProj;\n"
    "varying vec2 vUV;\n"
    "varying vec3 vCol;\n"
    "varying vec2 vLM;\n"
    "varying vec3 vWorld;\n"
    "void main() {\n"
    "  gl_Position = uViewProj * vec4(aPos, 1.0);\n"
    "  vUV = aUV; vCol = aCol; vLM = aLM; vWorld = aPos;\n"
    "}\n";
static const char* kLitFragment120 =
    "uniform sampler2D uTex;\n"
    "uniform sampler2D uLM;\n"
    "uniform sampler2D uCookie;\n"
    "uniform vec4 uFlashPos;\n"
    "uniform vec4 uFlashDir;\n"
    "uniform float uToneScale;\n"
    "uniform vec3 uLitBlend;\n"
    "uniform vec4 uFlashCone;\n"
    "varying vec2 vUV;\n"
    "varying vec3 vCol;\n"
    "varying vec2 vLM;\n"
    "varying vec3 vWorld;\n"
    "uniform sampler2D uShadow;\n"
    "uniform vec2 uShadowTexel;\n"
    "float FlashShadow(vec2 uv, float depth) {\n"
    "  if (uFlashPos.w < 1.5) return 1.0;\n"
    "  float lit = 0.0;\n"
    "  for (int y = -1; y <= 1; y++)\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "      lit += (depth - 0.0025 <= texture2D(uShadow, uv + vec2(float(x), float(y)) * uShadowTexel).r) ? 1.0 : 0.0;\n"
    "  return mix(lit / 9.0, 1.0, uFlashCone.x);\n"
    "}\n"
    "vec3 Flashlight(vec3 world) {\n"
    "  vec3 dx = dFdx(world), dy = dFdy(world);\n"
    "  vec3 n = cross(dx, dy);\n"
    "  float nl = length(n);\n"
    "  if (uFlashPos.w < 0.5) return vec3(0.0);\n"
    "  vec3 d = world - uFlashPos.xyz;\n"
    "  float dist = max(length(d), 1.0);\n"
    "  vec3 L = d / dist;\n"
    "  vec3 f = uFlashDir.xyz;\n"
    "  float fz = dot(d, f);\n"
    "  if (fz <= 1.0) return vec3(0.0);\n"
    "  vec3 r = normalize(cross(f, abs(f.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));\n"
    "  vec3 u = cross(r, f);\n"
    "  vec2 uv = vec2(dot(d, r), dot(d, u)) / (fz * uFlashCone.w) * 0.5 + 0.5;\n"
    "  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return vec3(0.0);\n"
    "  vec3 cookie = uFlashCone.y > 0.5 ? texture2D(uCookie, vec2(uv.x, 1.0 - uv.y)).rgb\n"
    "                                      : vec3(smoothstep(0.5, 0.35, length(uv - 0.5)));\n"
    "  vec2 edge = smoothstep(vec2(0.0), vec2(0.04), uv) * smoothstep(vec2(1.0), vec2(0.96), uv);\n"
    "  cookie *= edge.x * edge.y;\n"
    "  cookie *= FlashShadow(uv, fz / uFlashDir.w);\n"
    "  float far2 = uFlashDir.w * uFlashDir.w;\n"
    "  float endFade = clamp((far2 - dist * dist) / (far2 * 0.4), 0.0, 1.0);\n"
    "  float atten = clamp(uFlashCone.z / dist, 0.0, 1.0) * endFade;\n"
    "  float ndl = nl > 1e-8 ? abs(dot(n / nl, L)) : 1.0;\n"
    "  return max(cookie * (atten * ndl), vec3(0.0));\n"
    "}\n"
    "void main() {\n"
    "  vec4 t = texture2D(uTex, vUV);\n"
    "  vec3 l = texture2D(uLM, vLM).rgb;\n"
    "  float a = 1.0;\n"
    "  if (uLitBlend.x > 0.5) { a = t.a * uLitBlend.y; if (a < 0.004) discard; }\n"
    "  else if (t.a < uLitBlend.z) discard;\n"
    "  gl_FragColor = vec4(t.rgb * (vCol * l * 2.0 + Flashlight(vWorld)) * uToneScale, a);\n"
    "}\n";
static const char* kLitVertex330 =
    "#version 330 core\n"
    "layout(location=0) in vec3 aPos;\n"
    "layout(location=1) in vec2 aUV;\n"
    "layout(location=2) in vec3 aCol;\n"
    "layout(location=3) in vec2 aLM;\n"
    "uniform mat4 uViewProj;\n"
    "out vec2 vUV;\n"
    "out vec3 vCol;\n"
    "out vec2 vLM;\n"
    "out vec3 vWorld;\n"
    "void main() {\n"
    "  gl_Position = uViewProj * vec4(aPos, 1.0);\n"
    "  vUV = aUV; vCol = aCol; vLM = aLM; vWorld = aPos;\n"
    "}\n";
static const char* kLitFragment330 =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "in vec3 vCol;\n"
    "in vec2 vLM;\n"
    "in vec3 vWorld;\n"
    "uniform sampler2D uTex;\n"
    "uniform sampler2D uLM;\n"
    "uniform sampler2D uCookie;\n"
    "uniform vec4 uFlashPos;\n"
    "uniform vec4 uFlashDir;\n"
    "uniform vec4 uFlashCone;\n"
    "out vec4 FragColor;\n"
    "uniform float uToneScale;\n"
    "uniform vec3 uLitBlend;\n"
    "uniform sampler2D uShadow;\n"
    "uniform vec2 uShadowTexel;\n"
    "float FlashShadow(vec2 uv, float depth) {\n"
    "  if (uFlashPos.w < 1.5) return 1.0;\n"
    "  float lit = 0.0;\n"
    "  for (int y = -1; y <= 1; y++)\n"
    "    for (int x = -1; x <= 1; x++)\n"
    "      lit += (depth - 0.0025 <= texture(uShadow, uv + vec2(float(x), float(y)) * uShadowTexel).r) ? 1.0 : 0.0;\n"
    "  return mix(lit / 9.0, 1.0, uFlashCone.x);\n"
    "}\n"
    "vec3 Flashlight(vec3 world) {\n"
    "  vec3 dx = dFdx(world), dy = dFdy(world);\n"
    "  vec3 n = cross(dx, dy);\n"
    "  float nl = length(n);\n"
    "  if (uFlashPos.w < 0.5) return vec3(0.0);\n"
    "  vec3 d = world - uFlashPos.xyz;\n"
    "  float dist = max(length(d), 1.0);\n"
    "  vec3 L = d / dist;\n"
    "  vec3 f = uFlashDir.xyz;\n"
    "  float fz = dot(d, f);\n"
    "  if (fz <= 1.0) return vec3(0.0);\n"
    "  vec3 r = normalize(cross(f, abs(f.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));\n"
    "  vec3 u = cross(r, f);\n"
    "  vec2 uv = vec2(dot(d, r), dot(d, u)) / (fz * uFlashCone.w) * 0.5 + 0.5;\n"
    "  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return vec3(0.0);\n"
    "  vec3 cookie = uFlashCone.y > 0.5 ? textureLod(uCookie, vec2(uv.x, 1.0 - uv.y), 0.0).rgb\n"
    "                                      : vec3(smoothstep(0.5, 0.35, length(uv - 0.5)));\n"
    "  vec2 edge = smoothstep(vec2(0.0), vec2(0.04), uv) * smoothstep(vec2(1.0), vec2(0.96), uv);\n"
    "  cookie *= edge.x * edge.y;\n"
    "  cookie *= FlashShadow(uv, fz / uFlashDir.w);\n"
    "  float far2 = uFlashDir.w * uFlashDir.w;\n"
    "  float endFade = clamp((far2 - dist * dist) / (far2 * 0.4), 0.0, 1.0);\n"
    "  float atten = clamp(uFlashCone.z / dist, 0.0, 1.0) * endFade;\n"
    "  float ndl = nl > 1e-8 ? abs(dot(n / nl, L)) : 1.0;\n"
    "  return max(cookie * (atten * ndl), vec3(0.0));\n"
    "}\n"
    "void main() {\n"
    "  vec4 t = texture(uTex, vUV);\n"
    "  vec3 l = texture(uLM, vLM).rgb;\n"
    "  float a = 1.0;\n"
    "  if (uLitBlend.x > 0.5) { a = t.a * uLitBlend.y; if (a < 0.004) discard; }\n"
    "  else if (t.a < uLitBlend.z) discard;\n"
    "  FragColor = vec4(t.rgb * (vCol * l * 2.0 + Flashlight(vWorld)) * uToneScale, a);\n"
    "}\n";

// the world surfaces (WorldMeshLayout): the GLSL 330 form of src/rhi/shaders/world.vert/.frag
static const char* kWorldVertex330 = R"GLSL(#version 330 core
// SPDX-License-Identifier: MIT OR Apache-2.0
// The world's surfaces (WorldMeshLayout): the lit inputs plus the surface
// normal, the tangent basis, the bumped lightmaps' atlas step and the
// WorldVertexTransition blend.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec3 aCol;
layout(location = 3) in vec2 aLM;
layout(location = 4) in vec3 aNrm;
layout(location = 5) in vec3 aTanS;
layout(location = 6) in vec3 aTanT;
layout(location = 7) in vec2 aExtra;  // x: bump lightmap step, y: blend alpha

uniform mat4 uViewProj;
uniform vec4 uFlashPos;
uniform vec4 uFlashDir;
uniform vec4 uFlashCone;
uniform vec4 uTone;
uniform vec4 uEye;
uniform vec4 uEnvTint;
uniform vec4 uFlags;


out vec2 vUV;
out vec3 vCol;
out vec2 vLM;
out vec3 vWorld;
out vec3 vNrm;
out vec3 vTanS;
out vec3 vTanT;
out vec2 vExtra;

void main() {
  vec4 p = uViewProj * vec4(aPos, 1.0);
  gl_Position = p;
  vUV = aUV;
  vCol = aCol;
  vLM = aLM;
  vWorld = aPos;
  vNrm = aNrm;
  vTanS = aTanS;
  vTanT = aTanT;
  vExtra = aExtra;
}
)GLSL";
static const char* kWorldFragment330 = R"GLSL(#version 330 core
// SPDX-License-Identifier: MIT OR Apache-2.0
// The world's LightmappedGeneric / WorldVertexTransition model (the SDK's
// lightmappedgeneric_ps2_3_x, сверено, код свой):
//  - $basetexture2 blended in by the vertex alpha (WorldVertexTransition);
//  - $bumpmap: the tangent-space normal weights the three bump lightmaps
//    (SURF_BUMPLIGHT faces) by saturate(dot(n, bumpBasis[i]))^2 over their sum;
//  - $envmap: the cubemap along the reflection of the eye vector about the
//    bumped world normal, times $envmaptint and the mask ($envmapmask, 1 - base
//    alpha for $basealphaenvmapmask, the normal map's alpha for
//    $normalmapalphaenvmapmask), added to the diffuse result.
in vec2 vUV;
in vec3 vCol;
in vec2 vLM;
in vec3 vWorld;
in vec3 vNrm;
in vec3 vTanS;
in vec3 vTanT;
in vec2 vExtra;

uniform mat4 uViewProj;
uniform vec4 uFlashPos;
uniform vec4 uFlashDir;
uniform vec4 uFlashCone;
uniform vec4 uTone;
uniform vec4 uEye;
uniform vec4 uEnvTint;  // rgb $envmaptint (or $phongtint when no envmap)
uniform vec4 uFlags;
uniform vec4 uDetail;
uniform vec4 uExtra;
uniform vec4 uWater1;
uniform vec4 uWater2;
uniform vec4 uFog;  // x fogstart, y fogend, z fogmaxdensity (the color rides
                    // uWater2.rgb, the on-flag uWater2.a, like the Vulkan push)


uniform sampler2D uTex;
uniform sampler2D uLM;
uniform sampler2D uCookie;
uniform sampler2D uShadow;
uniform sampler2D uTex2;
uniform sampler2D uBump;
uniform sampler2D uEnv;
uniform sampler2D uMask;
uniform sampler2D uBump2;
uniform sampler2D uDetailTex;
uniform sampler2D uSelfIllum;  // the self-illumination mask (r)
uniform sampler2D uRefract;    // the frame behind the water
uniform sampler2D uOverlay;    // UnlitTwoTexture's $texture2

layout(location = 0) out vec4 outColor;

const vec3 kBasis0 = vec3(0.81649661, 0.0, 0.57735026);
const vec3 kBasis1 = vec3(-0.40824834, 0.70710677, 0.57735026);
const vec3 kBasis2 = vec3(-0.40824822, -0.70710683, 0.57735026);

// a direction to the octahedral map's uv (the cubemap flattened at load)
vec2 OctUV(vec3 d) {
  d /= max(abs(d.x) + abs(d.y) + abs(d.z), 1e-6);
  vec2 p = d.xy;
  if (d.z < 0.0) p = (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
  return p * 0.5 + 0.5;
}

// the flashlight's shadow: 3 x 3 PCF of the depth pass (uv in the frustum's
// 0..1 square; the Vulkan target is upside down against OpenGL's)
uniform vec2 uShadowTexel;
float FlashShadow(vec2 uv, float depth) {
  if (uFlashPos.w < 1.5) return 1.0;
  float lit = 0.0;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++)
      lit += (depth - 0.0025 <= texture(uShadow, uv + vec2(float(x), float(y)) * uShadowTexel).r) ? 1.0 : 0.0;
  return mix(lit / 9.0, 1.0, uFlashCone.x);
}



// the flashlight (Source's projected texture effects/flashlight001): the point
// projected through the light's frustum picks the cookie texel, light falls
// as saturate(linear / distance) and fades out between 60 % and 100 % of the
// far distance (squared, as Source), times N.L (the face normal from the screen
// derivatives of the world position)
vec3 Flashlight(vec3 world) {
  // the face normal first: screen derivatives are undefined inside the branches
  // below (the frustum test differs between neighbouring pixels), which made
  // NaN black pixels along the frustum's square edge
  vec3 dx = dFdx(world), dy = dFdy(world);
  vec3 n = cross(dx, dy);
  float nl = length(n);
  if (uFlashPos.w < 0.5) return vec3(0.0);
  vec3 d = world - uFlashPos.xyz;
  float dist = max(length(d), 1.0);
  vec3 L = d / dist;
  vec3 f = uFlashDir.xyz;
  float fz = dot(d, f);
  if (fz <= 1.0) return vec3(0.0);
  vec3 r = normalize(cross(f, abs(f.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
  vec3 u = cross(r, f);
  vec2 uv = vec2(dot(d, r), dot(d, u)) / (fz * uFlashCone.w) * 0.5 + 0.5;
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return vec3(0.0);
  vec3 cookie = uFlashCone.y > 0.5 ? textureLod(uCookie, vec2(uv.x, 1.0 - uv.y), 0.0).rgb
                                      : vec3(smoothstep(0.5, 0.35, length(uv - 0.5)));
  // the cookie is clamped at its border (no wrap-around texels) and the light
  // fades out over the outer 4 % of the frustum: no square outline on bright walls
  vec2 edge = smoothstep(vec2(0.0), vec2(0.04), uv) * smoothstep(vec2(1.0), vec2(0.96), uv);
  cookie *= edge.x * edge.y;
  cookie *= FlashShadow(uv, fz / uFlashDir.w);
  float far2 = uFlashDir.w * uFlashDir.w;
  float endFade = clamp((far2 - dist * dist) / (far2 * 0.4), 0.0, 1.0);
  float atten = clamp(uFlashCone.z / dist, 0.0, 1.0) * endFade;
  float ndl = nl > 1e-8 ? abs(dot(n / nl, L)) : 1.0;
  return max(cookie * (atten * ndl), vec3(0.0));
}

// TextureCombine of the SDK's common_ps_fxc.h ($detailblendmode)
vec4 TextureCombine(vec4 b, vec4 d, int mode, float f) {
  if (mode == 0) b.rgb *= mix(vec3(1.0), 2.0 * d.rgb, f);
  else if (mode == 1) b.rgb += f * d.rgb;
  else if (mode == 2) b.rgb = mix(b.rgb, d.rgb, f * d.a);
  else if (mode == 3) b = mix(b, d, f);
  else if (mode == 4) { b.rgb = mix(b.rgb, d.rgb, f * (1.0 - b.a)); b.a = d.a; }
  else if (mode == 8) b = mix(b, b * d, f);
  return b;
}

// Godot's scene_forward_lights_inc.glsl GGX terms (MIT), rewritten for the
// Source phong lobe: D_GGX / V_GGX / Schlick. XSource uses the flashlight as
// the direct light here; the low-poly Lambert lightmap stays the diffuse term.
float D_GGX(float NoH, float roughness) {
  float a = NoH * roughness;
  float k = roughness / max(1.0 - NoH * NoH + a * a, 1e-5);
  return k * k * 0.31830988618;
}
float V_GGX(float NoL, float NoV, float roughness) {
  return 0.5 / max(mix(2.0 * NoL * NoV, NoL + NoV, roughness), 1e-5);
}
float Schlick5(float u) {
  float m = 1.0 - u;
  float m2 = m * m;
  return m2 * m2 * m;
}

// the Water shader (water_ps2x_helper, сверено, код свой): the normal is the
// mean of three samples of $normalmap (scrolled), it bends the refraction
// ($refractamount) and the reflection; the refraction is fogged toward
// $fogcolor, then lerp(refraction, reflection, pow(1 - N.V, 5)). The
// reflection is the cubemap (the planar reflection pass is not drawn).
vec4 Water() {
  vec3 n0 = texture(uBump, vUV).rgb, n1 = texture(uBump, vUV + uWater1.xy).rgb,
       n2 = texture(uBump, vUV + uWater1.zw).rgb;
  vec3 n = normalize((n0 + n1 + n2) * (2.0 / 3.0) - 1.0);
  vec2 suv = gl_FragCoord.xy / abs(uWater2.zw);
  if (uWater2.w < 0.0) suv.y = 1.0 - suv.y;
  vec3 refr = texture(uRefract, clamp(suv + n.xy * uWater2.x * 0.1, vec2(0.001), vec2(0.999))).rgb;
  refr = mix(refr, uExtra.rgb * uTone.x, 0.45);
  vec3 N = normalize(vTanS * n.x + vTanT * n.y + vNrm * n.z);
  vec3 E = uEye.xyz - vWorld;
  float ndv = clamp(dot(N, normalize(E)), 0.0, 1.0);
  float fres = pow(1.0 - ndv, 5.0);
  vec3 R = 2.0 * N * dot(N, E) - E;
  vec3 refl = texture(uEnv, OctUV(R)).rgb * uEnvTint.rgb * uWater2.y * uTone.x;
  // The water is drawn in the translucent pass; keep its alpha available to
  // the backend blend state instead of forcing an opaque depth-writing surface.
  return vec4(mix(refr, refl, fres), uTone.z);
}

void main() {
  if (uExtra.w > 0.5) {
    outColor = Water();
    return;
  }
  vec4 t = texture(uTex, vUV);
  float blend = clamp(vExtra.y, 0.0, 1.0);
  bool base2 = mod(uFlags.x, 2.0) > 0.5;
  if (base2) t = mix(t, texture(uTex2, vUV), blend);
  // UnlitTwoTexture's $texture2 (unlittwotexture_ps2_3_x: base * base2 *
  // modulation): the scanline of the Combine monitor rides its TextureScroll
  // proxy's offset (water1.x, driven over water1.y so not to grow the push
  // block); outside a monitor the flag is down and the sampler unused
  if (uWater1.y > 0.5) t.rgb *= texture(uOverlay, vec2(vUV.x, fract(vUV.y - uWater1.x))).rgb;
  if (uDetail.z >= 0.0) t = TextureCombine(t, texture(uDetailTex, vUV * uDetail.x), int(uDetail.z + 0.5), uDetail.y);
  vec3 n = vec3(0.0, 0.0, 1.0);
  float nA = 1.0;
  if (uFlags.y > 0.5) {
    vec4 nb = texture(uBump, vUV);
    if (uFlags.x > 1.5) nb = mix(nb, texture(uBump2, vUV), blend);  // $bumpmap2 blends like the base
    n = normalize(nb.rgb * 2.0 - 1.0);
    nA = nb.a;
  }
  vec3 light;
  if (uFlags.y > 0.5 && uFlags.z > 0.5) {
    float s = vExtra.x;
    vec3 l1 = texture(uLM, vLM + vec2(s, 0.0)).rgb;
    vec3 l2 = texture(uLM, vLM + vec2(2.0 * s, 0.0)).rgb;
    vec3 l3 = texture(uLM, vLM + vec2(3.0 * s, 0.0)).rgb;
    vec3 dp = clamp(vec3(dot(n, kBasis0), dot(n, kBasis1), dot(n, kBasis2)), 0.0, 1.0);
    dp *= dp;
    light = (dp.x * l1 + dp.y * l2 + dp.z * l3) / max(dp.x + dp.y + dp.z, 1e-4);
  } else {
    light = texture(uLM, vLM).rgb;
  }
  float a = 1.0;
  if (uTone.y > 0.5) {
    a = t.a * uTone.z;
    if (a < 0.004) discard;
  } else if (t.a < uTone.w) {
    discard;
  }
  vec3 col = t.rgb * (vCol * light * 2.0 + Flashlight(vWorld));
  // $selfillum: lerp(lit, $selfillumtint * albedo, the mask)
  if (uDetail.w > 0.5) col = mix(col, uExtra.rgb * t.rgb, texture(uSelfIllum, vUV).r);
  if (uFlags.w > 0.5) {
    vec3 N = normalize(vTanS * n.x + vTanT * n.y + vNrm * n.z);
    vec3 E = uEye.xyz - vWorld;
    vec3 R = 2.0 * N * dot(N, E) - E;  // CalcReflectionVectorUnnormalized
    vec3 spec = texture(uEnv, OctUV(R)).rgb;
    bool bumpMask = uEye.w >= 5.0;
    float saturation = uEye.w - (bumpMask ? 10.0 : 0.0);
    spec *= bumpMask ? vec3(nA) : texture(uMask, vUV).rgb;
    spec *= uEnvTint.rgb;
    // $envmapcontrast and $envmapsaturation (the shader's non-fancy-blend path)
    spec = mix(spec, spec * spec, uEnvTint.w);
    spec = mix(vec3(dot(spec, vec3(0.299, 0.587, 0.114))), spec, saturation);
    col += spec;
  }
  // Source $phong: the flashlight is the direct light, a GGX lobe with the
  // roughness from $phongexponent. $basemapalphaphongmask scales it by base alpha.
  if (uWater1.z > 0.5) {
    vec3 N = normalize(vTanS * n.x + vTanT * n.y + vNrm * n.z);
    vec3 V = normalize(uEye.xyz - vWorld);
    vec3 L = normalize(uFlashPos.xyz - vWorld);
    vec3 H = normalize(L + V);
    float NoL = clamp(dot(N, L), 0.0, 1.0);
    float NoV = clamp(dot(N, V), 1e-3, 1.0);
    float NoH = clamp(dot(N, H), 0.0, 1.0);
    float rough = clamp(sqrt(2.0 / (max(uWater1.z, 1.0) + 2.0)), 0.03, 1.0);
    float boost = abs(uWater1.w);
    float mask = uWater1.w < 0.0 ? t.a : 1.0;
    vec3 lightCol = Flashlight(vWorld);
    vec3 f0 = uEnvTint.rgb * (0.04 + 0.96 * Schlick5(NoV)) * boost * mask;
    col += f0 * (D_GGX(NoH, rough) * V_GGX(NoL, NoV, rough) * lightCol * 4.0);
  }
  // the world's range fog (env_fog_controller): same as the Vulkan world.frag
  if (uWater2.w > 0.5) {
    float d = length(uEye.xyz - vWorld);
    float amt = min(uFog.z, clamp((d - uFog.x) / (uFog.y - uFog.x), 0.0, 1.0));
    col = mix(col, uWater2.rgb, amt * amt);
  }
  outColor = vec4(col * uTone.x, a);
}
)GLSL";

// 2D UI: aPos(2) aUV(2) aCol(4) in window pixels; texel times the rgba vertex
// colour, blended (BG_NORMAL) or additive (BG_ADDITIVE) by the draw's state.
// uCutout = 1 (no blending available) keeps only the solid texels
static const char* kUiVertex120 =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "attribute vec4 aCol;\n"
    "uniform mat4 uViewProj;\n"
    "varying vec2 vUV;\n"
    "varying vec4 vCol;\n"
    "void main() {\n"
    "  gl_Position = uViewProj * vec4(aPos, 0.0, 1.0);\n"
    "  vUV = aUV; vCol = aCol;\n"
    "}\n";
static const char* kUiFragment120 =
    "uniform sampler2D uTex;\n"
    "uniform float uCutout;\n"
    "varying vec2 vUV;\n"
    "varying vec4 vCol;\n"
    "void main() {\n"
    "  vec4 t = texture2D(uTex, vUV);\n"
    "  if (vCol.a < 0.0) { float th = -vCol.a;\n"
    "    gl_FragColor = vec4(max(t.rgb - vec3(th), vec3(0.0)) / max(1.0 - th, 0.05) * vCol.rgb, 1.0); return; }\n"
    "  float a = t.a * vCol.a;\n"
    "  if (uCutout > 0.5) { if (a < 0.35) discard; a = 1.0; }\n"
    "  gl_FragColor = vec4(t.rgb * vCol.rgb, a);\n"
    "}\n";
static const char* kUiVertex330 =
    "#version 330 core\n"
    "layout(location=0) in vec2 aPos;\n"
    "layout(location=1) in vec2 aUV;\n"
    "layout(location=2) in vec4 aCol;\n"
    "uniform mat4 uViewProj;\n"
    "out vec2 vUV;\n"
    "out vec4 vCol;\n"
    "void main() {\n"
    "  gl_Position = uViewProj * vec4(aPos, 0.0, 1.0);\n"
    "  vUV = aUV; vCol = aCol;\n"
    "}\n";
static const char* kUiFragment330 =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "in vec4 vCol;\n"
    "uniform sampler2D uTex;\n"
    "uniform float uCutout;\n"
    "out vec4 FragColor;\n"
    "void main() {\n"
    "  vec4 t = texture(uTex, vUV);\n"
    "  if (vCol.a < 0.0) { float th = -vCol.a;\n"
    "    FragColor = vec4(max(t.rgb - vec3(th), vec3(0.0)) / max(1.0 - th, 0.05) * vCol.rgb, 1.0); return; }\n"
    "  float a = t.a * vCol.a;\n"
    "  if (uCutout > 0.5) { if (a < 0.35) discard; a = 1.0; }\n"
    "  FragColor = vec4(t.rgb * vCol.rgb, a);\n"
    "}\n";

// the flashlight's depth pass: the linear distance along the light's axis
static const char* kShadowFragment120 =
    "uniform sampler2D uTex;\n"
    "uniform vec4 uFlashPos;\n"
    "uniform vec4 uFlashDir;\n"
    "varying vec2 vUV;\n"
    "varying vec3 vWorld;\n"
    "void main() {\n"
    "  if (texture2D(uTex, vUV).a < 0.5) discard;\n"
    "  gl_FragDepth = clamp(dot(vWorld - uFlashPos.xyz, uFlashDir.xyz) / uFlashDir.w, 0.0, 1.0);\n"
    "}\n";
// the post process (GLSL 330 forms of src/rhi/shaders/post*.{vert,frag}; keep
// them in step): the full-screen triangle and Source's bloom downsample, blur
// and add (see post_downsample.frag for the facts)
static const char* kPostVertex330 = R"GLSL(#version 330 core
out vec2 vUV;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vUV = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";
static const char* kPostDownsample330 = R"GLSL(#version 330 core
in vec2 vUV;
uniform vec4 uTaps01;
uniform vec4 uTaps23;
uniform vec4 uBloomTint;
uniform sampler2D uTex;
out vec4 outColor;
vec3 Shape(vec2 uv, inout float lum) {
  vec3 p = texture(uTex, uv).rgb;
  lum += dot(pow(p, vec3(2.2)), vec3(0.2125, 0.7154, 0.0721));
  return pow(p, vec3(uBloomTint.w)) * dot(p, uBloomTint.rgb);
}
void main() {
  float lum = 0.0;
  vec3 s = Shape(vUV + uTaps01.xy, lum) + Shape(vUV + uTaps01.zw, lum) +
           Shape(vUV + uTaps23.xy, lum) + Shape(vUV + uTaps23.zw, lum);
  outColor = vec4(s * 0.25, pow(clamp(lum * 0.25, 0.0, 1.0), 1.0 / 2.2));
}
)GLSL";
static const char* kPostBlur330 = R"GLSL(#version 330 core
in vec2 vUV;
uniform vec4 uDir;
uniform vec4 uScale;
uniform sampler2D uTex;
out vec4 outColor;
const float kOff[6] = float[6](1.3366, 3.4295, 5.4264, 7.4359, 9.4436, 11.4401);
const float kW[6] = float[6](0.2185, 0.0821, 0.0461, 0.0262, 0.0162, 0.0102);
void main() {
  vec4 c = texture(uTex, vUV) * 0.2013;
  for (int i = 0; i < 6; i++) {
    vec2 o = uDir.xy * kOff[i];
    c += (texture(uTex, vUV + o) + texture(uTex, vUV - o)) * kW[i];
  }
  outColor = vec4(c.rgb * uScale.rgb, c.a);
}
)GLSL";
static const char* kPostAdd330 = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uTex;
out vec4 outColor;
void main() { outColor = vec4(texture(uTex, vUV).rgb, 0.0); }
)GLSL";
// Camera-only temporal AA. The current depth is reconstructed into world space
// with the inverse view-projection, reprojected by the previous frame's VP and
// compared with the history; a 3x3 current-neighbourhood clamp suppresses the
// ghosting of moving props. No motion vectors yet (viewmodel/particles ghost a
// little), the world and the camera motion are stable.
static const char* kTaa330 = R"GLSL(#version 330 core
in vec2 vUV;
uniform mat4 uInvVP;
uniform mat4 uPrevVP;
uniform vec4 uParams;      // x history weight, y clamp scale, z reset
uniform vec4 uJitter;      // xy current pixels, zw previous pixels
uniform vec2 uTexel;
uniform sampler2D uColor;
uniform sampler2D uDepth;
uniform sampler2D uHistory;
out vec4 outColor;
vec3 World(vec2 uv, float d) {
  vec4 c = vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
  vec4 w = uInvVP * c;
  return w.xyz / w.w;
}
void main() {
  vec3 cur = texture(uColor, vUV).rgb;
  float d = texture(uDepth, vUV).r;
  vec3 mn = cur, mx = cur;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++) {
      vec3 s = texture(uColor, vUV + vec2(x, y) * uTexel).rgb;
      mn = min(mn, s); mx = max(mx, s);
    }
  vec3 mid = (mn + mx) * 0.5, ext = (mx - mn) * max(0.5, uParams.y);
  mn = mid - ext; mx = mid + ext;
  vec2 prevUV = vUV;
  bool valid = true;
  // A far/sky pixel has no usable world position. Keep its history in screen
  // space: rejecting it made the sky and silhouette edges jitter every frame
  // (the history was never accumulated there).
  if (d < 0.99999) {
    vec3 w = World(vUV, d);
    vec4 pc = uPrevVP * vec4(w, 1.0);
    if (pc.w > 1e-6) prevUV = pc.xy / pc.w * 0.5 + 0.5;
    else valid = false;
    prevUV += (uJitter.zw - uJitter.xy) * uTexel;
    valid = valid && prevUV.x > 0.0 && prevUV.x < 1.0 && prevUV.y > 0.0 && prevUV.y < 1.0;
  }
  vec3 hist = texture(uHistory, prevUV).rgb;
  hist = clamp(hist, mn, mx);
  float wt = valid ? clamp(uParams.x, 0.0, 0.98) : 0.0;
  if (uParams.z > 0.5) wt = 0.0;
  outColor = vec4(mix(cur, hist, wt), 1.0);
}
)GLSL";

static const char* kShadowFragment330 =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "in vec3 vCol;\n"
    "in vec2 vLM;\n"
    "in vec3 vWorld;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uFlashPos;\n"
    "uniform vec4 uFlashDir;\n"
    "out vec4 FragColor;\n"
    "void main() {\n"
    "  if (texture(uTex, vUV).a < 0.5) discard;\n"
    "  gl_FragDepth = clamp(dot(vWorld - uFlashPos.xyz, uFlashDir.xyz) / uFlashDir.w, 0.0, 1.0);\n"
    "  FragColor = vec4(1.0);\n"
    "}\n";

struct MeshRec {
  unsigned vbo = 0, ibo = 0;
  unsigned vao = 0;   // the world-layout vertex array (GL core), built lazily
  // the lit layout's (pos/uv/col/lm) vertex arrays: one for the world meshes
  // (the lit part of the world vertex) and one for the 9-float prop meshes
  unsigned vaoLitWorld = 0, vaoLit = 0;
  int indexCount = 0;
  uint64_t bytes = 0;  // the Rust memory component's accounting
};
struct TexRec {
  unsigned id = 0;
  bool hasTransparency = false;
  int levels = 1;  // > 1: a mip chain, filtered by SetTextureFiltering
  int w = 0, h = 0;  // the RGBA8 size (0: another format: no UpdateTexture)
  uint64_t bytes = 0;
};

} // namespace

class GlRenderer : public IRenderer {
 public:
  bool Init(void* (*procLoader)(const char*), int& outMajor, int& outMinor) override {
#define XS_LOAD(name, type) pfn_##name = (type)procLoader(#name);
    XS_GL_FUNCS(XS_LOAD)
#undef XS_LOAD
#define XS_CHECK(name, type)                     \
  if (!pfn_##name) {                             \
    std::fprintf(stderr, "[gl] missing func: %s\n", #name); \
    return false;                                \
  }
    XS_GL_FUNCS(XS_CHECK)
#undef XS_CHECK
    pfn_glBindTextures = (PFNglBindTextures)procLoader("glBindTextures");
    pfn_glGenVertexArrays = (PFNglGenVertexArrays)procLoader("glGenVertexArrays");
    pfn_glBindVertexArray = (PFNglBindVertexArray)procLoader("glBindVertexArray");
    pfn_glDeleteVertexArrays = (PFNglDeleteVertexArrays)procLoader("glDeleteVertexArrays");
    pfn_glGenFramebuffers = (PFNglGenFramebuffers)procLoader("glGenFramebuffers");
    if (!pfn_glGenFramebuffers) pfn_glGenFramebuffers = (PFNglGenFramebuffers)procLoader("glGenFramebuffersEXT");
    pfn_glBindFramebuffer = (PFNglBindFramebuffer)procLoader("glBindFramebuffer");
    if (!pfn_glBindFramebuffer) pfn_glBindFramebuffer = (PFNglBindFramebuffer)procLoader("glBindFramebufferEXT");
    pfn_glFramebufferTexture2D = (PFNglFramebufferTexture2D)procLoader("glFramebufferTexture2D");
    if (!pfn_glFramebufferTexture2D) pfn_glFramebufferTexture2D = (PFNglFramebufferTexture2D)procLoader("glFramebufferTexture2DEXT");
    pfn_glCheckFramebufferStatus = (PFNglCheckFramebufferStatus)procLoader("glCheckFramebufferStatus");
    if (!pfn_glCheckFramebufferStatus) pfn_glCheckFramebufferStatus = (PFNglCheckFramebufferStatus)procLoader("glCheckFramebufferStatusEXT");
    pfn_glGenRenderbuffers = (PFNglGenRenderbuffers)procLoader("glGenRenderbuffers");
    pfn_glBindRenderbuffer = (PFNglBindRenderbuffer)procLoader("glBindRenderbuffer");
    pfn_glRenderbufferStorage = (PFNglRenderbufferStorage)procLoader("glRenderbufferStorage");
    pfn_glFramebufferRenderbuffer = (PFNglFramebufferRenderbuffer)procLoader("glFramebufferRenderbuffer");
    pfn_glGenQueries = (PFNglGenQueries)procLoader("glGenQueries");
    pfn_glQueryCounter = (PFNglQueryCounter)procLoader("glQueryCounter");
    pfn_glGetQueryObjectiv = (PFNglGetQueryObjectiv)procLoader("glGetQueryObjectiv");
    pfn_glGetQueryObjectui64v = (PFNglGetQueryObjectui64v)procLoader("glGetQueryObjectui64v");

    const unsigned char* vstr = pfn_glGetString(0x1F02 /*GL_VERSION*/);
    const char* v = vstr ? (const char*)vstr : "";
    outMajor = v[0] >= '0' && v[0] <= '9' ? (v[0] - '0') : 0;
    outMinor = (v[1] == '.' && v[2] >= '0' && v[2] <= '9') ? (v[2] - '0') : 0;
    const unsigned char* vendorStr = pfn_glGetString(0x1F00 /*GL_VENDOR*/);
    const unsigned char* deviceStr = pfn_glGetString(0x1F01 /*GL_RENDERER*/);
    std::printf("[gl] vendor: %s\n[gl] device: %s\n",
                vendorStr ? (const char*)vendorStr : "unknown",
                deviceStr ? (const char*)deviceStr : "unknown");
    if (outMajor < 2) {
      std::fprintf(stderr, "[gl] GL 2.0 required, got: %s\n", v);
      return false;
    }
    const bool legacy = xs::build::kLegacy;
    if (!legacy && (outMajor < 3 || (outMajor == 3 && outMinor < 3))) {
      std::fprintf(stderr, "[gl] the full build needs OpenGL 3.3+, got: %s\n", v);
      std::fprintf(stderr, "[gl] use the legacy build (waf --legacy) on OpenGL 2.x hardware\n");
      return false;
    }
    // the full build keeps its core path; the legacy build is the OpenGL 2.0
    // version (GLSL 1.10 shaders, no VAOs/FBOs required)
    coreProfile_ = outMajor >= 3 && !legacy;
    if (!legacy) {
      // the full renderer is the modern path: its vertex arrays and offscreen
      // targets are not optional. Old drivers get the legacy build instead.
      if (!pfn_glGenVertexArrays || !pfn_glBindVertexArray || !pfn_glDeleteVertexArrays ||
          !pfn_glGenFramebuffers || !pfn_glBindFramebuffer || !pfn_glFramebufferTexture2D ||
          !pfn_glCheckFramebufferStatus || !pfn_glGenRenderbuffers ||
          !pfn_glBindRenderbuffer || !pfn_glRenderbufferStorage ||
          !pfn_glFramebufferRenderbuffer) {
        std::fprintf(stderr,
                     "[gl] the full build needs the OpenGL 3.x vertex-array and framebuffer "
                     "functions; use the legacy build on this driver\n");
        return false;
      }
    }
    // core profile requires a bound VAO for attrib state; create a shared
    // one (P3: all geometry flows through the same attrib layout anyway)
    if (coreProfile_ && pfn_glGenVertexArrays && pfn_glBindVertexArray) {
      pfn_glGenVertexArrays(1, &defaultVao_);
      pfn_glBindVertexArray(defaultVao_);
    }

    pfn_glDisable(GL_CULL_FACE); // P2: face winding not fully normalized yet
    pfn_glEnable(GL_DEPTH_TEST);
    pfn_glDepthFunc(GL_LEQUAL);
    // the context creation may leave a stale flag on the error queue: fetch
    // it before judging the blend call below
    {
      int a = 0;  // GL 4.6 / EXT_texture_filter_anisotropic; an error otherwise
      for (int i = 0; i < 8 && pfn_glGetError() != 0; i++) {}  // stale flags of the context creation
      pfn_glGetIntegerv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &a);
      maxAniso_ = pfn_glGetError() == 0 ? a : 0;
    }
    unsigned stale = pfn_glGetError();
    if (stale) std::fprintf(stderr, "[gl] stale context error 0x%X\n", stale);
    // Blending stays on for the whole frame: an opaque draw with alpha 1
    // blends as src*1 + dst*0 (identical to no blending), so the toggle-free
    // state avoids per-draw Enable/Disable toggles. The enable itself happens
    // after the texture/program setup: on this driver (NVIDIA 580/GLX) an
    // early glEnable(GL_BLEND) reports INVALID_OPERATION.

    checkerTex_ = MakeCheckerTexture();
    defaultTexHandle_ = nextTexHandle_++;
    textures_[defaultTexHandle_] = checkerTex_;

    // primary shader program: 330 core when available, 120 fallback
    program_ = coreProfile_ ? CompileProgram(true) : 0u;
    if (program_) {
      coreShaders_ = true;
    } else {
      program_ = CompileProgram(false);
    }
    if (!program_) {
      std::fprintf(stderr, "[gl] no working shader program\n");
      return false;
    }
    locViewProj_ = pfn_glGetUniformLocation(program_, "uViewProj");
    locTex_ = pfn_glGetUniformLocation(program_, "uTex");
    locTint_ = pfn_glGetUniformLocation(program_, "uTint");
    locBlend_ = pfn_glGetUniformLocation(program_, "uBlend");
    litProgram_ = CompileProgramFrom(
        coreShaders_, coreShaders_ ? kLitVertex330 : kLitVertex120,
        coreShaders_ ? kLitFragment330 : kLitFragment120,
        {"aPos", "aUV", "aCol", "aLM"});
    if (litProgram_) {
      locLitViewProj_ = pfn_glGetUniformLocation(litProgram_, "uViewProj");
      locLitTex_ = pfn_glGetUniformLocation(litProgram_, "uTex");
      locLitLM_ = pfn_glGetUniformLocation(litProgram_, "uLM");
      locFlashPos_ = pfn_glGetUniformLocation(litProgram_, "uFlashPos");
      locFlashDir_ = pfn_glGetUniformLocation(litProgram_, "uFlashDir");
      locFlashCone_ = pfn_glGetUniformLocation(litProgram_, "uFlashCone");
      locCookie_ = pfn_glGetUniformLocation(litProgram_, "uCookie");
      locShadow_ = pfn_glGetUniformLocation(litProgram_, "uShadow");
      locShadowTexel_ = pfn_glGetUniformLocation(litProgram_, "uShadowTexel");
      locTone_ = pfn_glGetUniformLocation(litProgram_, "uToneScale");
      locLitBlend_ = pfn_glGetUniformLocation(litProgram_, "uLitBlend");
      locFog_ = pfn_glGetUniformLocation(litProgram_, "uFog");
      locFogColor_ = pfn_glGetUniformLocation(litProgram_, "uFogColor");
      locEye_ = pfn_glGetUniformLocation(litProgram_, "uEye");
      shadowProgram_ = CompileProgramFrom(
          coreShaders_, coreShaders_ ? kLitVertex330 : kLitVertex120,
          coreShaders_ ? kShadowFragment330 : kShadowFragment120, {"aPos", "aUV", "aCol", "aLM"});
      if (shadowProgram_) {
        locShVP_ = pfn_glGetUniformLocation(shadowProgram_, "uViewProj");
        locShTex_ = pfn_glGetUniformLocation(shadowProgram_, "uTex");
        locShPos_ = pfn_glGetUniformLocation(shadowProgram_, "uFlashPos");
        locShDir_ = pfn_glGetUniformLocation(shadowProgram_, "uFlashDir");
      }
    } else {
      std::fprintf(stderr, "[gl] lit shader program failed; lit meshes disabled\n");
    }
    {
      ImageRgba white;
      white.w = white.h = 1;
      // the lit shader doubles the lightmap: 128 is "full brightness"
      white.pixels = {128, 128, 128, 255};
      whiteLmHandle_ = CreateTexture(white);  // used for faces without lightmap
    }
    // the world's material program (GLSL 330 only; the 120 path draws the world lit)
    if (coreShaders_) {
      worldProgram_ = CompileProgramFrom(true, kWorldVertex330, kWorldFragment330,
                                         {"aPos", "aUV", "aCol", "aLM", "aNrm", "aTanS", "aTanT", "aExtra"});
      if (!worldProgram_) std::fprintf(stderr, "[gl] world material program failed; the world is drawn lit\n");
      if (worldProgram_) {
        // cache the uniform locations (a std::map lookup per uniform per draw
        // showed up in the profile) and set the 13 samplers once: they never
        // change for the program's lifetime
        auto L = [&](const char* n) { return pfn_glGetUniformLocation(worldProgram_, n); };
        wViewProj_ = L("uViewProj");
        wFlashPos_ = L("uFlashPos");
        wFlashDir_ = L("uFlashDir");
        wFlashCone_ = L("uFlashCone");
        wTone_ = L("uTone");
        wEye_ = L("uEye");
        wEnvTint_ = L("uEnvTint");
        wFlags_ = L("uFlags");
        wDetail_ = L("uDetail");
        wExtra_ = L("uExtra");
        wWater1_ = L("uWater1");
        wWater2_ = L("uWater2");
        wFog_ = L("uFog");
        wShadowTexel_ = L("uShadowTexel");
        const char* names[13] = {"uTex",   "uLM",       "uCookie",    "uShadow",  "uTex2", "uBump",
                                 "uEnv",   "uMask",     "uBump2",     "uDetailTex", "uSelfIllum", "uRefract",
                                 "uOverlay"};
        pfn_glUseProgram(worldProgram_);
        for (int u = 0; u < 13; u++) pfn_glUniform1i(L(names[u]), u);
        pfn_glUseProgram(program_);
      }
    }
    {
      ImageRgba one;
      one.w = one.h = 1;
      one.pixels = {255, 255, 255, 255};
      whiteTexH_ = CreateTexture(one);
      one.pixels = {128, 128, 255, 255};
      flatNormalH_ = CreateTexture(one);
      one.pixels = {0, 0, 0, 255};
      blackTexH_ = CreateTexture(one);
    }
    uiProgram_ = CompileProgramFrom(coreShaders_, coreShaders_ ? kUiVertex330 : kUiVertex120,
                                    coreShaders_ ? kUiFragment330 : kUiFragment120,
                                    {"aPos", "aUV", "aCol"});
    if (uiProgram_) {
      locUiViewProj_ = pfn_glGetUniformLocation(uiProgram_, "uViewProj");
      locUiTex_ = pfn_glGetUniformLocation(uiProgram_, "uTex");
      locUiCutout_ = pfn_glGetUniformLocation(uiProgram_, "uCutout");
    } else {
      std::fprintf(stderr, "[gl] 2d shader program failed; UI falls back to lit\n");
    }
    // the post process (GLSL 330 only; the 120 path has none: no bloom, no meter)
    if (coreShaders_ && coreProfile_) {
      postDown_ = CompileProgramFrom(true, kPostVertex330, kPostDownsample330, {});
      postBlur_ = CompileProgramFrom(true, kPostVertex330, kPostBlur330, {});
      postAdd_ = CompileProgramFrom(true, kPostVertex330, kPostAdd330, {});
      if (postDown_ && postBlur_ && postAdd_) {
        locPdTaps01_ = pfn_glGetUniformLocation(postDown_, "uTaps01");
        locPdTaps23_ = pfn_glGetUniformLocation(postDown_, "uTaps23");
        locPdTint_ = pfn_glGetUniformLocation(postDown_, "uBloomTint");
        locPbDir_ = pfn_glGetUniformLocation(postBlur_, "uDir");
        locPbScale_ = pfn_glGetUniformLocation(postBlur_, "uScale");
        for (unsigned prog : {postDown_, postBlur_, postAdd_}) {
          pfn_glUseProgram(prog);
          pfn_glUniform1i(pfn_glGetUniformLocation(prog, "uTex"), 0);
        }
        pfn_glUseProgram(program_);
      } else {
        std::fprintf(stderr, "[gl] post-process programs failed; no bloom\n");
        postDown_ = postBlur_ = postAdd_ = 0;
      }
      taaProgram_ = CompileProgramFrom(true, kPostVertex330, kTaa330, {});
      if (taaProgram_) {
        locTaaInvVP_ = pfn_glGetUniformLocation(taaProgram_, "uInvVP");
        locTaaPrevVP_ = pfn_glGetUniformLocation(taaProgram_, "uPrevVP");
        locTaaParams_ = pfn_glGetUniformLocation(taaProgram_, "uParams");
        locTaaJitter_ = pfn_glGetUniformLocation(taaProgram_, "uJitter");
        locTaaTexel_ = pfn_glGetUniformLocation(taaProgram_, "uTexel");
        locTaaColor_ = pfn_glGetUniformLocation(taaProgram_, "uColor");
        locTaaDepth_ = pfn_glGetUniformLocation(taaProgram_, "uDepth");
        locTaaHistory_ = pfn_glGetUniformLocation(taaProgram_, "uHistory");
        pfn_glUseProgram(taaProgram_);
        pfn_glUniform1i(locTaaColor_, 0);
        pfn_glUniform1i(locTaaDepth_, 1);
        pfn_glUniform1i(locTaaHistory_, 2);
        pfn_glUseProgram(program_);
      }
    }
    std::printf("[gl] %s profile %d.%d, %s shaders\n",
                coreProfile_ ? "core" : "compat", outMajor, outMinor,
                coreShaders_ ? "330" : "110");
    unsigned initErr = pfn_glGetError();
    // blending on for the whole frame (see the comment above): one enable,
    // transparent figures come from the source alpha in the 2D program
    pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                            GL_ONE_MINUS_SRC_ALPHA);
    pfn_glEnable(GL_BLEND);
    unsigned blendErr = pfn_glGetError();
    blendOk_ = blendErr == 0 && pfn_glIsEnabled && pfn_glIsEnabled(GL_BLEND) != 0;
    if (!blendOk_) {
      std::fprintf(stderr,
                   "[gl] blend enable error 0x%X, isEnabled(GL_BLEND)=%u; "
                   "transparency degrades to cutout\n",
                   blendErr, (unsigned)(pfn_glIsEnabled ? pfn_glIsEnabled(GL_BLEND) : 0));
      pfn_glGetError();
    }
    if (initErr != 0) std::fprintf(stderr, "[gl] init leaves error 0x%X\n", initErr);
    return true;
  }

  void Shutdown() override {
    for (auto& kv : meshes_) {
      unsigned id[2] = {kv.second->vbo, kv.second->ibo};
      pfn_glDeleteBuffers(2, id);
      delete kv.second;
    }
    meshes_.clear();
    for (auto& kv : textures_) {
      pfn_glDeleteTextures(1, &kv.second->id);
      delete kv.second;
    }
    textures_.clear();
    if (defaultVao_ && pfn_glDeleteVertexArrays) {
      pfn_glDeleteVertexArrays(1, &defaultVao_);
      defaultVao_ = 0;
    }
    checkerTex_ = nullptr;
  }

  void Resize(int w, int h) override {
    if (w > 0 && h > 0) {
      pfn_glViewport(0, 0, w, h);
      screenW_ = w;
      screenH_ = h;
      taaValid_ = false;  // the history is size-dependent
      taaW_ = taaH_ = 0;
    }
  }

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

  // a texture for a render target: RGBA8, linear, clamped at the edges
  unsigned MakeTargetTexture(int w, int h) {
    unsigned id = 0;
    pfn_glGenTextures(1, &id);
    pfn_glBindTexture(GL_TEXTURE_2D, id);
    pfn_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F /*GL_CLAMP_TO_EDGE*/);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    return id;
  }

  // _rt_SmallFB0/1 (a quarter of the window) with their framebuffers, and the
  // meter's pixel buffer
  bool EnsurePostTargets() {
    if (!pfn_glGenFramebuffers || !pfn_glBindFramebuffer || !pfn_glFramebufferTexture2D ||
        !pfn_glCheckFramebufferStatus)
      return false;
    const int w = std::max(1, screenW_ / 4), h = std::max(1, screenH_ / 4);
    if (w == smallW_ && h == smallH_ && smallFbo_[0]) return true;
    for (int i = 0; i < 2; i++) {
      if (smallTex_[i]) pfn_glDeleteTextures(1, &smallTex_[i]);
      smallTex_[i] = MakeTargetTexture(w, h);
      if (!smallFbo_[i]) pfn_glGenFramebuffers(1, &smallFbo_[i]);
      pfn_glBindFramebuffer(0x8D40, smallFbo_[i]);
      pfn_glFramebufferTexture2D(0x8D40, 0x8CE0 /*COLOR_ATTACHMENT0*/, GL_TEXTURE_2D, smallTex_[i], 0);
      const unsigned st = pfn_glCheckFramebufferStatus(0x8D40);
      if (st != 0x8CD5) {
        std::fprintf(stderr, "[gl] post framebuffer incomplete 0x%X\n", st);
        pfn_glBindFramebuffer(0x8D40, 0);
        return false;
      }
    }
    pfn_glBindFramebuffer(0x8D40, 0);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
    if (!lumaPbo_) pfn_glGenBuffers(1, &lumaPbo_);
    pfn_glBindBuffer(0x88EB /*GL_PIXEL_PACK_BUFFER*/, lumaPbo_);
    pfn_glBufferData(0x88EB, (long long)w * h * 4, nullptr, 0x88E1 /*GL_STREAM_READ*/);
    pfn_glBindBuffer(0x88EB, 0);
    smallW_ = w;
    smallH_ = h;
    lumaPending_ = lumaReady_ = false;
    return true;
  }

  bool EnsureTaaTargets() {
    if (!taaProgram_ || screenW_ <= 0 || screenH_ <= 0) return false;
    if (taaW_ == screenW_ && taaH_ == screenH_ && taaDepth_ && taaHistory_[0]) return true;
    for (unsigned* t : {&taaDepth_, &taaHistory_[0], &taaHistory_[1]})
      if (*t) { pfn_glDeleteTextures(1, t); *t = 0; }
    taaDepth_ = MakeTargetTexture(screenW_, screenH_);  // reuse the id creation
    pfn_glBindTexture(GL_TEXTURE_2D, taaDepth_);
    pfn_glTexImage2D(GL_TEXTURE_2D, 0, 0x81A6 /*GL_DEPTH_COMPONENT24*/, screenW_, screenH_, 0,
                     0x1902 /*GL_DEPTH_COMPONENT*/, GL_FLOAT, nullptr);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2600 /*GL_NEAREST*/);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, 0x2600);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    pfn_glTexParameteri(GL_TEXTURE_2D, 0x884C /*GL_TEXTURE_COMPARE_MODE*/, 0 /*GL_NONE*/);
    taaHistory_[0] = MakeTargetTexture(screenW_, screenH_);
    taaHistory_[1] = MakeTargetTexture(screenW_, screenH_);
    taaW_ = screenW_;
    taaH_ = screenH_;
    taaIndex_ = 0;
    taaValid_ = false;
    return true;
  }

  // resolve the frame into the default framebuffer and copy it to the next
  // history texture (the previous one is sampled by the shader)
  void DoTaa(const TaaParams& p) {
    if (!EnsureTaaTargets()) return;
    pfn_glBindFramebuffer(0x8D40, 0);
    if (pfn_glReadBuffer) pfn_glReadBuffer(0x0405 /*GL_BACK*/);
    pfn_glBindTexture(GL_TEXTURE_2D, taaDepth_);
    pfn_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, taaW_, taaH_);
    pfn_glViewport(0, 0, taaW_, taaH_);
    pfn_glDisable(GL_DEPTH_TEST);
    pfn_glDisable(GL_BLEND);
    pfn_glDepthMask(0);
    if (cull_) pfn_glDisable(GL_CULL_FACE);
    // the post passes use the attribute-less full-screen triangle; the last
    // world draw left its VAO and vertex arrays bound
    if (defaultVao_) pfn_glBindVertexArray(defaultVao_);
    for (int a = 0; a < 8; a++) pfn_glDisableVertexAttribArray((unsigned)a);
    pfn_glUseProgram(taaProgram_);
    pfn_glActiveTexture(GL_TEXTURE0);
    pfn_glBindTexture(GL_TEXTURE_2D, frameCopy_ ? frameCopy_->id : 0);
    pfn_glActiveTexture(0x84C1 /*GL_TEXTURE1*/);
    pfn_glBindTexture(GL_TEXTURE_2D, taaDepth_);
    pfn_glActiveTexture(0x84C2 /*GL_TEXTURE2*/);
    pfn_glBindTexture(GL_TEXTURE_2D, taaHistory_[taaIndex_]);
    pfn_glUniformMatrix4fv(locTaaInvVP_, 1, false, p.invViewProj.m);
    pfn_glUniformMatrix4fv(locTaaPrevVP_, 1, false, p.prevViewProj.m);
    pfn_glUniform4f(locTaaParams_, p.blend, p.clampScale, (p.reset || !taaValid_) ? 1.f : 0.f, 0.f);
    pfn_glUniform4f(locTaaJitter_, p.jitter[0], p.jitter[1], p.prevJitter[0], p.prevJitter[1]);
    pfn_glUniform2f(locTaaTexel_, 1.f / (float)taaW_, 1.f / (float)taaH_);
    pfn_glDrawArrays(GL_TRIANGLES, 0, 3);
    // the resolved frame becomes the history for the next frame
    const int write = taaIndex_ ^ 1;
    pfn_glBindTexture(GL_TEXTURE_2D, taaHistory_[write]);
    pfn_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, taaW_, taaH_);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
    pfn_glActiveTexture(GL_TEXTURE0);
    pfn_glEnable(GL_DEPTH_TEST);
    pfn_glDepthMask(1);
    if (cull_) pfn_glEnable(GL_CULL_FACE);
    pfn_glEnable(GL_BLEND);
    if (blendOk_)
      pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                              GL_ONE_MINUS_SRC_ALPHA);
    pfn_glUseProgram(program_);
    taaIndex_ = write;
    taaValid_ = true;
  }

  // one quarter-size pass into fbo with the source texture on unit 0
  void PostPass(unsigned fbo, unsigned prog, unsigned srcTex) {
    pfn_glBindFramebuffer(0x8D40, fbo);
    pfn_glViewport(0, 0, smallW_, smallH_);
    pfn_glUseProgram(prog);
    pfn_glActiveTexture(GL_TEXTURE0);
    pfn_glBindTexture(GL_TEXTURE_2D, srcTex);
    pfn_glDrawArrays(GL_TRIANGLES, 0, 3);
  }

  bool PostProcess(const PostParams& p) override {
    if (screenW_ <= 0 || screenH_ <= 0 || camPass_ || !postDown_ || !pfn_glBindFramebuffer) return false;
    const bool taa = p.taa.enabled && taaProgram_ != 0;
    if (!taa && !p.bloom && !p.meter) return false;
    if ((p.bloom || p.meter) && (!postDown_ || !postBlur_ || !postAdd_)) return false;
    if (!CopyFrame()) return false;
    if (taa) {
      DoTaa(p.taa);
      if (!p.bloom && !p.meter) return true;
      if (!CopyFrame()) return false;  // the bloom reads the resolved frame
    }
    if ((p.bloom || p.meter) && !EnsurePostTargets()) return false;
    // the passes: opaque writes, no depth, no culling, filled polygons, the
    // shared vertex array (no attributes: the triangle comes from gl_VertexID)
    if (blendOk_) pfn_glBlendFuncSeparate(GL_ONE, 0 /*GL_ZERO*/, GL_ONE, 0);
    pfn_glDisable(GL_DEPTH_TEST);
    pfn_glDepthMask(0);
    if (cull_) pfn_glDisable(GL_CULL_FACE);
    if (wireframe_) pfn_glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    if (defaultVao_) pfn_glBindVertexArray(defaultVao_);
    for (int a = 0; a < 8; a++) pfn_glDisableVertexAttribArray((unsigned)a);
    // the downsample (the frame copy's rows run bottom-up like the window, and
    // so do the targets: every pass keeps that orientation)
    pfn_glUseProgram(postDown_);
    const float tx = 1.f / (float)screenW_, ty = 1.f / (float)screenH_;
    pfn_glUniform4f(locPdTaps01_, -tx, -ty, tx, -ty);
    pfn_glUniform4f(locPdTaps23_, -tx, ty, tx, ty);
    pfn_glUniform4f(locPdTint_, p.bloomTint[0], p.bloomTint[1], p.bloomTint[2], p.bloomTint[3]);
    PostPass(smallFbo_[0], postDown_, frameCopy_->id);
    if (p.meter && lumaPbo_) {  // the meter: an asynchronous read into the pixel buffer
      pfn_glBindBuffer(0x88EB, lumaPbo_);
      pfn_glReadPixels(0, 0, smallW_, smallH_, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      pfn_glBindBuffer(0x88EB, 0);
      lumaPending_ = true;
    }
    if (p.bloom) {
      // BlurFilterX, then BlurFilterY times the bloom amount (Source steps Y by
      // 1 / width too, see the Vulkan path)
      const float stepX = 1.f / (float)smallW_;
      pfn_glUseProgram(postBlur_);
      pfn_glUniform4f(locPbDir_, stepX, 0.f, 0.f, 0.f);
      pfn_glUniform4f(locPbScale_, 1.f, 1.f, 1.f, 1.f);
      PostPass(smallFbo_[1], postBlur_, smallTex_[0]);
      pfn_glUniform4f(locPbDir_, 0.f, stepX, 0.f, 0.f);
      pfn_glUniform4f(locPbScale_, p.bloomAmount, p.bloomAmount, p.bloomAmount, 1.f);
      PostPass(smallFbo_[0], postBlur_, smallTex_[1]);
    }
    pfn_glBindFramebuffer(0x8D40, 0);
    pfn_glViewport(0, 0, screenW_, screenH_);
    if (p.bloom) {  // Engine_Post: the bloom added (ONE, ONE), the destination alpha kept
      if (blendOk_) pfn_glBlendFuncSeparate(GL_ONE, GL_ONE, 0, GL_ONE);
      pfn_glUseProgram(postAdd_);
      pfn_glActiveTexture(GL_TEXTURE0);
      pfn_glBindTexture(GL_TEXTURE_2D, smallTex_[0]);
      pfn_glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    // back to the frame's state
    if (blendOk_)
      pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    pfn_glEnable(GL_DEPTH_TEST);
    pfn_glDepthMask(1);
    if (cull_) pfn_glEnable(GL_CULL_FACE);
    if (wireframe_) pfn_glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
    pfn_glUseProgram(program_);
    return true;
  }

  bool ReadLumaMeter(std::vector<uint8_t>& lum, int& w, int& h) override {
    if (!lumaReady_) return false;
    lum = lumaCpu_;
    w = lumaW_;
    h = lumaH_;
    return true;
  }

  uint32_t CreateTextureHalf(int w, int h, const uint16_t* rgba) override {
    if (w <= 0 || h <= 0 || !rgba) return 0;
    if (!coreProfile_) return 0;  // the 2.1 path: the caller uses RGBA8
    TexRec* rec = new TexRec();
    pfn_glGenTextures(1, &rec->id);
    pfn_glBindTexture(GL_TEXTURE_2D, rec->id);
    pfn_glTexImage2D(GL_TEXTURE_2D, 0, 0x881A /*GL_RGBA16F*/, w, h, 0, GL_RGBA, 0x140B /*GL_HALF_FLOAT*/, rgba);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
    rec->w = w;
    rec->h = h;
    rec->bytes = (uint64_t)w * (uint64_t)h * 8u;  // RGBA16F
    mem::Add(mem::Kind::Texture, rec->bytes, true);
    const uint32_t hnd = nextTexHandle_++;
    textures_[hnd] = rec;
    return hnd;
  }

  void BeginFrame(float r, float g, float b) override {
    shadowReady_ = false;
    GpuFrameEdge();
    GpuMarker("frame start");
    if (lumaPending_ && lumaPbo_ && smallW_ > 0) {  // the last frame's exposure meter
      const size_t n = (size_t)smallW_ * (size_t)smallH_;
      lumaRaw_.resize(n * 4);
      pfn_glBindBuffer(0x88EB, lumaPbo_);
      pfn_glGetBufferSubData(0x88EB, 0, (long long)(n * 4), lumaRaw_.data());
      pfn_glBindBuffer(0x88EB, 0);
      lumaCpu_.resize(n);
      for (size_t i = 0; i < n; i++) lumaCpu_[i] = lumaRaw_[i * 4 + 3];
      lumaW_ = smallW_;
      lumaH_ = smallH_;
      lumaReady_ = true;
      lumaPending_ = false;
    }
    pfn_glClearColor(r, g, b, 1.f);
    pfn_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    // the standard blend of the frame; the 2D pass may have left additive on
    if (blendOk_)
      pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                              GL_ONE_MINUS_SRC_ALPHA);
    // a glGetError here would stall on the driver every frame: the errors are
    // read once after init (above) and around the draws that log them
    pfn_glUseProgram(program_);
    pfn_glUniform1i(locTex_, 0);
    pfn_glActiveTexture(GL_TEXTURE0);
  }
  void EndFrame() override {} // present via platform

  uint32_t CreateTexture(const ImageRgba& img) override {
    if (img.w <= 0 || img.h <= 0 || img.pixels.empty()) return 0;
    TexRec* rec = new TexRec();
    pfn_glGenTextures(1, &rec->id);
    pfn_glBindTexture(GL_TEXTURE_2D, rec->id);
    pfn_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.w, img.h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, img.pixels.data());
    if (img.mipmaps || !img.mipChain.empty()) {
      // Build 0023: the pool may have built the chain already (img.mipChain)
      std::vector<ImageRgba> chain;
      const std::vector<ImageRgba>* below = &img.mipChain;
      if (below->empty()) {
        BuildMipChain(img, chain);
        below = &chain;
      }
      for (size_t i = 0; i < below->size(); i++)
        pfn_glTexImage2D(GL_TEXTURE_2D, (int)i + 1, GL_RGBA, (*below)[i].w, (*below)[i].h, 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, (*below)[i].pixels.data());
      rec->levels = (int)below->size() + 1;
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, rec->levels - 1);
    } else {
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    rec->hasTransparency = img.hasTransparency;
    rec->w = img.w;
    rec->h = img.h;
    rec->bytes = (uint64_t)img.w * (uint64_t)img.h * 4u;
    if (rec->levels > 1) {
      const std::vector<ImageRgba>* below = &img.mipChain;
      std::vector<ImageRgba> chain;
      if (below->empty()) {
        BuildMipChain(img, chain);
        below = &chain;
      }
      for (const ImageRgba& m : *below) rec->bytes += (uint64_t)m.w * (uint64_t)m.h * 4u;
      ApplyFiltering(*rec);
    }
    mem::Add(mem::Kind::Texture, rec->bytes, true);
    uint32_t h = nextTexHandle_++;
    textures_[h] = rec;
    return h;
  }

  bool UpdateTexture(uint32_t handle, const ImageRgba& img) override {
    auto it = textures_.find(handle);
    if (it == textures_.end() || it->second == checkerTex_ || it->second->levels != 1 || it->second->w != img.w ||
        it->second->h != img.h || img.pixels.size() < (size_t)img.w * img.h * 4)
      return false;
    pfn_glBindTexture(GL_TEXTURE_2D, it->second->id);
    pfn_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img.w, img.h, GL_RGBA, GL_UNSIGNED_BYTE, img.pixels.data());
    return true;
  }

  void DestroyTexture(uint32_t handle) override {
    auto it = textures_.find(handle);
    if (it == textures_.end() || it->second == checkerTex_) return;
    pfn_glDeleteTextures(1, &it->second->id);
    mem::Sub(mem::Kind::Texture, it->second->bytes, true);
    delete it->second;
    textures_.erase(it);
  }

  uint32_t CreateMesh(const void* vdata, size_t vbytes, const void* idata,
                      size_t icount) override {
    if (!vdata || !idata || icount == 0) return 0;
    MeshRec* rec = new MeshRec();
    rec->indexCount = (int)icount;
    rec->bytes = (uint64_t)vbytes + (uint64_t)icount * 4u;
    pfn_glGenBuffers(1, &rec->vbo);
    pfn_glBindBuffer(GL_ARRAY_BUFFER, rec->vbo);
    pfn_glBufferData(GL_ARRAY_BUFFER, (long long)vbytes, vdata, GL_STATIC_DRAW);
    pfn_glGenBuffers(1, &rec->ibo);
    pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, rec->ibo);
    pfn_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (long long)(icount * 4), idata,
                     GL_STATIC_DRAW);
    mem::Add(mem::Kind::Mesh, rec->bytes, true);
    uint32_t h = nextMeshHandle_++;
    meshes_[h] = rec;
    return h;
  }

  void DestroyMesh(uint32_t handle) override {
    auto it = meshes_.find(handle);
    if (it == meshes_.end()) return;
    unsigned id[2] = {it->second->vbo, it->second->ibo};
    mem::Sub(mem::Kind::Mesh, it->second->bytes, true);
    pfn_glDeleteBuffers(2, id);
    if (pfn_glDeleteVertexArrays) {
      for (unsigned v : {it->second->vao, it->second->vaoLitWorld, it->second->vaoLit})
        if (v) pfn_glDeleteVertexArrays(1, &v);
    }
    delete it->second;
    meshes_.erase(it);
  }

  uint32_t CreateDynamicMesh(size_t maxVBytes, size_t maxICount) override {
    MeshRec* rec = new MeshRec();
    rec->indexCount = 0;
    rec->bytes = (uint64_t)maxVBytes + (uint64_t)maxICount * 4u;
    pfn_glGenBuffers(1, &rec->vbo);
    pfn_glBindBuffer(GL_ARRAY_BUFFER, rec->vbo);
    pfn_glBufferData(GL_ARRAY_BUFFER, (long long)maxVBytes, nullptr, GL_DYNAMIC_DRAW);
    pfn_glGenBuffers(1, &rec->ibo);
    pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, rec->ibo);
    pfn_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (long long)(maxICount * 4), nullptr,
                     GL_DYNAMIC_DRAW);
    mem::Add(mem::Kind::Mesh, rec->bytes, true);
    uint32_t h = nextMeshHandle_++;
    meshes_[h] = rec;
    return h;
  }

  void UpdateDynamicMesh(uint32_t mesh, const void* vdata, size_t vbytes,
                         const void* idata, size_t icount) override {
    auto it = meshes_.find(mesh);
    if (it == meshes_.end()) return;
    MeshRec* rec = it->second;
    pfn_glBindBuffer(GL_ARRAY_BUFFER, rec->vbo);
    pfn_glBufferData(GL_ARRAY_BUFFER, (long long)std::max(vbytes, (size_t)1), vdata,
                     GL_DYNAMIC_DRAW);
    pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, rec->ibo);
    pfn_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (long long)std::max(icount * 4,
                     (size_t)4), idata, GL_DYNAMIC_DRAW);
    const uint64_t bytes = (uint64_t)std::max(vbytes, (size_t)1) +
                           (uint64_t)std::max(icount * 4, (size_t)4);
    if (bytes != rec->bytes) {
      mem::Sub(mem::Kind::Mesh, rec->bytes, true);
      mem::Add(mem::Kind::Mesh, bytes, true);
      rec->bytes = bytes;
    }
    rec->indexCount = (int)icount;
  }

  void ClearDepth() override {
    pfn_glClear(GL_DEPTH_BUFFER_BIT);
  }

  uint32_t CreateLitMesh(const void* vdata, size_t vbytes, const void* idata,
                         size_t icount) override {
    return CreateMesh(vdata, vbytes, idata, icount);  // VBO is layout-agnostic
  }

  // the lit layout (4 attributes) as a vertex array: the 8 pointer/enable
  // calls per draw showed up in the flashlight pass' 668 draws
  bool BindLitVao(MeshRec& m, int stride) {
    if (!coreProfile_ || !pfn_glBindVertexArray || !pfn_glGenVertexArrays) return false;
    unsigned& vao = stride == (int)WorldMeshLayout::kStride ? m.vaoLitWorld : m.vaoLit;
    if (!vao) {
      pfn_glGenVertexArrays(1, &vao);
      pfn_glBindVertexArray(vao);
      pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
      pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
      pfn_glVertexAttribPointer(0, 3, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kPosOffset);
      pfn_glEnableVertexAttribArray(0);
      pfn_glVertexAttribPointer(1, 2, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kUVOffset);
      pfn_glEnableVertexAttribArray(1);
      pfn_glVertexAttribPointer(2, 3, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kColorOffset);
      pfn_glEnableVertexAttribArray(2);
      pfn_glVertexAttribPointer(3, 2, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kLMOffset);
      pfn_glEnableVertexAttribArray(3);
    } else {
      pfn_glBindVertexArray(vao);
    }
    return true;
  }

  void DrawLitMesh(uint32_t mesh, uint32_t texture, uint32_t lightmap,
                   const Mat4& vp) override {
    auto mi = meshes_.find(mesh);
    if (mi == meshes_.end() || !litProgram_) return;
    MeshRec& m = *mi->second;
    if (shadowPass_) {  // the flashlight's depth pass
      // the pass' program and uniforms are the same for every caster: set them
      // once (BeginShadowPass marks the state dirty) instead of per draw
      if (shadowStateDirty_) {
        pfn_glUseProgram(shadowProgram_);
        pfn_glUniformMatrix4fv(locShVP_, 1, false, shadowVP_.m);
        pfn_glUniform1i(locShTex_, 0);
        pfn_glUniform4f(locShPos_, flash_[0], flash_[1], flash_[2], flash_[3]);
        pfn_glUniform4f(locShDir_, flash_[4], flash_[5], flash_[6], flash_[7]);
        pfn_glActiveTexture(GL_TEXTURE0);
        lastShadowTex_ = 0;
        shadowStateDirty_ = false;
      }
      // the texture is only read for the alpha test: bind it when it changes
      unsigned tid = checkerTex_ ? checkerTex_->id : 0;
      if (auto ti = textures_.find(texture); texture && ti != textures_.end()) tid = ti->second->id;
      if (tid != lastShadowTex_) {
        pfn_glBindTexture(GL_TEXTURE_2D, tid);
        lastShadowTex_ = tid;
      }
      if (!BindLitVao(m, litStride_)) {
        pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        const int st = litStride_;
        pfn_glVertexAttribPointer(0, 3, GL_FLOAT, false, st, (const void*)LitMeshLayout::kPosOffset);
        pfn_glEnableVertexAttribArray(0);
        pfn_glVertexAttribPointer(1, 2, GL_FLOAT, false, st, (const void*)LitMeshLayout::kUVOffset);
        pfn_glEnableVertexAttribArray(1);
        pfn_glVertexAttribPointer(2, 3, GL_FLOAT, false, st, (const void*)LitMeshLayout::kColorOffset);
        pfn_glEnableVertexAttribArray(2);
        pfn_glVertexAttribPointer(3, 2, GL_FLOAT, false, st, (const void*)LitMeshLayout::kLMOffset);
        pfn_glEnableVertexAttribArray(3);
      }
      pfn_glDrawElements(GL_TRIANGLES, m.indexCount, GL_UNSIGNED_INT, nullptr);
      if (coreProfile_ && pfn_glBindVertexArray) pfn_glBindVertexArray(defaultVao_);
      else pfn_glDisableVertexAttribArray(3);
      return;
    }

    unsigned texId = checkerTex_ ? checkerTex_->id : 0;
    if (texture) {
      auto ti = textures_.find(texture);
      if (ti != textures_.end()) texId = ti->second->id;
    }
    unsigned lmId = 0;
    auto li = textures_.find(lightmap ? lightmap : whiteLmHandle_);
    if (li != textures_.end()) lmId = li->second->id;

    pfn_glUseProgram(litProgram_);
    pfn_glUniformMatrix4fv(locLitViewProj_, 1, false, vp.m);
    pfn_glUniform1i(locLitTex_, 0);
    pfn_glUniform1i(locLitLM_, 1);
    if (locTone_ >= 0) pfn_glUniform1f(locTone_, tone_);
    if (locLitBlend_ >= 0 && pfn_glUniform3f) pfn_glUniform3f(locLitBlend_, (float)litBlend_, litAlpha_, litRef_);
    if (locFog_ >= 0 && pfn_glUniform4f) pfn_glUniform4f(locFog_, litFog_[0], litFog_[1], litFog_[2], litFog_[3]);
    if (locFogColor_ >= 0 && pfn_glUniform3f) pfn_glUniform3f(locFogColor_, litFogColor_[0], litFogColor_[1], litFogColor_[2]);
    if (locEye_ >= 0 && pfn_glUniform3f) pfn_glUniform3f(locEye_, litEye_[0], litEye_[1], litEye_[2]);
    if (pfn_glUniform4f) {
      pfn_glUniform4f(locFlashPos_, flash_[0], flash_[1], flash_[2], flash_[3]);
      pfn_glUniform4f(locFlashDir_, flash_[4], flash_[5], flash_[6], flash_[7]);
      pfn_glUniform4f(locFlashCone_, flash_[8], flash_[9], flash_[10], flash_[11]);
    }
    if (locShadow_ >= 0) {
      pfn_glUniform1i(locShadow_, 3);
      pfn_glUniform2f(locShadowTexel_, shadowSize_ ? 1.f / (float)shadowSize_ : 1.f,
                      shadowSize_ ? 1.f / (float)shadowSize_ : 1.f);
      unsigned sid = shadowTex_;
      if (!sid) {
        auto wi = textures_.find(whiteLmHandle_);
        if (wi != textures_.end()) sid = wi->second->id;
      }
      pfn_glActiveTexture(GL_TEXTURE0 + 3);
      pfn_glBindTexture(GL_TEXTURE_2D, sid);
      pfn_glActiveTexture(GL_TEXTURE0);
    }
    if (locCookie_ >= 0) {
      pfn_glUniform1i(locCookie_, 2);
      unsigned cid = 0;
      auto ci = textures_.find(cookieTex_ ? cookieTex_ : whiteLmHandle_);
      if (ci != textures_.end()) cid = ci->second->id;
      pfn_glActiveTexture(GL_TEXTURE0 + 2);
      pfn_glBindTexture(GL_TEXTURE_2D, cid);
      pfn_glActiveTexture(GL_TEXTURE0);
    }
    pfn_glActiveTexture(GL_TEXTURE0);
    pfn_glBindTexture(GL_TEXTURE_2D, texId);
    pfn_glActiveTexture(GL_TEXTURE1);
    pfn_glBindTexture(GL_TEXTURE_2D, lmId);
    pfn_glActiveTexture(GL_TEXTURE0);
    const int stride = litStride_;
    const bool vaoBound = BindLitVao(m, stride);
    if (!vaoBound) {
      pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
      pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
      pfn_glVertexAttribPointer(0, 3, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kPosOffset);
      pfn_glEnableVertexAttribArray(0);
      pfn_glVertexAttribPointer(1, 2, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kUVOffset);
      pfn_glEnableVertexAttribArray(1);
      pfn_glVertexAttribPointer(2, 3, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kColorOffset);
      pfn_glEnableVertexAttribArray(2);
      pfn_glVertexAttribPointer(3, 2, GL_FLOAT, false, stride, (const void*)LitMeshLayout::kLMOffset);
      pfn_glEnableVertexAttribArray(3);
    }
    // a blended material: no depth write, both sides, alpha or additive
    const bool blended = litBlend_ != 0 && !shadowPass_;
    const bool wasCull = cull_;
    if (blended) {
      pfn_glDepthMask(0);
      if (cull_) pfn_glDisable(GL_CULL_FACE);
      if (blendOk_) {
        if (litBlend_ == 2) pfn_glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        else pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      }
    }
    pfn_glDrawElements(GL_TRIANGLES, m.indexCount, GL_UNSIGNED_INT, nullptr);
    if (blended) {
      pfn_glDepthMask(1);
      if (wasCull) pfn_glEnable(GL_CULL_FACE);
      if (blendOk_ && litBlend_ == 2)
        pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    if (vaoBound) pfn_glBindVertexArray(defaultVao_);
    else pfn_glDisableVertexAttribArray(3);
    pfn_glUseProgram(program_);  // back to the plain program for DrawMesh
  }

  uint32_t CreateWorldMesh(const void* vdata, size_t vbytes, const void* idata, size_t icount) override {
    return CreateMesh(vdata, vbytes, idata, icount);
  }

  int WLoc(const char* n) {
    auto it = worldLoc_.find(n);
    if (it != worldLoc_.end()) return it->second;
    const int l = pfn_glGetUniformLocation(worldProgram_, n);
    worldLoc_[n] = l;
    return l;
  }

  void DrawWorldMesh(uint32_t mesh, const WorldMaterial& mt, const Mat4& vp) override {
    WorldMaterial wm = mt;  // see the Vulkan backend: the frame's fog is a state
    if (!wm.fogOn && !wm.water && litFog_[3] > 0.5f) {
      wm.fogOn = true;
      wm.fogStart = litFog_[0]; wm.fogEnd = litFog_[1]; wm.fogMaxDensity = litFog_[2];
      wm.fogColor[0] = litFogColor_[0]; wm.fogColor[1] = litFogColor_[1]; wm.fogColor[2] = litFogColor_[2];
    }
    // the pending index ranges belong to this draw only
    const uint32_t* const ranges = ranges_;
    const size_t rangeCount = rangeCount_;
    rangeCount_ = 0;
    if (!worldProgram_ || shadowPass_) {  // the lit path reads the first part of the vertex
      litStride_ = (int)WorldMeshLayout::kStride;
      DrawLitMesh(mesh, wm.base, wm.lightmap, vp);
      litStride_ = (int)LitMeshLayout::kStride;
      return;
    }
    auto mi = meshes_.find(mesh);
    if (mi == meshes_.end()) return;
    MeshRec& m = *mi->second;
    auto texId = [&](uint32_t h, uint32_t fallback) -> unsigned {
      auto it = textures_.find(h ? h : fallback);
      if (it != textures_.end()) return it->second->id;
      return checkerTex_ ? checkerTex_->id : 0;
    };
    pfn_glUseProgram(worldProgram_);
    pfn_glUniformMatrix4fv(wViewProj_, 1, false, vp.m);
    pfn_glUniform4f(wFlashPos_, flash_[0], flash_[1], flash_[2], flash_[3]);
    pfn_glUniform4f(wFlashDir_, flash_[4], flash_[5], flash_[6], flash_[7]);
    pfn_glUniform4f(wFlashCone_, flash_[8], flash_[9], flash_[10], flash_[11]);
    pfn_glUniform4f(wTone_, tone_, (float)litBlend_, litAlpha_, litRef_);
    pfn_glUniform4f(wEye_, wm.eye[0], wm.eye[1], wm.eye[2],
                    wm.envSaturation + (wm.maskFromBumpAlpha ? 10.f : 0.f));
    // the free envTint slot carries $phongtint when the material has no envmap
    const float* et = (!wm.hasEnv && wm.hasPhong) ? wm.phongTint : wm.envTint;
    pfn_glUniform4f(wEnvTint_, et[0], et[1], et[2], wm.envContrast);
    pfn_glUniform4f(wFlags_, (wm.hasBase2 && wm.base2 ? 1.f : 0.f) + (wm.bump2 ? 2.f : 0.f),
                    wm.hasBump && wm.bump ? 1.f : 0.f, wm.bumpLightmaps ? 1.f : 0.f,
                    wm.hasEnv && wm.env ? 1.f : 0.f);
    pfn_glUniform4f(wDetail_, wm.detailScale, wm.detailFactor, wm.detail ? (float)wm.detailMode : -1.f,
                    wm.selfIllum ? 1.f : 0.f);
    const float* ex = wm.water ? wm.fogColor : wm.selfIllumTint;
    pfn_glUniform4f(wExtra_, ex[0], ex[1], ex[2], wm.water ? 1.f : 0.f);
    // water1 doubles as the scanline's ride: $texture2 rides its TextureScroll
    // proxy's offset of this frame (the flag in .y says the overlay is on)
    float w1z = wm.scroll[2], w1w = wm.scroll[3];
    if (!wm.water && wm.hasPhong) {
      // free scroll2 slot on non-water draws: z exponent, w signed boost
      // (negative boost means $basemapalphaphongmask)
      w1z = wm.phongExponent;
      w1w = wm.phongBoost * (wm.phongBaseAlphaMask ? -1.f : 1.f);
    }
    if (wm.hasOverlay && !wm.water)
      pfn_glUniform4f(wWater1_, wm.overlayOffset, 1.f, w1z, w1w);
    else
      pfn_glUniform4f(wWater1_, wm.scroll[0], wm.scroll[1], w1z, w1w);
    if (wm.water) {
      pfn_glUniform4f(wWater2_, wm.refractAmount, wm.reflectAmount, (float)screenW_, (float)screenH_);
      pfn_glUniform4f(wFog_, 0.f, 0.f, 0.f, 0.f);
    } else {
      // the non-water draws carry the world fog's color/on-flag in uWater2
      // (the shader only reads it there on that path)
      pfn_glUniform4f(wWater2_, wm.fogColor[0], wm.fogColor[1], wm.fogColor[2], wm.fogOn ? 1.f : 0.f);
      pfn_glUniform4f(wFog_, wm.fogStart, wm.fogEnd, wm.fogMaxDensity, 0.f);
    }
    pfn_glUniform2f(wShadowTexel_, shadowSize_ ? 1.f / (float)shadowSize_ : 1.f,
                    shadowSize_ ? 1.f / (float)shadowSize_ : 1.f);
    // the samplers in the shader's binding order (their uniform values were
    // set once at link time)
    unsigned ids[13] = {texId(wm.base, 0),
                        texId(wm.lightmap, whiteLmHandle_),
                        texId(cookieTex_, whiteLmHandle_),
                        shadowTex_ ? shadowTex_ : texId(0, whiteLmHandle_),
                        texId(wm.base2, whiteTexH_),
                        texId(wm.bump, flatNormalH_),
                        texId(wm.env, blackTexH_),
                        texId(wm.mask, whiteTexH_),
                        texId(wm.bump2, flatNormalH_),
                        texId(wm.detail, whiteTexH_),
                        texId(wm.selfIllumMask, blackTexH_),
                        texId(wm.refraction, blackTexH_),
                        texId(wm.overlay, whiteTexH_)};
    if (pfn_glBindTextures) {  // GL 4.4: the 13 binds in one call
      pfn_glBindTextures(0, 13, ids);
    } else {
      for (int u = 0; u < 13; u++) {
        pfn_glActiveTexture(GL_TEXTURE0 + (unsigned)u);
        pfn_glBindTexture(GL_TEXTURE_2D, ids[u]);
      }
    }
    pfn_glActiveTexture(GL_TEXTURE0);
    // the world layout's vertex array, built once per mesh: the 8 attrib
    // pointers and their enables were 16 calls per group
    bool vaoBound = false;
    if (coreProfile_ && pfn_glBindVertexArray && pfn_glGenVertexArrays) {
      if (!m.vao) {
        pfn_glGenVertexArrays(1, &m.vao);
        pfn_glBindVertexArray(m.vao);
        pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        const int st = (int)WorldMeshLayout::kStride;
        const int sizes[8] = {3, 2, 3, 2, 3, 3, 3, 2};
        const int offs[8] = {0, 12, 20, 32, 40, 52, 64, 76};
        for (int a = 0; a < 8; a++) {
          pfn_glVertexAttribPointer((unsigned)a, sizes[a], GL_FLOAT, false, st, (const void*)(intptr_t)offs[a]);
          pfn_glEnableVertexAttribArray((unsigned)a);
        }
      } else {
        pfn_glBindVertexArray(m.vao);
      }
      vaoBound = true;
    } else {
      pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
      pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
      const int st = (int)WorldMeshLayout::kStride;
      const int sizes[8] = {3, 2, 3, 2, 3, 3, 3, 2};
      const int offs[8] = {0, 12, 20, 32, 40, 52, 64, 76};
      for (int a = 0; a < 8; a++) {
        pfn_glVertexAttribPointer((unsigned)a, sizes[a], GL_FLOAT, false, st, (const void*)(intptr_t)offs[a]);
        pfn_glEnableVertexAttribArray((unsigned)a);
      }
    }
    const bool blended = litBlend_ != 0;
    const bool wasCull = cull_;
    if (blended) {
      pfn_glDepthMask(0);
      if (cull_) pfn_glDisable(GL_CULL_FACE);
      if (blendOk_) {
        if (litBlend_ == 2) pfn_glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        else pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      }
    }
    if (rangeCount && ranges) {  // the visible faces: one multi-draw over their index runs
      rangeCounts_.resize(rangeCount);
      rangeOffsets_.resize(rangeCount);
      for (size_t i = 0; i < rangeCount; i++) {
        rangeOffsets_[i] = (const void*)(uintptr_t)((size_t)ranges[i * 2] * 4);
        rangeCounts_[i] = (int)ranges[i * 2 + 1];
      }
      pfn_glMultiDrawElements(GL_TRIANGLES, rangeCounts_.data(), GL_UNSIGNED_INT, rangeOffsets_.data(),
                              (int)rangeCount);
    } else {
      pfn_glDrawElements(GL_TRIANGLES, m.indexCount, GL_UNSIGNED_INT, nullptr);
    }
    if (blended) {
      pfn_glDepthMask(1);
      if (wasCull) pfn_glEnable(GL_CULL_FACE);
      if (blendOk_ && litBlend_ == 2)
        pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    if (vaoBound)
      pfn_glBindVertexArray(defaultVao_);
    else
      for (int a = 0; a < 8; a++) pfn_glDisableVertexAttribArray((unsigned)a);
    pfn_glUseProgram(program_);
  }

  // the frame drawn so far, copied into a screen-sized texture (the water's
  // refraction, _rt_FullFrameFB of the post process); the rest of the frame
  // draws on top, as in the Vulkan path
  bool CopyFrame() {
    if (screenW_ <= 0 || screenH_ <= 0 || !pfn_glCopyTexSubImage2D) return false;
    if (!frameCopy_ || frameCopyW_ != screenW_ || frameCopyH_ != screenH_) {
      if (!frameCopy_) {
        frameCopy_ = new TexRec();
        pfn_glGenTextures(1, &frameCopy_->id);
        frameCopyHandle_ = nextTexHandle_++;
        textures_[frameCopyHandle_] = frameCopy_;
      }
      pfn_glBindTexture(GL_TEXTURE_2D, frameCopy_->id);
      pfn_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, screenW_, screenH_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
      frameCopyW_ = screenW_;
      frameCopyH_ = screenH_;
    }
    pfn_glBindTexture(GL_TEXTURE_2D, frameCopy_->id);
    pfn_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, screenW_, screenH_);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
    return true;
  }

  uint32_t GrabFrameTexture() override { return camPass_ ? 0 : (CopyFrame() ? frameCopyHandle_ : 0); }

  // ---- the render target camera's feed (_rt_camera, point_camera) ------------
  // an offscreen framebuffer, colour RGBA8 + a depth renderbuffer; the colour
  // texture's handle persists (Source keeps the render target texture too)
  bool EnsureCameraTarget(int w, int h) {
    if (camColorTex_ && camW_ == w && camH_ == h) return true;
    if (!camColorTex_) {
      camColorTex_ = new TexRec();
      pfn_glGenTextures(1, &camColorTex_->id);
      camColorHandle_ = nextTexHandle_++;
      textures_[camColorHandle_] = camColorTex_;
    }
    if (!camDepthRbo_) pfn_glGenRenderbuffers(1, &camDepthRbo_);
    pfn_glBindTexture(GL_TEXTURE_2D, camColorTex_->id);
    pfn_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F /*GL_CLAMP_TO_EDGE*/);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
    pfn_glBindRenderbuffer(0x8D41 /*GL_RENDERBUFFER*/, camDepthRbo_);
    pfn_glRenderbufferStorage(0x8D41, 0x81A6 /*GL_DEPTH_COMPONENT24*/, w, h);
    pfn_glBindRenderbuffer(0x8D41, 0);
    if (!camFbo_) pfn_glGenFramebuffers(1, &camFbo_);
    pfn_glBindFramebuffer(0x8D40 /*GL_FRAMEBUFFER*/, camFbo_);
    pfn_glFramebufferTexture2D(0x8D40, 0x8CE0 /*GL_COLOR_ATTACHMENT0*/, GL_TEXTURE_2D, camColorTex_->id, 0);
    pfn_glFramebufferRenderbuffer(0x8D40, 0x8D00 /*GL_DEPTH_ATTACHMENT*/, 0x8D41, camDepthRbo_);
    const unsigned st = pfn_glCheckFramebufferStatus(0x8D40);
    pfn_glBindFramebuffer(0x8D40, 0);
    if (st != 0x8CD5 /*GL_FRAMEBUFFER_COMPLETE*/) {
      std::fprintf(stderr, "[gl] camera framebuffer incomplete 0x%X\n", st);
      return false;
    }
    camW_ = w;
    camH_ = h;
    return true;
  }

  bool BeginCameraRender(int w, int h) override {
    if (!coreShaders_ || !worldProgram_ || shadowPass_ || camPass_) return false;
    if (!pfn_glGenFramebuffers || !pfn_glBindFramebuffer || !pfn_glFramebufferTexture2D ||
        !pfn_glCheckFramebufferStatus || !pfn_glGenRenderbuffers || !pfn_glRenderbufferStorage ||
        !pfn_glFramebufferRenderbuffer || w < 8 || h < 8)
      return false;
    if (!EnsureCameraTarget(w, h)) return false;
    pfn_glGetIntegerv(0x0BA2 /*GL_VIEWPORT*/, savedViewport_);
    pfn_glBindFramebuffer(0x8D40, camFbo_);
    pfn_glViewport(0, 0, w, h);
    pfn_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);  // the frame's clear colour
    camPass_ = true;
    return true;
  }

  uint32_t EndCameraRender() override {
    if (!camPass_) return 0;
    pfn_glBindFramebuffer(0x8D40, 0);
    pfn_glViewport(savedViewport_[0], savedViewport_[1], savedViewport_[2], savedViewport_[3]);
    pfn_glUseProgram(program_);
    camPass_ = false;
    return camColorHandle_;
  }

  void SetIndexRanges(const uint32_t* firstCount, size_t n) override {
    ranges_ = firstCount;
    rangeCount_ = firstCount ? n : 0;
  }

  // ---- GPU timer queries: a ring of 3 frames, read when the results are ready
  void EnableGpuTiming(bool on) override {
    gpuOn_ = on && pfn_glGenQueries && pfn_glQueryCounter && pfn_glGetQueryObjectui64v && coreProfile_;
    if (gpuOn_ && !gpuQ_[0][0]) for (auto& q : gpuQ_) pfn_glGenQueries(kGpuMarks, q);
  }
  void GpuMarker(const char* name) override {
    if (!gpuOn_ || gpuCount_ >= kGpuMarks) return;
    pfn_glQueryCounter(gpuQ_[gpuRing_][gpuCount_], 0x8E28 /*GL_TIMESTAMP*/);
    gpuNames_[gpuRing_][gpuCount_++] = name;
  }
  void GpuFrameEdge() {  // at BeginFrame: close the last frame's set, read the oldest ready one
    if (!gpuOn_) return;
    if (gpuCount_) {
      gpuSetCount_[gpuRing_] = gpuCount_;
      gpuRing_ = (gpuRing_ + 1) % 3;
      gpuCount_ = 0;
    }
    const int oldest = gpuRing_;  // written 3 frames ago
    const uint32_t n = gpuSetCount_[oldest];
    if (n >= 2) {
      int ready = 0;
      pfn_glGetQueryObjectiv(gpuQ_[oldest][n - 1], 0x8867 /*GL_QUERY_RESULT_AVAILABLE*/, &ready);
      if (ready) {
        unsigned long long t[kGpuMarks];
        for (uint32_t i = 0; i < n; i++) pfn_glGetQueryObjectui64v(gpuQ_[oldest][i], 0x8866 /*GL_QUERY_RESULT*/, &t[i]);
        for (uint32_t i = 0; i + 1 < n; i++) gpuSums_[gpuNames_[oldest][i]] += (double)(t[i + 1] - t[i]) * 1e-6;
        gpuFrames_++;
      }
      gpuSetCount_[oldest] = 0;
    }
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

  void SetFlashlight(bool on, const float pos[3], const float dir[3], float fovDeg, float farZ,
                     float linearAtten) override {
    for (float& f : flash_) f = 0.f;
    if (!on) return;
    const float half = fovDeg * 0.5f * 3.14159265f / 180.f;
    flash_[0] = pos[0]; flash_[1] = pos[1]; flash_[2] = pos[2]; flash_[3] = shadowReady_ ? 2.f : 1.f;
    flash_[4] = dir[0]; flash_[5] = dir[1]; flash_[6] = dir[2]; flash_[7] = farZ;
    flash_[8] = 0.35f; /* r_flashlightshadowatten */ flash_[9] = cookieTex_ ? 1.f : 0.f; flash_[10] = linearAtten;
    flash_[11] = std::tan(half);
  }
  void SetFlashlightTexture(uint32_t texture) override { cookieTex_ = texture; }

  bool BeginShadowPass(int size, const Mat4& lightViewProj) override {
    if (!shadowProgram_ || !pfn_glGenFramebuffers || !pfn_glBindFramebuffer ||
        !pfn_glFramebufferTexture2D || !pfn_glCheckFramebufferStatus || size < 64)
      return false;
    if (!shadowFbo_ || shadowSize_ != size) {
      if (!shadowTex_) pfn_glGenTextures(1, &shadowTex_);
      pfn_glBindTexture(GL_TEXTURE_2D, shadowTex_);
      pfn_glTexImage2D(GL_TEXTURE_2D, 0, 0x81A6 /*GL_DEPTH_COMPONENT24*/, size, size, 0,
                       0x1902 /*GL_DEPTH_COMPONENT*/, GL_FLOAT, nullptr);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F /*GL_CLAMP_TO_EDGE*/);
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
      if (!shadowFbo_) pfn_glGenFramebuffers(1, &shadowFbo_);
      pfn_glBindFramebuffer(0x8D40 /*GL_FRAMEBUFFER*/, shadowFbo_);
      pfn_glFramebufferTexture2D(0x8D40, 0x8D00 /*GL_DEPTH_ATTACHMENT*/, GL_TEXTURE_2D, shadowTex_, 0);
      pfn_glDrawBuffer(0);
      pfn_glReadBuffer(0);
      const unsigned st = pfn_glCheckFramebufferStatus(0x8D40);
      pfn_glBindFramebuffer(0x8D40, 0);
      if (st != 0x8CD5 /*GL_FRAMEBUFFER_COMPLETE*/) {
        std::fprintf(stderr, "[gl] shadow framebuffer incomplete 0x%X\n", st);
        return false;
      }
      shadowSize_ = size;
    }
    pfn_glGetIntegerv(0x0BA2 /*GL_VIEWPORT*/, savedViewport_);
    pfn_glBindFramebuffer(0x8D40, shadowFbo_);
    pfn_glViewport(0, 0, size, size);
    pfn_glClear(GL_DEPTH_BUFFER_BIT);
    if (cull_) pfn_glDisable(GL_CULL_FACE);
    shadowVP_ = lightViewProj;
    shadowPass_ = true;
    shadowStateDirty_ = true;
    return true;
  }

  void EndShadowPass() override {
    if (!shadowPass_) return;
    pfn_glBindFramebuffer(0x8D40, 0);
    pfn_glViewport(savedViewport_[0], savedViewport_[1], savedViewport_[2], savedViewport_[3]);
    if (cull_) pfn_glEnable(GL_CULL_FACE);
    pfn_glUseProgram(program_);
    shadowPass_ = false;
    shadowStateDirty_ = true;
    shadowReady_ = true;
    if (flash_[3] > 0.5f) flash_[3] = 2.f;
  }

  // the sampling of a mipmapped texture for the current filtering settings
  void ApplyFiltering(const TexRec& t) {
    pfn_glBindTexture(GL_TEXTURE_2D, t.id);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                        filterMode_ == 0 ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, std::clamp(picmip_, 0, t.levels - 1));
    if (maxAniso_ > 1)
      pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY,
                          filterMode_ >= 2 ? std::min(filterMode_, maxAniso_) : 1);
  }

  void SetTextureFiltering(int mode, int picmip) override {
    mode = std::clamp(mode, 0, 16);
    picmip = std::clamp(picmip, 0, 4);
    if (mode == filterMode_ && picmip == picmip_) return;
    filterMode_ = mode;
    picmip_ = picmip;
    for (auto& [h, t] : textures_)
      if (t->levels > 1) ApplyFiltering(*t);
    pfn_glBindTexture(GL_TEXTURE_2D, 0);
  }

  void SetCullBackFaces(bool on) override {
    if (on == cull_) return;
    cull_ = on;
    if (on) {
      pfn_glFrontFace(GL_CW);
      pfn_glEnable(GL_CULL_FACE);
    } else {
      pfn_glDisable(GL_CULL_FACE);
    }
  }

  // mat_wireframe: all triangles are drawn as edges (GL line polygons)
  void SetWireframe(bool on) override {
    if (!pfn_glPolygonMode) return;
    wireframe_ = on;
    pfn_glPolygonMode(GL_FRONT_AND_BACK, on ? GL_LINE : GL_FILL);
  }

  void DrawMesh(uint32_t mesh, uint32_t texture, const Mat4& vp, float tr, float tg,
                float tb, bool blend) override {
    auto mi = meshes_.find(mesh);
    if (mi == meshes_.end()) return;
    const MeshRec& m = *mi->second;

    unsigned texId = checkerTex_ ? checkerTex_->id : 0;
    if (texture) {
      auto ti = textures_.find(texture);
      if (ti != textures_.end()) texId = ti->second->id;
      if (texture == defaultTexHandle_) blend = false;
    }
    // blending: alpha=0 texture texels are the only transparent fixture;
    // global blend stays on (see Init), so no enable/disable here.

    pfn_glUniformMatrix4fv(locViewProj_, 1, false, vp.m);
    pfn_glUniform3f(locTint_, tr * tone_, tg * tone_, tb * tone_);
    // a blended draw takes the texel's alpha and writes no depth (as the Vulkan plainBlend pipeline)
    pfn_glUniform1f(locBlend_, blend ? 1.f : 0.f);
    if (blend) {
      pfn_glDepthMask(0);
      // the blended plain quads are the shadows and decals: they sit a hair
      // off their surface, and the polygon offset pulls them toward the
      // viewer so the coplanar floor never wins the depth test (Source's
      // decal/shadow depth bias; same bias on the Vulkan plainBlend pipeline)
      pfn_glEnable(GL_POLYGON_OFFSET_FILL);
      pfn_glPolygonOffset(-1.f, -1.f);
    }
    // the Vulkan plain pipeline has no face culling at all, so plain draws here
    // are two-sided too (blob shadows, decals and particles are single quads)
    const bool wasCull = cull_;
    if (wasCull) pfn_glDisable(GL_CULL_FACE);
    pfn_glBindTexture(GL_TEXTURE_2D, texId);
    pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
    pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
    pfn_glVertexAttribPointer(0, 3, GL_FLOAT, false, (int)MeshLayout::kStride,
                              (const void*)MeshLayout::kPosOffset);
    pfn_glEnableVertexAttribArray(0);
    pfn_glVertexAttribPointer(1, 2, GL_FLOAT, false, (int)MeshLayout::kStride,
                              (const void*)MeshLayout::kUVOffset);
    pfn_glEnableVertexAttribArray(1);
    pfn_glVertexAttribPointer(2, 4, GL_FLOAT, false, (int)MeshLayout::kStride,
                              (const void*)MeshLayout::kColorOffset);
    pfn_glEnableVertexAttribArray(2);
    pfn_glDrawElements(GL_TRIANGLES, m.indexCount, GL_UNSIGNED_INT, nullptr);
    if (wasCull) pfn_glEnable(GL_CULL_FACE);
    if (blend) {
      pfn_glDisable(GL_POLYGON_OFFSET_FILL);
      pfn_glDepthMask(1);
    }
    // error watchdog (sampled: glGetError syncs with the driver, so it runs on
    // every 1024th draw only; catches core-context mistakes like vao loss)
    unsigned err = (drawErrLogged_ < 3 && (++drawCheck_ & 1023u) == 0) ? pfn_glGetError() : 0;
    if (err != 0) {
      drawErrLogged_++;
      std::fprintf(stderr, "[gl] draw error 0x%X (mesh idx=%d)\n", err,
                   m.indexCount);
    }
  }

  // 2D pass: Mesh2DLayout (pos2 uv2 rgba). The blend func is switched per
  // draw (Source's BG_NORMAL / BG_ADDITIVE); no Enable/Disable toggling since
  // the state lives for the whole frame. On the driver with the broken blend
  // enable the uCutout uniform degrades the pass to the old cutout look.
  void Draw2DMesh(uint32_t mesh, uint32_t texture, const Mat4& ortho, bool additive) override {
    auto mi = meshes_.find(mesh);
    if (mi == meshes_.end() || !uiProgram_) return;
    const MeshRec& m = *mi->second;
    unsigned texId = checkerTex_ ? checkerTex_->id : 0;
    if (texture) {
      auto ti = textures_.find(texture);
      if (ti != textures_.end()) texId = ti->second->id;
    }
    if (blendOk_) {
      if (additive) pfn_glBlendFunc(GL_SRC_ALPHA, GL_ONE);
      else pfn_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                   GL_ONE_MINUS_SRC_ALPHA);
    }
    pfn_glUseProgram(uiProgram_);
    pfn_glUniformMatrix4fv(locUiViewProj_, 1, false, ortho.m);
    pfn_glUniform1i(locUiTex_, 0);
    pfn_glUniform1f(locUiCutout_, blendOk_ ? 0.f : 1.f);
    pfn_glActiveTexture(GL_TEXTURE0);
    pfn_glBindTexture(GL_TEXTURE_2D, texId);
    pfn_glDisableVertexAttribArray(3);
    pfn_glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
    pfn_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
    const int stride = (int)Mesh2DLayout::kStride;
    pfn_glVertexAttribPointer(0, 2, GL_FLOAT, false, stride,
                              (const void*)Mesh2DLayout::kPosOffset);
    pfn_glEnableVertexAttribArray(0);
    pfn_glVertexAttribPointer(1, 2, GL_FLOAT, false, stride,
                              (const void*)Mesh2DLayout::kUVOffset);
    pfn_glEnableVertexAttribArray(1);
    pfn_glVertexAttribPointer(2, 4, GL_FLOAT, false, stride,
                              (const void*)Mesh2DLayout::kColorOffset);
    pfn_glEnableVertexAttribArray(2);
    pfn_glDrawElements(GL_TRIANGLES, m.indexCount, GL_UNSIGNED_INT, nullptr);
    pfn_glUseProgram(program_);  // back to the plain program for DrawMesh
  }

  bool CaptureFrame(std::vector<uint8_t>& rgb, int& outW, int& outH, int wantW = 0,
                    int wantH = 0) override {
    int v[4] = {0, 0, 0, 0};
    pfn_glGetIntegerv(0x0CA2 /*GL_VIEWPORT*/, v);
    int w = v[2], h = v[3];
    if (w <= 0 || h <= 0) {
      w = wantW;
      h = wantH;
    }
    if (w <= 0 || h <= 0 || !pfn_glReadPixels) {
      std::fprintf(stderr, "[gl] capture: viewport %dx%d, readPixels=%d\n", w, h,
                   pfn_glReadPixels != nullptr);
      return false;
    }
    std::vector<uint8_t> raw((size_t)w * h * 3);
    pfn_glReadPixels(0, 0, w, h, 0x1907 /*GL_RGB*/, 0x1401 /*GL_UNSIGNED_BYTE*/, raw.data());
    // flip Y (the GL origin is bottom-left)
    rgb.assign((size_t)w * h * 3, 0);
    for (int y = 0; y < h; y++)
      std::memcpy(rgb.data() + (size_t)y * w * 3, raw.data() + (size_t)(h - 1 - y) * w * 3,
                  (size_t)w * 3);
    outW = w;
    outH = h;
    return true;
  }

 private:
  unsigned CompileOne(unsigned type, const char* src) {
    unsigned s = pfn_glCreateShader(type);
    pfn_glShaderSource(s, 1, &src, nullptr);
    pfn_glCompileShader(s);
    int ok = 0;
    pfn_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      int len = 0;
      pfn_glGetShaderiv(s, GL_INFO_LOG_LENGTH, &len);
      std::vector<char> log((size_t)len + 1, 0);
      pfn_glGetShaderInfoLog(s, len, nullptr, log.data());
      std::fprintf(stderr, "[gl] shader compile failed: %s\n", log.data());
    }
    return s;
  }

  unsigned CompileProgram(bool coreShader) {
    return CompileProgramFrom(coreShader,
                              coreShader ? kVertexShader330 : kVertexShader120,
                              coreShader ? kFragmentShader330 : kFragmentShader120,
                              {"aPos", "aUV", "aCol"});
  }

  // attribs[i] is bound to location i on compatibility (120) contexts
  unsigned CompileProgramFrom(bool coreShader, const char* vsSrc, const char* fsSrc,
                              std::vector<const char*> attribs) {
    unsigned prog = pfn_glCreateProgram();
    unsigned vs = CompileOne(GL_VERTEX_SHADER, vsSrc);
    unsigned fs = CompileOne(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) { pfn_glDeleteShader(vs); pfn_glDeleteShader(fs); return 0; }
    if (!coreShader) {
      for (size_t i = 0; i < attribs.size(); i++)
        pfn_glBindAttribLocation(prog, (unsigned)i, attribs[i]);
    }
    pfn_glAttachShader(prog, vs);
    pfn_glAttachShader(prog, fs);
    pfn_glLinkProgram(prog);
    int ok = 0;
    pfn_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
      int len = 0;
      pfn_glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
      std::vector<char> log((size_t)len + 1, 0);
      pfn_glGetProgramInfoLog(prog, len, nullptr, log.data());
      std::fprintf(stderr, "[gl] link failed: %s\n", log.data());
      prog = 0;
    }
    pfn_glDeleteShader(vs);
    pfn_glDeleteShader(fs);
    return prog;
  }

  TexRec* MakeCheckerTexture() {
    constexpr int kSize = 64;
    ImageRgba img;
    img.w = img.h = kSize;
    img.pixels.resize((size_t)kSize * kSize * 4);
    for (int y = 0; y < kSize; y++)
      for (int x = 0; x < kSize; x++) {
        int k = ((x / 8) + (y / 8)) & 1;
        uint8_t c = k ? 40 : 180;
        size_t p = ((size_t)y * kSize + x) * 4;
        img.pixels[p] = img.pixels[p + 1] = img.pixels[p + 2] = c;
        img.pixels[p + 3] = 255;
      }
    TexRec* rec = new TexRec();
    pfn_glGenTextures(1, &rec->id);
    pfn_glBindTexture(GL_TEXTURE_2D, rec->id);
    pfn_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.w, img.h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, img.pixels.data());
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    pfn_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return rec;
  }

  std::unordered_map<uint32_t, MeshRec*> meshes_;
  std::unordered_map<uint32_t, TexRec*> textures_;
  int filterMode_ = 1, picmip_ = 0;  // trilinear by default (mat_trilinear off, but mips on)
  int maxAniso_ = 0;                 // 0: no anisotropic filtering on this driver
  unsigned program_ = 0;
  unsigned defaultVao_ = 0;
  int locViewProj_ = -1, locTex_ = -1, locTint_ = -1, locBlend_ = -1;
  unsigned litProgram_ = 0;
  int locLitViewProj_ = -1, locLitTex_ = -1, locLitLM_ = -1;
  int locFlashPos_ = -1, locFlashDir_ = -1, locFlashCone_ = -1, locCookie_ = -1;
  int locShadow_ = -1, locShadowTexel_ = -1, locTone_ = -1, locLitBlend_ = -1;
  int locFog_ = -1, locFogColor_ = -1, locEye_ = -1;
  float litFog_[4] = {0.f, 1.f, 1.f, 0.f};
  float litFogColor_[3] = {0.f, 0.f, 0.f};
  float litEye_[3] = {0.f, 0.f, 0.f};
  int litStride_ = (int)LitMeshLayout::kStride;  // the world meshes go through the lit path at their stride
  unsigned worldProgram_ = 0;
  std::map<std::string, int> worldLoc_;
  int wViewProj_ = -1, wFlashPos_ = -1, wFlashDir_ = -1, wFlashCone_ = -1, wTone_ = -1;
  int wEye_ = -1, wEnvTint_ = -1, wFlags_ = -1, wDetail_ = -1, wExtra_ = -1;
  int wWater1_ = -1, wWater2_ = -1, wFog_ = -1, wShadowTexel_ = -1;
  uint32_t whiteTexH_ = 0, flatNormalH_ = 0, blackTexH_ = 0;
  TexRec* frameCopy_ = nullptr;  // the water's copy of the frame (GrabFrameTexture)
  uint32_t frameCopyHandle_ = 0;
  int frameCopyW_ = 0, frameCopyH_ = 0;
  int litBlend_ = 0;
  float litAlpha_ = 1.f, litRef_ = 0.5f;
  float tone_ = 1.f;
  int screenW_ = 0, screenH_ = 0;
  // GPU timer queries
  static constexpr uint32_t kGpuMarks = 48;
  bool gpuOn_ = false;
  unsigned gpuQ_[3][kGpuMarks] = {};
  const char* gpuNames_[3][kGpuMarks] = {};
  uint32_t gpuSetCount_[3] = {0, 0, 0};
  int gpuRing_ = 0;
  uint32_t gpuCount_ = 0;
  std::map<std::string, double> gpuSums_;
  int gpuFrames_ = 0;
  // SetIndexRanges for the next world draw
  const uint32_t* ranges_ = nullptr;
  size_t rangeCount_ = 0;
  std::vector<int> rangeCounts_;
  std::vector<const void*> rangeOffsets_;
  // the post process: programs, _rt_SmallFB0/1, the meter's pixel buffer
  unsigned postDown_ = 0, postBlur_ = 0, postAdd_ = 0;
  int locPdTaps01_ = -1, locPdTaps23_ = -1, locPdTint_ = -1, locPbDir_ = -1, locPbScale_ = -1;
  unsigned smallTex_[2] = {0, 0}, smallFbo_[2] = {0, 0}, lumaPbo_ = 0;
  int smallW_ = 0, smallH_ = 0, lumaW_ = 0, lumaH_ = 0;
  bool lumaPending_ = false, lumaReady_ = false;
  std::vector<uint8_t> lumaRaw_, lumaCpu_;
  // temporal AA: the depth copy, two RGBA8 history textures and the program
  unsigned taaProgram_ = 0, taaDepth_ = 0, taaHistory_[2] = {0, 0};
  int taaW_ = 0, taaH_ = 0, taaIndex_ = 0;
  bool taaValid_ = false;
  int locTaaInvVP_ = -1, locTaaPrevVP_ = -1, locTaaParams_ = -1, locTaaJitter_ = -1,
      locTaaTexel_ = -1, locTaaColor_ = -1, locTaaDepth_ = -1, locTaaHistory_ = -1;
  unsigned shadowProgram_ = 0, shadowFbo_ = 0, shadowTex_ = 0;
  int locShVP_ = -1, locShTex_ = -1, locShPos_ = -1, locShDir_ = -1;
  int shadowSize_ = 0, savedViewport_[4] = {0, 0, 0, 0};
  bool shadowPass_ = false, shadowReady_ = false;
  // the camera feed (_rt_camera): an offscreen FBO + its persistent colour handle
  unsigned camFbo_ = 0, camDepthRbo_ = 0;
  TexRec* camColorTex_ = nullptr;
  uint32_t camColorHandle_ = 0;
  int camW_ = 0, camH_ = 0;
  bool camPass_ = false;
  // the depth pass' program state is per pass, not per caster
  bool shadowStateDirty_ = true;
  unsigned lastShadowTex_ = 0;
  Mat4 shadowVP_;
  uint32_t cookieTex_ = 0;
  float flash_[12] = {0};
  unsigned uiProgram_ = 0;
  int locUiViewProj_ = -1, locUiTex_ = -1, locUiCutout_ = -1;
  bool blendOk_ = false;  // false: the driver rejects glEnable(GL_BLEND)
  uint32_t whiteLmHandle_ = 0;
  bool coreProfile_ = false, coreShaders_ = false;
  bool wireframe_ = false;
  bool cull_ = false;
  int drawErrLogged_ = 0;
  unsigned drawCheck_ = 0;
  uint32_t nextMeshHandle_ = 1, nextTexHandle_ = 1;
  TexRec* checkerTex_ = nullptr;
  uint32_t defaultTexHandle_ = 0;
};

IRenderer* CreateGlRenderer() { return new GlRenderer(); }

} // namespace xs::rhi
