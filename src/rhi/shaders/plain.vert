#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Plain geometry: position, texture uv, vertex rgba. Same depth mapping as lit.vert.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aCol;

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 tint;   // rgb tint; w = 1 when the draw blends with the background
} pc;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vCol;

void main() {
  vec4 p = pc.viewProj * vec4(aPos, 1.0);
  p.z = (p.z + p.w) * 0.5;
  gl_Position = p;
  vUV = aUV;
  vCol = aCol;
}
