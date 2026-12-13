#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// The post-process passes' full-screen triangle (no vertex buffer): vUV runs
// 0..1 over the target, (0, 0) at the image's first row.
layout(location = 0) out vec2 vUV;

void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  vUV = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
