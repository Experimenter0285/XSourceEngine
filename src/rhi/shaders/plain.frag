#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vCol;

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 tint;
} pc;

layout(set = 0, binding = 0) uniform sampler2D uTex;

layout(location = 0) out vec4 outColor;

void main() {
  vec4 t = texture(uTex, vUV);
  // opaque draws are alpha 1 (as the OpenGL path); blended draws keep the
  // texel's alpha, faded by the vertex colour's
  float a = pc.tint.w > 0.5 ? t.a * vCol.a : 1.0;
  outColor = vec4(t.rgb * vCol.rgb * pc.tint.rgb, a);
}
