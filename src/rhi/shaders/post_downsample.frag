#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Source's bloom downsample (Downsample_nohdr, the non-CS:S shape; сверено с
// SDK 2013 downsample_nohdr.cpp / Downsample_nohdr_ps2x.fxc, код свой): four
// bilinear taps of the frame cover a 4 x 4 block; each tap is "shaped" as
// pow(colour, r_bloomtintexponent) * dot(colour, r_bloomtint) on the 8-bit
// (gamma) frame values, so dark texels hardly bloom; the four are averaged.
// The alpha carries the exposure meter: the linear luminance of the block
// (luminance_compare_ps2x weights 0.2125 0.7154 0.0721 on the decoded frame),
// stored as L^(1/2.2) for the 8-bit target.
layout(location = 0) in vec2 vUV;

layout(push_constant) uniform Push {
  vec4 taps01;  // the first two tap offsets (uv)
  vec4 taps23;  // the last two
  vec4 tint;    // rgb r_bloomtint{r,g,b}, w r_bloomtintexponent
} pc;

layout(set = 0, binding = 0) uniform sampler2D uTex;

layout(location = 0) out vec4 outColor;

vec3 Shape(vec2 uv, inout float lum) {
  vec3 p = texture(uTex, uv).rgb;
  lum += dot(pow(p, vec3(2.2)), vec3(0.2125, 0.7154, 0.0721));
  return pow(p, vec3(pc.tint.w)) * dot(p, pc.tint.rgb);
}

void main() {
  float lum = 0.0;
  vec3 s = Shape(vUV + pc.taps01.xy, lum) + Shape(vUV + pc.taps01.zw, lum) +
           Shape(vUV + pc.taps23.xy, lum) + Shape(vUV + pc.taps23.zw, lum);
  outColor = vec4(s * 0.25, pow(clamp(lum * 0.25, 0.0, 1.0), 1.0 / 2.2));
}
