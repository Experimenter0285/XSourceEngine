#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// The flashlight's depth pass: the distance along the light's axis over its far
// distance (a linear depth the lit shader compares in the same basis). Masked
// texels (fences, foliage) cut out: their shadow keeps the holes, as in Source.
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec3 vCol;
layout(location = 2) in vec2 vLM;
layout(location = 3) in vec3 vWorld;

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 flashPos;
  vec4 flashDir;
  vec4 flashCone;
} pc;

layout(set = 0, binding = 0) uniform sampler2D uTex;

void main() {
  if (texture(uTex, vUV).a < 0.5) discard;
  gl_FragDepth = clamp(dot(vWorld - pc.flashPos.xyz, pc.flashDir.xyz) / pc.flashDir.w, 0.0, 1.0);
}
