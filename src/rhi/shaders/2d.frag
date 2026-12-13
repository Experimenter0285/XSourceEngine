#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// UI fragment: texel times the vertex rgba. The alpha comes from the font
// atlas coverage; the blending itself (transparent or additive) is a state of
// the pipeline, as Source's BG_NORMAL and BG_ADDITIVE quads.
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vCol;

layout(set = 0, binding = 0) uniform sampler2D uTex;

layout(location = 0) out vec4 outColor;

void main() {
  vec4 t = texture(uTex, vUV);
  // the bloom composite (a negative vertex alpha = -threshold): only the light
  // above the threshold, rescaled, times the colour, added (the additive state)
  if (vCol.a < 0.0) {
    float th = -vCol.a;
    outColor = vec4(max(t.rgb - vec3(th), vec3(0.0)) / max(1.0 - th, 0.05) * vCol.rgb, 1.0);
    return;
  }
  outColor = vec4(t.rgb * vCol.rgb, t.a * vCol.a);
}
