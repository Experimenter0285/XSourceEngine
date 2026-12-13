#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Source's bloom blur (BlurFilterX / BlurFilterY, BlurFilter_ps2x; сверено с
// SDK 2013, код свой): a 25-texel gaussian in 13 bilinear taps along one axis,
// the tap offsets 1.3366 3.4295 5.4264 7.4359 9.4436 11.4401 texels with the
// weights 0.2013 (centre) 0.2185 0.0821 0.0461 0.0262 0.0162 0.0102 per side,
// then times scale_factor ($bloomamount on the Y pass).
layout(location = 0) in vec2 vUV;

layout(push_constant) uniform Push {
  vec4 dir;    // xy: one texel along the blur axis (uv)
  vec4 scale;  // rgb: the scale factor
} pc;

layout(set = 0, binding = 0) uniform sampler2D uTex;

layout(location = 0) out vec4 outColor;

const float kOff[6] = float[6](1.3366, 3.4295, 5.4264, 7.4359, 9.4436, 11.4401);
const float kW[6] = float[6](0.2185, 0.0821, 0.0461, 0.0262, 0.0162, 0.0102);

void main() {
  vec4 c = texture(uTex, vUV) * 0.2013;
  for (int i = 0; i < 6; i++) {
    vec2 o = pc.dir.xy * kOff[i];
    c += (texture(uTex, vUV + o) + texture(uTex, vUV - o)) * kW[i];
  }
  outColor = vec4(c.rgb * pc.scale.rgb, c.a);
}
