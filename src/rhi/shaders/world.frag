#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// The world's LightmappedGeneric / WorldVertexTransition model (the SDK's
// lightmappedgeneric_ps2_3_x, сверено, код свой):
//  - $basetexture2 blended in by the vertex alpha (WorldVertexTransition);
//  - $bumpmap: the tangent-space normal weights the three bump lightmaps
//    (SURF_BUMPLIGHT faces) by saturate(dot(n, bumpBasis[i]))^2 over their sum;
//  - $envmap: the cubemap along the reflection of the eye vector about the
//    bumped world normal, times $envmaptint and the mask ($envmapmask, 1 - base
//    alpha for $basealphaenvmapmask, the normal map's alpha for
//    $normalmapalphaenvmapmask), added to the diffuse result.
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec3 vCol;
layout(location = 2) in vec2 vLM;
layout(location = 3) in vec3 vWorld;
layout(location = 4) in vec3 vNrm;
layout(location = 5) in vec3 vTanS;
layout(location = 6) in vec3 vTanT;
layout(location = 7) in vec2 vExtra;

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 flashPos;
  vec4 flashDir;
  vec4 flashCone;
  vec4 tone;     // x tone map scale, y blend mode, z $alpha, w $alphatestreference
  vec4 eye;      // xyz the eye, w: $envmapsaturation (+10: the mask is the normal map's alpha)
  vec4 envTint;  // rgb $envmaptint (or $phongtint without an envmap), w $envmapcontrast
  vec4 flags;    // x base2 (+2: $bumpmap2), y bump, z bumped lightmaps, w envmap
  vec4 detail;   // x $detailscale, y $detailblendfactor, z $detailblendmode (-1: none), w $selfillum
  vec4 extra;    // rgb $selfillumtint (water: $fogcolor), w: 1 = the Water shader
  vec4 water1;   // water: the two scrolled normal map offsets; non-water: z
                 // $phongexponent, w signed $phongboost (negative = base-alpha mask)
  vec4 water2;   // x $refractamount, y $reflectamount, zw the screen size (w < 0: rows bottom up)
  vec4 fog;      // the world's range fog (env_fog_controller): x fogstart, y fogend,
                 // z fogmaxdensity; the color rides water2.rgb (free on the non-water
                 // draws), the on-flag water2.a
} pc;

layout(set = 0, binding = 0) uniform sampler2D uTex;
layout(set = 0, binding = 1) uniform sampler2D uLM;
layout(set = 0, binding = 2) uniform sampler2D uCookie;
layout(set = 0, binding = 3) uniform sampler2D uShadow;
layout(set = 0, binding = 4) uniform sampler2D uTex2;
layout(set = 0, binding = 5) uniform sampler2D uBump;
layout(set = 0, binding = 6) uniform sampler2D uEnv;
layout(set = 0, binding = 7) uniform sampler2D uMask;
layout(set = 0, binding = 8) uniform sampler2D uBump2;
layout(set = 0, binding = 9) uniform sampler2D uDetailTex;
layout(set = 0, binding = 10) uniform sampler2D uSelfIllum;  // the self-illumination mask (r)
layout(set = 0, binding = 11) uniform sampler2D uRefract;    // the frame behind the water
layout(set = 0, binding = 12) uniform sampler2D uOverlay;    // UnlitTwoTexture's $texture2

layout(location = 0) out vec4 outColor;

const vec3 kBasis0 = vec3(0.81649661, 0.0, 0.57735026);
const vec3 kBasis1 = vec3(-0.40824834, 0.70710677, 0.57735026);
const vec3 kBasis2 = vec3(-0.40824822, -0.70710683, 0.57735026);

// a direction to the octahedral map's uv (the cubemap flattened at load)
vec2 OctUV(vec3 d) {
  d /= max(abs(d.x) + abs(d.y) + abs(d.z), 1e-6);
  vec2 p = d.xy;
  if (d.z < 0.0) p = (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
  return p * 0.5 + 0.5;
}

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

// TextureCombine of the SDK's common_ps_fxc.h ($detailblendmode)
vec4 TextureCombine(vec4 b, vec4 d, int mode, float f) {
  if (mode == 0) b.rgb *= mix(vec3(1.0), 2.0 * d.rgb, f);
  else if (mode == 1) b.rgb += f * d.rgb;
  else if (mode == 2) b.rgb = mix(b.rgb, d.rgb, f * d.a);
  else if (mode == 3) b = mix(b, d, f);
  else if (mode == 4) { b.rgb = mix(b.rgb, d.rgb, f * (1.0 - b.a)); b.a = d.a; }
  else if (mode == 8) b = mix(b, b * d, f);
  return b;
}

// Godot's scene_forward_lights_inc.glsl GGX terms (MIT), adapted to Source's
// phong lobe. The flashlight is the direct light; the lightmap is the diffuse.
float D_GGX(float NoH, float roughness) {
  float a = NoH * roughness;
  float k = roughness / max(1.0 - NoH * NoH + a * a, 1e-5);
  return k * k * 0.31830988618;
}
float V_GGX(float NoL, float NoV, float roughness) {
  return 0.5 / max(mix(2.0 * NoL * NoV, NoL + NoV, roughness), 1e-5);
}
float Schlick5(float u) {
  float m = 1.0 - u;
  float m2 = m * m;
  return m2 * m2 * m;
}

// the Water shader (water_ps2x_helper, сверено, код свой): the normal is the
// mean of three samples of $normalmap (scrolled), it bends the refraction
// ($refractamount) and the reflection; the refraction is fogged toward
// $fogcolor, then lerp(refraction, reflection, pow(1 - N.V, 5)). The
// reflection is the cubemap (the planar reflection pass is not drawn).
vec4 Water() {
  vec3 n0 = texture(uBump, vUV).rgb, n1 = texture(uBump, vUV + pc.water1.xy).rgb,
       n2 = texture(uBump, vUV + pc.water1.zw).rgb;
  vec3 n = normalize((n0 + n1 + n2) * (2.0 / 3.0) - 1.0);
  vec2 suv = gl_FragCoord.xy / abs(pc.water2.zw);
  if (pc.water2.w < 0.0) suv.y = 1.0 - suv.y;
  vec3 refr = texture(uRefract, clamp(suv + n.xy * pc.water2.x * 0.1, vec2(0.001), vec2(0.999))).rgb;
  refr = mix(refr, pc.extra.rgb * pc.tone.x, 0.45);
  vec3 N = normalize(vTanS * n.x + vTanT * n.y + vNrm * n.z);
  vec3 E = pc.eye.xyz - vWorld;
  float ndv = clamp(dot(N, normalize(E)), 0.0, 1.0);
  float fres = pow(1.0 - ndv, 5.0);
  vec3 R = 2.0 * N * dot(N, E) - E;
  vec3 refl = texture(uEnv, OctUV(R)).rgb * pc.envTint.rgb * pc.water2.y * pc.tone.x;
  // The water is drawn in the translucent pass; keep its alpha available to
  // the backend blend state instead of forcing an opaque depth-writing surface.
  return vec4(mix(refr, refl, fres), pc.tone.z);
}

void main() {
  if (pc.extra.w > 0.5) {
    outColor = Water();
    return;
  }
  vec4 t = texture(uTex, vUV);
  float blend = clamp(vExtra.y, 0.0, 1.0);
  bool base2 = mod(pc.flags.x, 2.0) > 0.5;
  if (base2) t = mix(t, texture(uTex2, vUV), blend);
  // UnlitTwoTexture's $texture2 (unlittwotexture_ps2_3_x: base * base2 *
  // modulation): the scanline of the Combine monitor rides its TextureScroll
  // proxy's offset (water1.x, driven over water1.y so not to grow the push
  // block); outside a monitor the flag is down and the sampler unused
  if (pc.water1.y > 0.5) t.rgb *= texture(uOverlay, vec2(vUV.x, fract(vUV.y - pc.water1.x))).rgb;
  if (pc.detail.z >= 0.0) t = TextureCombine(t, texture(uDetailTex, vUV * pc.detail.x), int(pc.detail.z + 0.5), pc.detail.y);
  vec3 n = vec3(0.0, 0.0, 1.0);
  float nA = 1.0;
  if (pc.flags.y > 0.5) {
    vec4 nb = texture(uBump, vUV);
    if (pc.flags.x > 1.5) nb = mix(nb, texture(uBump2, vUV), blend);  // $bumpmap2 blends like the base
    n = normalize(nb.rgb * 2.0 - 1.0);
    nA = nb.a;
  }
  vec3 light;
  if (pc.flags.y > 0.5 && pc.flags.z > 0.5) {
    float s = vExtra.x;
    vec3 l1 = texture(uLM, vLM + vec2(s, 0.0)).rgb;
    vec3 l2 = texture(uLM, vLM + vec2(2.0 * s, 0.0)).rgb;
    vec3 l3 = texture(uLM, vLM + vec2(3.0 * s, 0.0)).rgb;
    vec3 dp = clamp(vec3(dot(n, kBasis0), dot(n, kBasis1), dot(n, kBasis2)), 0.0, 1.0);
    dp *= dp;
    light = (dp.x * l1 + dp.y * l2 + dp.z * l3) / max(dp.x + dp.y + dp.z, 1e-4);
  } else {
    light = texture(uLM, vLM).rgb;
  }
  float a = 1.0;
  if (pc.tone.y > 0.5) {
    a = t.a * pc.tone.z;
    if (a < 0.004) discard;
  } else if (t.a < pc.tone.w) {
    discard;
  }
  vec3 col = t.rgb * (vCol * light * 2.0 + Flashlight(vWorld));
  // $selfillum: lerp(lit, $selfillumtint * albedo, the mask)
  if (pc.detail.w > 0.5) col = mix(col, pc.extra.rgb * t.rgb, texture(uSelfIllum, vUV).r);
  if (pc.flags.w > 0.5) {
    vec3 N = normalize(vTanS * n.x + vTanT * n.y + vNrm * n.z);
    vec3 E = pc.eye.xyz - vWorld;
    vec3 R = 2.0 * N * dot(N, E) - E;  // CalcReflectionVectorUnnormalized
    vec3 spec = texture(uEnv, OctUV(R)).rgb;
    bool bumpMask = pc.eye.w >= 5.0;
    float saturation = pc.eye.w - (bumpMask ? 10.0 : 0.0);
    spec *= bumpMask ? vec3(nA) : texture(uMask, vUV).rgb;
    spec *= pc.envTint.rgb;
    // $envmapcontrast and $envmapsaturation (the shader's non-fancy-blend path)
    spec = mix(spec, spec * spec, pc.envTint.w);
    spec = mix(vec3(dot(spec, vec3(0.299, 0.587, 0.114))), spec, saturation);
    col += spec;
  }
  // Source $phong: a GGX lobe with the roughness from $phongexponent; the
  // flashlight is the direct light. $basemapalphaphongmask scales it by base alpha.
  if (pc.water1.z > 0.5) {
    vec3 N = normalize(vTanS * n.x + vTanT * n.y + vNrm * n.z);
    vec3 V = normalize(pc.eye.xyz - vWorld);
    vec3 L = normalize(pc.flashPos.xyz - vWorld);
    vec3 H = normalize(L + V);
    float NoL = clamp(dot(N, L), 0.0, 1.0);
    float NoV = clamp(dot(N, V), 1e-3, 1.0);
    float NoH = clamp(dot(N, H), 0.0, 1.0);
    float rough = clamp(sqrt(2.0 / (max(pc.water1.z, 1.0) + 2.0)), 0.03, 1.0);
    float boost = abs(pc.water1.w);
    float mask = pc.water1.w < 0.0 ? t.a : 1.0;
    vec3 lightCol = Flashlight(vWorld);
    vec3 f0 = pc.envTint.rgb * (0.04 + 0.96 * Schlick5(NoV)) * boost * mask;
    col += f0 * (D_GGX(NoH, rough) * V_GGX(NoL, NoV, rough) * lightCol * 4.0);
  }
  // the world's range fog (env_fog_controller; the shader's PS fog stage):
  // fogAmount = min(fogmaxdensity, saturate((d - fogstart) / (fogend - fogstart))),
  // lerp(col, fogColor, amount^2). The Water path fogs toward its own $fogcolor.
  if (pc.water2.w > 0.5) {
    float d = length(pc.eye.xyz - vWorld);
    float amt = min(pc.fog.z, clamp((d - pc.fog.x) / (pc.fog.y - pc.fog.x), 0.0, 1.0));
    col = mix(col, pc.water2.rgb, amt * amt);
  }
  outColor = vec4(col * pc.tone.x, a);
}
