#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Lit world geometry: position, texture uv, vertex colour, lightmap uv.
// The projection is the OpenGL one (depth -w..w); z is mapped to Vulkan's 0..w here.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec3 aCol;
layout(location = 3) in vec2 aLM;

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 flashPos;   // xyz, w = 1 when the flashlight is on
  vec4 flashDir;   // xyz, w = far distance
  vec4 flashCone;  // cos outer, cos inner, linear attenuation
  vec4 tone;
} pc;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec3 vCol;
layout(location = 2) out vec2 vLM;
layout(location = 3) out vec3 vWorld;

void main() {
  vec4 p = pc.viewProj * vec4(aPos, 1.0);
  p.z = (p.z + p.w) * 0.5;
  gl_Position = p;
  vUV = aUV;
  vCol = aCol;
  vLM = aLM;
  vWorld = aPos;
}
