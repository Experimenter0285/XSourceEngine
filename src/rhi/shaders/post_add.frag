#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Engine_Post's bloom term (Engine_Post_ps2x: outColor.rgb += BloomFactor *
// bloom, BloomFactor 1; the bloom amount was applied by the Y blur): the
// quarter-size bloom, bilinearly stretched over the frame, added (ONE, ONE).
layout(location = 0) in vec2 vUV;

layout(set = 0, binding = 0) uniform sampler2D uTex;

layout(location = 0) out vec4 outColor;

void main() { outColor = vec4(texture(uTex, vUV).rgb, 0.0); }
