#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// Diffuse times lightmap, doubled (the lightmap's 128 is full brightness), plus
// the flashlight. Texels with alpha below one half are cut out (masked textures).
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec3 vCol;
layout(location = 2) in vec2 vLM;
layout(location = 3) in vec3 vWorld;

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 flashPos;   // xyz, w = 1 when on
  vec4 flashDir;   // xyz, w = far distance
  vec4 flashCone;  // shadow attenuation, has cookie, linear attenuation, tan(fov/2)
  vec4 tone;       // x: the HDR tone map scale (Source's integer HDR: every shader multiplies it in),
                   // y: blend mode (0 opaque, 1 alpha, 2 additive), z: $alpha, w: $alphatestreference
} pc;

layout(set = 0, binding = 0) uniform sampler2D uTex;
layout(set = 0, binding = 1) uniform sampler2D uLM;
layout(set = 0, binding = 2) uniform sampler2D uCookie;
layout(set = 0, binding = 3) uniform sampler2D uShadow;  // the flashlight's linear depth

// the flashlight's shadow: 3 x 3 PCF of the depth pass (uv in the frustum's
// 0..1 square; the Vulkan target is upside down against OpenGL's)
float FlashShadow(vec2 uv, float depth) {
  if (pc.flashPos.w < 1.5) return 1.0;
  vec2 suv = vec2(uv.x, 1.0 - uv.y);
  vec2 texel = 1.0 / vec2(textureSize(uShadow, 0));
  float lit = 0.0;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++)
      lit += (depth - 0.0025 <= textureLod(uShadow, suv + vec2(x, y) * texel, 0.0).r) ? 1.0 : 0.0;
  // r_flashlightshadowatten (flashCone.x): the shadowed part keeps this share
  return mix(lit / 9.0, 1.0, pc.flashCone.x);
}

layout(location = 0) out vec4 outColor;

// the flashlight (Source's projected texture effects/flashlight001): the point
// projected through the light's frustum picks the cookie texel, light falls
// as saturate(linear / distance) and fades out between 60 % and 100 % of the
// far distance (squared, as Source), times N.L (the face normal from the screen
// derivatives of the world position)
vec3 Flashlight(vec3 world) {
  // the face normal first: screen derivatives are undefined inside the branches
  // below (the frustum test differs between neighbouring pixels), which made
  // NaN black pixels along the frustum's square edge
  vec3 dx = dFdx(world), dy = dFdy(world);
  vec3 n = cross(dx, dy);
  float nl = length(n);
  if (pc.flashPos.w < 0.5) return vec3(0.0);
  vec3 d = world - pc.flashPos.xyz;
  float dist = max(length(d), 1.0);
  vec3 L = d / dist;
  vec3 f = pc.flashDir.xyz;
  float fz = dot(d, f);
  if (fz <= 1.0) return vec3(0.0);
  vec3 r = normalize(cross(f, abs(f.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
  vec3 u = cross(r, f);
  vec2 uv = vec2(dot(d, r), dot(d, u)) / (fz * pc.flashCone.w) * 0.5 + 0.5;
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return vec3(0.0);
  vec3 cookie = pc.flashCone.y > 0.5 ? textureLod(uCookie, vec2(uv.x, 1.0 - uv.y), 0.0).rgb
                                      : vec3(smoothstep(0.5, 0.35, length(uv - 0.5)));
  // the cookie is clamped at its border (no wrap-around texels) and the light
  // fades out over the outer 4 % of the frustum: no square outline on bright walls
  vec2 edge = smoothstep(vec2(0.0), vec2(0.04), uv) * smoothstep(vec2(1.0), vec2(0.96), uv);
  cookie *= edge.x * edge.y;
  cookie *= FlashShadow(uv, fz / pc.flashDir.w);
  float far2 = pc.flashDir.w * pc.flashDir.w;
  float endFade = clamp((far2 - dist * dist) / (far2 * 0.4), 0.0, 1.0);
  float atten = clamp(pc.flashCone.z / dist, 0.0, 1.0) * endFade;
  float ndl = nl > 1e-8 ? abs(dot(n / nl, L)) : 1.0;
  return max(cookie * (atten * ndl), vec3(0.0));
}

void main() {
  vec4 t = texture(uTex, vUV);
  vec3 l = texture(uLM, vLM).rgb;
  float a = 1.0;
  if (pc.tone.y > 0.5) {
    a = t.a * pc.tone.z;
    if (a < 0.004) discard;
  } else if (t.a < pc.tone.w) {
    discard;
  }
  outColor = vec4(t.rgb * (vCol * l * 2.0 + Flashlight(vWorld)) * pc.tone.x, a);
}
