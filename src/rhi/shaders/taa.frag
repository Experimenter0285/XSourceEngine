#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Camera-only temporal resolve (Vulkan). The current depth is reconstructed
// with the inverse view-projection, reprojected with the previous VP and
// clamped to the 3x3 current neighbourhood; no motion vectors yet.
layout(location = 0) in vec2 vUV;

layout(push_constant) uniform Push {
  mat4 invVP;
  mat4 prevVP;
  vec4 params;   // x history weight, y clamp scale, z reset
  vec4 jitter;   // xy current pixels, zw previous pixels
  vec2 texel;
} pc;

layout(set = 0, binding = 0) uniform sampler2D uColor;
layout(set = 0, binding = 1) uniform sampler2D uDepth;
layout(set = 0, binding = 2) uniform sampler2D uHistory;

layout(location = 0) out vec4 outColor;

vec3 World(vec2 uv, float d) {
  vec4 c = vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
  vec4 w = pc.invVP * c;
  return w.xyz / w.w;
}

void main() {
  vec3 cur = texture(uColor, vUV).rgb;
  float d = texture(uDepth, vUV).r;
  vec3 mn = cur, mx = cur;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++) {
      vec3 s = texture(uColor, vUV + vec2(x, y) * pc.texel).rgb;
      mn = min(mn, s);
      mx = max(mx, s);
    }
  vec3 mid = (mn + mx) * 0.5, ext = (mx - mn) * max(0.5, pc.params.y);
  mn = mid - ext;
  mx = mid + ext;
  vec2 prevUV = vUV;
  bool valid = true;
  // Far/sky pixels keep screen-space history instead of rejecting it: no
  // receivable depth means reprojecting made the sky jitter every frame.
  if (d < 0.99999) {
    vec3 w = World(vUV, d);
    vec4 p = pc.prevVP * vec4(w, 1.0);
    if (p.w > 1e-6) prevUV = p.xy / p.w * 0.5 + 0.5;
    else valid = false;
    prevUV += (pc.jitter.zw - pc.jitter.xy) * pc.texel;
    valid = valid && prevUV.x > 0.0 && prevUV.x < 1.0 && prevUV.y > 0.0 && prevUV.y < 1.0;
  }
  vec3 hist = clamp(texture(uHistory, prevUV).rgb, mn, mx);
  float wt = valid ? clamp(pc.params.x, 0.0, 0.98) : 0.0;
  if (pc.params.z > 0.5) wt = 0.0;
  outColor = vec4(mix(cur, hist, wt), 1.0);
}
