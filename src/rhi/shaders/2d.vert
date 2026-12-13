#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// 2D UI geometry: position and uvs in window pixels / atlas UV, an rgba vertex
// colour. The projection is the screen ortho of the flush call.
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aCol;

layout(push_constant) uniform Push {
  mat4 viewProj;   // reused slot layout: the first 64 bytes of the plain push
  vec4 tint;       // unused here
} pc;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vCol;

void main() {
  gl_Position = pc.viewProj * vec4(aPos, 0.0, 1.0);
  vUV = aUV;
  vCol = aCol;
}
