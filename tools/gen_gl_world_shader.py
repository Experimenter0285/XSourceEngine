#!/usr/bin/env python3
# Regenerates the GLSL 330 form of src/rhi/shaders/world.vert/.frag inside
# src/rhi/rhi_gl.cpp (kWorldVertex330 / kWorldFragment330): the push block becomes
# uniforms (pc.name -> uName), the set/binding and varying locations go, the
# Vulkan depth remap goes, and the flashlight shadow takes the GL form (no row
# flip, a texel-size uniform). Run it after editing the Vulkan shaders.
# SPDX-License-Identifier: MIT OR Apache-2.0
import re, sys, pathlib
root = pathlib.Path(__file__).resolve().parent.parent

def conv(src, stage):
    src = src.replace('#version 450', '#version 330 core')
    m = re.search(r'layout\(push_constant\) uniform Push \{(.*?)\} pc;', src, re.S)
    names, unis = [], ''
    for line in m.group(1).strip().split('\n'):
        line = line.split('//')[0].strip()
        if not line:
            continue
        t, n = line.rstrip(';').split()
        names.append(n)
        unis += 'uniform %s u%s;\n' % (t, n[0].upper() + n[1:])
    src = src[:m.start()] + unis + src[m.end():]
    for n in sorted(names, key=len, reverse=True):
        src = src.replace('pc.' + n, 'u' + n[0].upper() + n[1:])
    src = re.sub(r'layout\(set = 0, binding = \d+\) uniform', 'uniform', src)
    if stage == 'frag':
        src = re.sub(r'layout\(location = \d+\) in ', 'in ', src)
    else:
        src = re.sub(r'layout\(location = \d+\) out ', 'out ', src)
        src = src.replace('  p.z = (p.z + p.w) * 0.5;\n', '')
    return src

vs = conv((root / 'src/rhi/shaders/world.vert').read_text(), 'vert')
fs = conv((root / 'src/rhi/shaders/world.frag').read_text(), 'frag')
a = fs.index('float FlashShadow(')
b = fs.index('}\n', fs.index('return mix(lit / 9.0', a)) + 2
fs = fs[:a] + '''uniform vec2 uShadowTexel;
float FlashShadow(vec2 uv, float depth) {
  if (uFlashPos.w < 1.5) return 1.0;
  float lit = 0.0;
  for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++)
      lit += (depth - 0.0025 <= texture(uShadow, uv + vec2(float(x), float(y)) * uShadowTexel).r) ? 1.0 : 0.0;
  return mix(lit / 9.0, 1.0, uFlashCone.x);
}
''' + fs[b:]
p = root / 'src/rhi/rhi_gl.cpp'
s = p.read_text()
for name, body in (('kWorldVertex330', vs), ('kWorldFragment330', fs)):
    a = s.index('static const char* %s = R"GLSL(' % name)
    b = s.index(')GLSL";', a) + len(')GLSL";')
    s = s[:a] + 'static const char* %s = R"GLSL(' % name + body + ')GLSL";' + s[b:]
p.write_text(s)
print('regenerated', p)
