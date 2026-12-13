#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// The world's surfaces (WorldMeshLayout): the lit inputs plus the surface
// normal, the tangent basis, the bumped lightmaps' atlas step and the
// WorldVertexTransition blend.
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec3 aCol;
layout(location = 3) in vec2 aLM;
layout(location = 4) in vec3 aNrm;
layout(location = 5) in vec3 aTanS;
layout(location = 6) in vec3 aTanT;
layout(location = 7) in vec2 aExtra;  // x: bump lightmap step, y: blend alpha

layout(push_constant) uniform Push {
  mat4 viewProj;
  vec4 flashPos;
  vec4 flashDir;
  vec4 flashCone;
  vec4 tone;
  vec4 eye;
  vec4 envTint;
  vec4 flags;
  vec4 fog;  // the world's range fog (x start, y end, z maxdensity; kept in sync
             // with the fragment stage's push block)
} pc;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec3 vCol;
layout(location = 2) out vec2 vLM;
layout(location = 3) out vec3 vWorld;
layout(location = 4) out vec3 vNrm;
layout(location = 5) out vec3 vTanS;
layout(location = 6) out vec3 vTanT;
layout(location = 7) out vec2 vExtra;

void main() {
  vec4 p = pc.viewProj * vec4(aPos, 1.0);
  p.z = (p.z + p.w) * 0.5;
  gl_Position = p;
  vUV = aUV;
  vCol = aCol;
  vLM = aLM;
  vWorld = aPos;
  vNrm = aNrm;
  vTanS = aTanS;
  vTanT = aTanT;
  vExtra = aExtra;
}
