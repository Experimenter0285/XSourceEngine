#! /usr/bin/env python3
# encoding: utf-8
# XSource: the waf build (waf 2.1.9, BSD-3-Clause, the `waf` file next to this
# one). The CMake build stays as the second way to build the same tree.
#
#   ./waf configure [options]     choose what to build (see ./waf --help)
#   ./waf build                   build into build/ (or the --out folder)
#   ./waf test                    run the unit tests after a build
#   ./waf install --destdir=DIR   copy the programs out
#
# The configure options:
#   --arch=32|64          the engine's word size (default: the host's)
#   --renderer=all|opengl|vulkan|gl2|gles2|gles3
#                         the renderers compiled in (default: all the host has)
#   --legacy              the legacy profile for old PCs (Linux, Windows and
#                         Android): OpenGL 2.0, no HDR or bloom, no heavy
#                         shaders, simple water, light physics
#   --android-legacy      Android 4.1+ (API 16) with ARM and x86, GLES 2.0 and
#                         the legacy profile; --android-abi picks the ABI
#
# Written for XSource; build-layout ideas only (no third-party code copied)
# and nillerusr's source-engine, no code taken from either.
# SPDX-License-Identifier: MIT OR Apache-2.0. 2026.

import os
import shutil
# launcher UI removed; no file-copy helper is needed
import subprocess
import sys

from waflib import Context, Logs, Task, TaskGen, Utils
from waflib.Build import BuildContext

top = '.'
out = 'build-waf'

APPNAME = 'xsource'
VERSION = '24'

RENDERERS = ['all', 'opengl', 'vulkan', 'gl2', 'gles2', 'gles3']
ANDROID_ABIS = {
	# abi: (clang target, NDK arch folder, toolchain prefix)
	'armeabi-v7a': ('armv7a-none-linux-androideabi', 'arch-arm', 'arm-linux-androideabi'),
	'x86':         ('i686-none-linux-android', 'arch-x86', 'i686-linux-android'),
}
ANDROID_API = 16  # Android 4.1

# the engine library, one folder per subsystem (src/<subsystem>/)
ENGINE_SOURCES = [
	'src/filesystem/fs.cpp', 'src/filesystem/source_fs.cpp',
	'src/formats/bsp_vh.cpp', 'src/formats/entities.cpp', 'src/formats/keyvalues.cpp',
	'src/formats/pixels.cpp', 'src/formats/studio_model.cpp', 'src/formats/vmt.cpp',
	'src/formats/vpk.cpp', 'src/formats/vtf.cpp', 'src/formats/vtf_decode.cpp', 'src/formats/zip.cpp',
	'src/formats/compression.cpp',
	'src/formats/game_icon.cpp',
	'src/world/displacement.cpp', 'src/world/lightmap.cpp', 'src/world/source_materials.cpp',
	'src/world/static_props.cpp', 'src/world/xworld.cpp', 'src/world/world_vis.cpp',
	'src/physics/collision.cpp', 'src/physics/prop_collision.cpp', 'src/physics/trace_hull.cpp',
	# game: entity I/O (outputs, the event queue, the logic entities)
	'src/game/entity_io.cpp', 'src/game/brush_entities.cpp', 'src/game/area_portals.cpp',
	# render: Source's integer-HDR exposure control (histogram, adaptation, bloom amount)
	'src/render/hdr_tonemap.cpp',
	'src/rhi/rhi.cpp',
	# platform: the window (SDL), the system analyzer, SDL UI glue, the worker
	# pool and the Rust memory bridge
	'src/platform/sysinfo.cpp', 'src/platform/threads.cpp', 'src/platform/memory_stats.cpp',
	'src/ui/hud_animation.cpp', 'src/ui/platform_ui.cpp',
]
VK_SHADERS = ['lit.vert', 'lit.frag', 'shadow.frag', 'plain.vert', 'plain.frag',
              '2d.vert', '2d.frag', 'world.vert', 'world.frag',
              'post.vert', 'post_downsample.frag', 'post_blur.frag', 'post_add.frag', 'taa.frag']

# unit tests: name -> (source, extra include folders, needs the engine library)
TESTS = [
	('entity_io_tests', 'test/entity_io_test.cpp', [], True),
	('area_portals_tests', 'test/area_portals_test.cpp', [], True),
	('hdr_tonemap_tests', 'test/hdr_tonemap_test.cpp', [], True),
	('brush_movers_tests', 'test/brush_movers_test.cpp', [], True),
	('vtf_tests', 'test/vtf_test.cpp', [], True),
	('vpk_tests', 'test/vpk_test.cpp', [], True),
	('vmt_tests', 'test/vmt_test.cpp', [], True),
	('source_material_tests', 'test/source_material_test.cpp', [], True),
	('zip_tests', 'test/zip_test.cpp', [], True),
	('compression_tests', 'test/compression_test.cpp', [], True),
	('source_fs_tests', 'test/source_fs_test.cpp', [], True),
	('lightmap_tests', 'test/lightmap_test.cpp', [], True),
	('collision_tests', 'test/collision_test.cpp', [], True),
	('cvars_tests', 'test/cvars_test.cpp', ['apps/xs_demo'], False),
	('settings_tests', 'test/settings_test.cpp', ['apps/xs_demo'], False),
	('binds_tests', 'test/binds_test.cpp', ['apps/xs_demo'], False),
	('wall_contact_tests', 'test/wall_contact_test.cpp', [], True),
	('static_props_tests', 'test/static_props_test.cpp', [], True),
	('displacement_tests', 'test/displacement_test.cpp', [], True),
	('brush_entities_tests', 'test/brush_entities_test.cpp', [], True),
	('hud_animation_tests', 'test/hud_animation_test.cpp', [], True),
	('mips_tests', 'test/mips_test.cpp', [], True),
	('console_history_tests', 'test/console_history_test.cpp', [], True),
	('movement_tests', 'test/movement_test.cpp', ['apps/xs_demo'], True),
	('duck_tests', 'test/duck_test.cpp', ['apps/xs_demo'], True),
	('platform_ui_tests', 'test/platform_ui_test.cpp', [], True),
	('sysinfo_tests', 'test/sysinfo_test.cpp', [], True),
	('threads_tests', 'test/threads_test.cpp', [], True),
	('game_icon_tests', 'test/game_icon_test.cpp', [], True),
	('game_menu_tests', ['test/game_menu_test.cpp', 'apps/xs_demo/game_menu.cpp'], ['apps/xs_demo'], True),
	('weapon_tests', 'test/weapon_test.cpp', ['apps/xs_demo'], True),
	('npc_weapon_tests', 'test/npc_weapon_test.cpp', ['apps/xs_demo'], True),
	('savegame_tests', 'test/savegame_test.cpp', ['apps/xs_demo'], True),
	('nav_mesh_tests', 'test/nav_mesh_test.cpp', ['apps/xs_demo'], True),
	('subtitle_tests', 'test/subtitles_test.cpp', ['apps/xs_demo'], True),
	('scene_tests', 'test/scene_test.cpp', ['apps/xs_demo'], True),
	('facial_tests', 'test/facial_test.cpp', ['apps/xs_demo'], True),
	('studio_flex_tests', 'test/studio_flex_test.cpp', ['apps/xs_demo'], True),
	('compiled_caption_tests', 'test/compiled_caption_test.cpp', ['apps/xs_demo'], True),
	('source_sav_tests', 'test/source_sav_test.cpp', ['apps/xs_demo'], True),
	('entity_datamap_tests', 'test/entity_datamap_test.cpp', ['apps/xs_demo'], True),
]


# ---------------------------------------------------------------- options --

def options(opt):
	opt.load('compiler_c compiler_cxx')
	grp = opt.add_option_group('XSource options')
	grp.add_option('--arch', dest='XS_ARCH', default='', choices=['', '32', '64'],
		help='word size of the engine: 32 or 64 [default: the host\'s]')
	grp.add_option('--renderer', dest='XS_RENDERER', default='all', choices=RENDERERS,
		help='renderers compiled in: %s [default: all]' % ', '.join(RENDERERS))
	grp.add_option('--legacy', dest='XS_LEGACY', action='store_true', default=False,
		help='legacy profile for old PCs (Linux/Windows): GL 2.0, no HDR/bloom, simple water, light physics')
	grp.add_option('--android-legacy', dest='XS_ANDROID', action='store_true', default=False,
		help='Android 4.1+ (API %d), GLES 2.0, legacy profile (needs the NDK)' % ANDROID_API)
	grp.add_option('--android-abi', dest='XS_ANDROID_ABI', default='armeabi-v7a', choices=sorted(ANDROID_ABIS),
		help='Android ABI: armeabi-v7a or x86 [default: armeabi-v7a]')
	grp.add_option('--android-ndk', dest='XS_NDK', default='',
		help='Android NDK folder [default: $ANDROID_NDK, $ANDROID_NDK_HOME, /opt/android-ndk]')
	grp.add_option('--build-type', dest='XS_BUILD_TYPE', default='release', choices=['release', 'debug'],
		help='release or debug [default: release]')
	grp.add_option('--no-tests', dest='XS_TESTS', action='store_false', default=True,
		help='do not build the unit tests')
	grp.add_option('--no-tools', dest='XS_TOOLS', action='store_false', default=True,
		help='do not build the content tools (mktestmap, vtfdump)')
	grp.add_option('--windows', dest='XS_WINDOWS', action='store_true', default=False,
		help='force the Windows build path (normally auto-detected by the host OS)')


# -------------------------------------------------------------- configure --

def _host_bits():
	import struct
	return 8 * struct.calcsize('P')


def _is_windows():
	"""True on native Windows and in the MSYS2/Cygwin shells used for MinGW."""
	return os.name == 'nt' or sys.platform.startswith(('win', 'msys', 'cygwin'))


def _find_ndk(conf):
	for cand in (conf.options.XS_NDK, os.environ.get('ANDROID_NDK'), os.environ.get('ANDROID_NDK_HOME'),
	             os.environ.get('ANDROID_NDK_ROOT'), '/opt/android-ndk'):
		if cand and os.path.isfile(os.path.join(cand, 'source.properties')):
			return os.path.abspath(cand)
	conf.fatal('Android NDK not found: pass --android-ndk=DIR or set ANDROID_NDK')


def _ndk_revision(ndk):
	for line in open(os.path.join(ndk, 'source.properties')):
		if line.startswith('Pkg.Revision'):
			return line.split('=', 1)[1].strip()
	return '0'


def _configure_android(conf):
	"""points the C/C++ compilers at the NDK's clang for the chosen ABI"""
	ndk = _find_ndk(conf)
	abi = conf.options.XS_ANDROID_ABI
	target, arch_dir, prefix = ANDROID_ABIS[abi]
	rev = _ndk_revision(ndk)
	major = int(rev.split('.')[0])
	host = 'linux-x86_64'
	llvm = os.path.join(ndk, 'toolchains', 'llvm', 'prebuilt', host)
	conf.msg('Android NDK', '%s (r%s)' % (ndk, rev))
	conf.msg('Android ABI / API', '%s / %d (Android 4.1)' % (abi, ANDROID_API))
	conf.env.XS_NDK_MAJOR = major
	if major >= 19:
		# the unified toolchain: <triple><api>-clang wrappers
		triple = {'armeabi-v7a': 'armv7a-linux-androideabi', 'x86': 'i686-linux-android'}[abi]
		conf.env.CC = [os.path.join(llvm, 'bin', '%s%d-clang' % (triple, ANDROID_API))]
		conf.env.CXX = [os.path.join(llvm, 'bin', '%s%d-clang++' % (triple, ANDROID_API))]
		conf.env.AR = [os.path.join(llvm, 'bin', 'llvm-ar')]
		sysflags = []
		stlflags, stllink = [], ['-static-libstdc++']
	else:
		# r16..r18: clang + the unified headers in sysroot/, the libraries in
		# platforms/android-N, libc++ from sources/cxx-stl
		gcc = os.path.join(ndk, 'toolchains', ('arm-linux-androideabi' if abi == 'armeabi-v7a' else 'x86') + '-4.9',
		                   'prebuilt', host)
		conf.env.CC = [os.path.join(llvm, 'bin', 'clang')]
		conf.env.CXX = [os.path.join(llvm, 'bin', 'clang++')]
		conf.env.AR = [os.path.join(gcc, 'bin', prefix + '-ar')]
		stl = os.path.join(ndk, 'sources', 'cxx-stl', 'llvm-libc++')
		sysflags = ['--target=' + target, '-gcc-toolchain', gcc,
		            '--sysroot=' + os.path.join(ndk, 'sysroot'),
		            '-isystem', os.path.join(ndk, 'sysroot', 'usr', 'include', prefix),
		            '-D__ANDROID_API__=%d' % ANDROID_API]
		stlflags = ['-isystem', os.path.join(stl, 'include'),
		            '-isystem', os.path.join(ndk, 'sources', 'android', 'support', 'include')]
		stllink = ['--target=' + target, '-gcc-toolchain', gcc,
		           '--sysroot=' + os.path.join(ndk, 'platforms', 'android-%d' % ANDROID_API, arch_dir),
		           '-L' + os.path.join(stl, 'libs', abi), '-lc++_static', '-lc++abi', '-landroid_support']
		if abi == 'armeabi-v7a':
			stllink += ['-lunwind']
	archflags = ['-march=armv7-a', '-mfloat-abi=softfp', '-mfpu=neon', '-mthumb'] if abi == 'armeabi-v7a' \
		else ['-march=i686', '-mssse3', '-mfpmath=sse']
	conf.env.append_value('CFLAGS', sysflags + archflags + ['-fPIC'])
	conf.env.append_value('CXXFLAGS', sysflags + stlflags + archflags + ['-fPIC'])
	conf.env.append_value('LINKFLAGS', stllink + archflags + ['-Wl,--no-undefined'])
	conf.env.DEST_OS = 'android'
	conf.env.XS_ANDROID_ABI = abi


def configure(conf):
	o = conf.options
	windows = o.XS_WINDOWS or _is_windows()
	android = o.XS_ANDROID
	legacy = o.XS_LEGACY or android
	renderer = o.XS_RENDERER
	if windows and android:
		conf.fatal('--android-legacy and Windows are mutually exclusive')
	conf.env.XS_WINDOWS = windows
	conf.msg('Host platform', 'Windows' if windows else ('Android' if android else 'POSIX'))
	if android and renderer == 'all':
		renderer = 'gles2'
	if legacy and renderer == 'all':
		renderer = 'gl2'

	if android:
		_configure_android(conf)
		conf.options.check_c_compiler = 'clang'
		conf.options.check_cxx_compiler = 'clang++'
	if windows and not _is_windows():
		# Cross-building from Linux with the MinGW-w64 wrappers. Native Windows
		# builds use the compiler already in PATH.
		conf.env.CC = ['x86_64-w64-mingw32-gcc']
		conf.env.CXX = ['x86_64-w64-mingw32-g++']
		conf.env.AR = ['x86_64-w64-mingw32-ar']
		conf.env.RC = ['x86_64-w64-mingw32-windres']
		conf.env.DEST_OS = 'win32'
	conf.load('compiler_c compiler_cxx')

	# the word size: -m32/-m64 on an x86 host (the 32-bit libraries come from
	# the lib32-* packages, their .pc files from /usr/lib32/pkgconfig)
	bits = int(o.XS_ARCH) if o.XS_ARCH else (32 if android else _host_bits())
	if android and bits != 32:
		conf.fatal('--android-legacy targets the 32-bit ABIs (armeabi-v7a, x86): use --arch=32')
	if not android and bits != _host_bits():
		flag = '-m%d' % bits
		conf.env.append_value('CFLAGS', [flag])
		conf.env.append_value('CXXFLAGS', [flag])
		conf.env.append_value('LINKFLAGS', [flag])
		if bits == 32:
			conf.env.append_value('CFLAGS', ['-msse2', '-mfpmath=sse'])
			conf.env.append_value('CXXFLAGS', ['-msse2', '-mfpmath=sse'])
			if os.path.isdir('/usr/lib32/pkgconfig'):
				conf.env.PKG_CONFIG_LIBDIR = '/usr/lib32/pkgconfig:/usr/share/pkgconfig'
				os.environ['PKG_CONFIG_LIBDIR'] = conf.env.PKG_CONFIG_LIBDIR
	conf.msg('Engine word size', '%d-bit' % bits)
	conf.env.XS_BITS = bits

	# the language: C++20 for the engine, C17 for box3d
	if not conf.check_cxx(cxxflags=['-std=c++20'], fragment='#include <span>\nint main(){int a[2]={};std::span<int> s(a);return (int)s.size()-2;}',
	                      msg='Checking for C++20 (<span>)', mandatory=False):
		if android:
			conf.fatal('this NDK\'s clang (r%s) has no C++20 library support; XSource needs NDK r23c '
			           '(the last one that still targets Android 4.1 / API 16): unpack it and pass '
			           '--android-ndk=DIR' % _ndk_revision(_find_ndk(conf)))
		conf.fatal('the C++ compiler has no C++20 support')
	conf.env.append_value('CXXFLAGS', ['-std=c++20'])
	conf.env.append_value('CFLAGS', ['-std=c17'])
	if o.XS_BUILD_TYPE == 'debug':
		conf.env.append_value('CFLAGS', ['-O0', '-g'])
		conf.env.append_value('CXXFLAGS', ['-O0', '-g'])
	else:
		conf.env.append_value('CFLAGS', ['-O2', '-DNDEBUG'])
		conf.env.append_value('CXXFLAGS', ['-O2', '-DNDEBUG'])
	if not windows:
		conf.env.append_value('LINKFLAGS', ['-pthread'])
		conf.env.append_value('CXXFLAGS', ['-pthread'])
		conf.env.append_value('CFLAGS', ['-pthread'])

	# the build number (console: "XSource Engine 24 (build NNNN)")
	build_number = int(open(conf.path.find_node('BUILD_NUMBER').abspath()).read().strip())
	conf.msg('Build number', '%04d' % build_number)

	defines = ['XS_BUILD_NUMBER=%d' % build_number]
	if windows:
		defines += ['_WIN32_WINNT=0x0601', 'WINVER=0x0601', 'NOMINMAX', 'WIN32_LEAN_AND_MEAN']
	conf.env.XS_LEGACY = legacy
	if legacy:
		defines.append('XS_LEGACY=1')
	conf.msg('Profile', 'legacy (GL 2.0 / GLES 2.0, no HDR/bloom, simple water)' if legacy else 'full')

	# The game is colocated with xs_demo in Source-style layout.
	conf.msg('Game', 'Half-Life 2 (content beside xs_demo)')

	# libraries: SDL2 (window, input), OpenAL Soft + libmpg123 (sound),
	# FreeType (text); Vulkan + glslc for the Vulkan renderer
	pc = lambda pkg, store, mandatory=False: conf.check_cfg(package=pkg, args=['--cflags', '--libs'],
	                                                        uselib_store=store, mandatory=mandatory)
	if android:
		# Android: SDL2 2.0.x built from source with the NDK (third_party/SDL2-android)
		sdl = os.path.join(conf.path.abspath(), 'third_party', 'SDL2-android')
		conf.env.HAVE_SDL2 = os.path.isfile(os.path.join(sdl, 'include', 'SDL.h'))
		conf.msg('SDL2 for Android (third_party/SDL2-android)', 'yes' if conf.env.HAVE_SDL2 else
		         'no: the engine library is built, the game needs SDL2 2.0.x sources', color='GREEN' if conf.env.HAVE_SDL2 else 'YELLOW')
		conf.env.HAVE_OPENAL = conf.env.HAVE_FREETYPE = False
	else:
		conf.env.HAVE_SDL2 = bool(pc('sdl2', 'SDL2'))
		conf.env.HAVE_OPENAL = bool(pc('openal', 'OPENAL'))
		conf.env.HAVE_MPG123 = conf.env.HAVE_OPENAL and bool(pc('libmpg123', 'MPG123'))
		conf.env.HAVE_FREETYPE = bool(pc('freetype2', 'FREETYPE'))
		if windows and conf.env.HAVE_SDL2:
			# We own `int main`; do not link SDL2main (it expects the renamed
			# SDL_main and on MinGW that also needs the SDL_main declarations).
			conf.env.append_value('DEFINES', ['SDL_MAIN_HANDLED'])
			for attr in ('SDL2_LIBRARIES', 'SDL2_STLIB', 'SDL2_LINKFLAGS'):
				libs = [x for x in getattr(conf.env, attr, [])
				        if x.lower() not in ('sdl2main', 'mingw32')]
				setattr(conf.env, attr, libs)
		if bits == 32 and not conf.env.HAVE_SDL2:
			Logs.warn('32-bit: no lib32 SDL2 -> only the engine library and the tests are built '
			          '(pacman: lib32-sdl2-compat lib32-openal lib32-libmpg123 lib32-freetype2 lib32-vulkan-icd-loader)')

	# renderers
	want_gl = renderer in ('all', 'opengl', 'gl2')
	want_vk = renderer in ('all', 'vulkan')
	if renderer in ('gles2', 'gles3'):
		Logs.warn('the %s backend is not written yet (planned with the Android port): '
		          'the build has no renderer, only the engine library is built' % renderer.upper())
	if legacy and want_vk:
		conf.fatal('--legacy has no Vulkan: use --renderer=gl2 (or opengl)')
	have_vk = False
	if want_vk and conf.env.HAVE_SDL2:
		# volk loads vulkan-1.dll / libvulkan.so.1 at run time, so the build needs
		# the headers (vendored) and glslc, not the loader at link time. A machine
		# without Vulkan then starts on OpenGL instead of dying in the loader.
		conf.find_program('glslc', var='GLSLC', mandatory=False)
		have_vk = bool(conf.env.GLSLC)
		if not have_vk:
			msg = 'the Vulkan renderer needs glslc for the SPIR-V shaders (pacman: shaderc)'
			if renderer == 'vulkan':
				conf.fatal(msg)
			Logs.warn(msg + ': built without it')
	if have_vk and not windows and not sys.platform.startswith('darwin'):
		# volk uses dlopen; glibc before 2.34 keeps it in libdl
		conf.env.append_value('LINKFLAGS', ['-ldl'])
	have_gl = want_gl and conf.env.HAVE_SDL2
	if have_gl and not android:
		# OpenGL on Windows is opengl32.dll; the Unix builds use libGL.
		have_gl = bool(conf.check_cc(lib=('opengl32' if windows else 'GL'), uselib_store='GL',
		                            mandatory=False))
	conf.env.HAVE_GL = have_gl
	conf.env.HAVE_VK = have_vk
	defines += ['XS_HAS_GL=%d' % int(have_gl), 'XS_HAS_VULKAN=%d' % int(have_vk)]
	conf.msg('Renderers', ', '.join([n for n, f in (('OpenGL' + (' 2.0' if legacy else ' 3.3+'), have_gl),
	                                                ('Vulkan', have_vk)) if f]) or 'none')
	conf.env.XS_RENDERER = renderer

	# box3d (physics), vendored
	conf.env.HAVE_BOX3D = os.path.isfile(os.path.join(conf.path.abspath(), 'third_party', 'box3d', 'include', 'box3d', 'box3d.h'))
	if conf.env.HAVE_BOX3D:
		defines.append('XS_HAVE_PHYSICS=1')

	# The engine is launched directly through xs_demo; game content is colocated
	# with the built executable (Source-style), so no WebKit/GTK launcher target exists.

	conf.env.append_value('DEFINES', defines)
	if not windows:
		conf.env.append_value('CXXFLAGS', ['-Wall', '-Wextra'])
	conf.env.XS_TESTS = o.XS_TESTS and not android
	conf.env.XS_TOOLS = o.XS_TOOLS and not android
	conf.env.XS_ANDROID = android


# ------------------------------------------------------------------ build --

class embed_spv(Task.Task):
	"""a SPIR-V file as a C array (the same form as cmake/embed_spv.cmake)"""
	color = 'BLUE'

	def run(self):
		data = self.inputs[0].read('rb')
		sym = self.generator.sym
		arr = ','.join('0x%02x' % b for b in data)
		self.outputs[0].write('static const unsigned char %s[] = {%s};\nstatic const unsigned long %s_size = %dul;\n'
		                      % (sym, arr, sym, len(data)))


def _vk_shaders(bld):
	"""glslc -> SPIR-V -> C arrays, and the vk_shaders.hpp that includes them"""
	gen = bld.path.get_bld().make_node('generated')
	incs = []
	for name in VK_SHADERS:
		src = bld.path.find_node('src/rhi/shaders/' + name)
		spv = gen.make_node(name + '.spv')
		inc = gen.make_node(name + '.inc')
		bld(rule='${GLSLC} --target-env=vulkan1.1 -O -o ${TGT} ${SRC}', source=src, target=spv)
		bld(source=spv, target=inc, rule=embed_spv.run, sym='xs_' + name.replace('.', '_'))
		incs.append(inc)
	hdr = gen.make_node('vk_shaders.hpp')
	text = '// generated: the SPIR-V of the Vulkan shaders\n#pragma once\n' + \
		''.join('#include "%s.inc"\n' % n for n in VK_SHADERS)
	bld(rule=lambda t: t.outputs[0].write(text), target=hdr, source=incs)
	return gen




def build(bld):
	env = bld.env
	inc = ['include']

	# Rust memory component (rust/xs_memory): build the cdylib and place it next
	# to the executables. It is optional: without cargo the C++ bridge is a no-op.
	cargo = shutil.which('cargo')
	if cargo:
		libname = 'xs_memory.dll' if env.XS_WINDOWS else 'libxs_memory.so'
		target = 'x86_64-pc-windows-gnu' if (env.XS_WINDOWS and not _is_windows()) else ''
		manifest = os.path.join('rust', 'xs_memory', 'Cargo.toml')
		outdir = os.path.join('rust', 'xs_memory', 'target', target, 'release') if target else \
			os.path.join('rust', 'xs_memory', 'target', 'release')
		args = [cargo, 'build', '--release']
		if target:
			args += ['--target', target]
		args += ['--manifest-path', manifest]
		try:
			subprocess.check_call(args)
			shutil.copy2(os.path.join(outdir, libname), os.path.join(bld.bldnode.abspath(), libname))
		except (OSError, subprocess.CalledProcessError) as e:
			Logs.warn('xs_memory Rust component not built: %s' % e)

	# ---- third-party libraries (vendored, see THIRD_PARTY.md)
	bld.stlib(target='xs_mdlpp', features='cxx', source=[
			'third_party/sourcepp/src/mdlpp/mdlpp.cpp', 'third_party/sourcepp/src/mdlpp/structs/MDL.cpp',
			'third_party/sourcepp/src/mdlpp/structs/VTX.cpp', 'third_party/sourcepp/src/mdlpp/structs/VVD.cpp',
			'third_party/sourcepp/src/sourcepp/parser/Binary.cpp'],
		includes=['third_party/sourcepp/include', 'third_party/bufferstream/include', 'third_party/half/include'],
		export_includes=['third_party/sourcepp/include', 'third_party/bufferstream/include', 'third_party/half/include'],
		cxxflags=['-w'])
	bld.stlib(target='xs_phyparser', features='cxx', source=[
			'third_party/source-parsers/packages/phyparser/phy.cpp',
			'third_party/source-parsers/packages/phyparser/helpers/surface-parser.cpp',
			'third_party/source-parsers/packages/phyparser/helpers/text-section-parser.cpp',
			'third_party/source-parsers/packages/source-parsers-shared/internal/offset-data-view.cpp'],
		includes=['third_party/source-parsers/packages'], export_includes=['third_party/source-parsers/packages'],
		cxxflags=['-w'])
	# compression: the public-domain LZMA SDK decoder (BSP compressed lumps,
	# ZIP LZMA) and miniz's tinfl (ZIP DEFLATE)
	bld.stlib(target='xs_lzma', features='c', source=['third_party/lzma/LzmaDec.c'],
		includes=['third_party/lzma'], export_includes=['third_party/lzma'], cflags=['-w'])
	bld.stlib(target='xs_miniz', features='c', source=['third_party/miniz/miniz.c'],
		includes=['third_party/miniz'], export_includes=['third_party/miniz'], cflags=['-w'])
	engine_use = ['xs_mdlpp', 'xs_phyparser', 'xs_lzma', 'xs_miniz']
	if env.HAVE_VK:
		# volk (MIT) is the run-time Vulkan loader used instead of the import
		# library, so a full build also starts on OpenGL-only machines.
		volk_libs = ['dl'] if (not env.XS_WINDOWS and
			(env.XS_ANDROID or sys.platform.startswith('linux'))) else []
		bld.stlib(target='volk', features='c', source=['third_party/volk/volk.c'],
			includes=['third_party/volk', 'third_party/vulkan/include'],
			export_includes=['third_party/volk'], export_lib=volk_libs, cflags=['-w'])
		engine_use.append('volk')
	if env.HAVE_BOX3D:
		box_defs = []
		if env.XS_ANDROID and env.XS_ANDROID_ABI == 'armeabi-v7a':
			box_defs.append('BOX3D_DISABLE_SIMD')  # box3d's NEON path is AArch64
		bld.stlib(target='box3d', features='c', source=bld.path.ant_glob('third_party/box3d/src/*.c'),
			includes=['third_party/box3d/include', 'third_party/box3d/src'],
			export_includes=['third_party/box3d/include'], defines=box_defs,
			cflags=['-ffp-contract=off', '-w'], export_lib=['m'])
		engine_use.append('box3d')

	# ---- the engine library
	src = list(ENGINE_SOURCES)
	priv_use, priv_inc = [], []
	if env.HAVE_GL:
		src.append('src/rhi/rhi_gl.cpp')
	if env.HAVE_VK:
		gen = _vk_shaders(bld)
		src.append('src/rhi/rhi_vulkan.cpp')
		priv_inc += [gen, 'third_party/volk', 'third_party/vulkan/include']
	if env.HAVE_OPENAL:
		src.append('src/audio/audio.cpp')
		priv_use.append('OPENAL')
		if env.HAVE_MPG123:
			priv_use.append('MPG123')
	if env.HAVE_SDL2:
		src.append('src/platform/platform_sdl.cpp')
		priv_use.append('SDL2')
	if env.HAVE_BOX3D:
		src += ['src/physics/xs_physics.cpp', 'src/physics/phys_surfaces.cpp']
	engine_defs = []
	if env.HAVE_OPENAL:
		engine_defs.append('XS_HAVE_OPENAL=1')
	if env.HAVE_MPG123:
		engine_defs.append('XS_HAVE_MPG123=1')
	bld.stlib(target='xsource', features='cxx', source=src, includes=inc + priv_inc, export_includes=inc,
		use=engine_use + priv_use, defines=engine_defs,
		export_defines=['XS_HAVE_OPENAL=1'] if env.HAVE_OPENAL else [])

	app_use = ['xsource'] + engine_use + priv_use

	# xs_demo is the sole game entry point; the game directory is next to it.
	if env.HAVE_SDL2 and env.HAVE_FREETYPE and (env.HAVE_GL or env.HAVE_VK):
		gl = [('opengl32' if env.XS_WINDOWS else 'GL')] if env.HAVE_GL else []
		bld.program(target='xs_demo', source=['apps/xs_demo/main.cpp', 'apps/xs_demo/game_menu.cpp'],
			use=app_use + ['FREETYPE'] + gl, includes=inc + ['apps/xs_demo'])
		bld.program(target='xs_rendertest', source='apps/xs_rendertest/main.cpp', use=app_use + gl, includes=inc)
	if env.XS_TOOLS:
		bld.program(target='mktestmap', source='tools/mktestmap/main.cpp', use=app_use, includes=inc)
		bld.program(target='vtfdump', source='tools/vtfdump/main.cpp', use=app_use, includes=inc)
		bld.program(target='studio_dump', source='tools/studio_dump/main.cpp', use=app_use, includes=inc)

	# ---- unit tests (./waf test runs them)
	if env.XS_TESTS:
		tests = list(TESTS)
		if env.HAVE_OPENAL:
			tests.append(('audio_tests', 'test/audio_test.cpp', [], True))
		if env.HAVE_BOX3D:
			tests.append(('physics_tests', 'test/physics_test.cpp', [], True))
			tests.append(('xs_physics_behaviour', 'test/xs_physics_test.cpp', [], True))
		if env.HAVE_FREETYPE:
			tests.append(('console_window_tests', 'test/console_window_test.cpp', ['apps/xs_demo'], False))
		for name, source, extra, engine in tests:
			use = (app_use if engine else []) + (['FREETYPE'] if name == 'console_window_tests' else [])
			bld.program(target='test/' + name, source=source, includes=inc + extra, use=use, install_path=None)

	# Windows: copy the SDL2 DLL and the MinGW runtime beside xs_demo.exe, so
	# `./waf build` on Windows produces a runnable folder without a manual step.
	if env.XS_WINDOWS:
		dst = bld.bldnode.abspath()
		dirs = []
		for attr in ('SDL2_LIBRARY_DIRS', 'SDL2_LIBPATH'):
			v = getattr(env, attr, [])
			dirs += ([v] if isinstance(v, str) else list(v))
		for p in os.environ.get('PKG_CONFIG_PATH', '').split(os.pathsep):
			if p:
				dirs += [os.path.join(os.path.dirname(p), 'bin'), os.path.join(p, '..', 'bin')]
		if os.environ.get('XS_WIN_PREFIX'):
			dirs.append(os.path.join(os.environ['XS_WIN_PREFIX'], 'bin'))
		cxx = env.CXX[0] if isinstance(env.CXX, list) else env.CXX
		cxx = shutil.which(cxx) or cxx
		cxx = os.path.realpath(cxx)
		dirs += [os.path.dirname(cxx), '/usr/x86_64-w64-mingw32/bin']
		for dll in ('SDL2.dll', 'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll'):
			for d in dirs:
				cand = os.path.join(d, dll)
				if os.path.isfile(cand):
					try:
						shutil.copy2(cand, os.path.join(dst, dll))
					except OSError as e:
						Logs.warn('cannot copy %s: %s' % (dll, e))
					break


# ------------------------------------------------------------------- test --

class TestContext(BuildContext):
	"""./waf test: runs every unit test the build made (the build output folder's test/)"""
	cmd = 'test'
	fun = 'run_tests'


def run_tests(ctx):
	tdir = ctx.path.get_bld().find_node('test')
	if not tdir:
		ctx.fatal('no tests built: run ./waf build first (and configure without --no-tests)')
	exes = sorted(n for n in tdir.listdir() if os.access(os.path.join(tdir.abspath(), n), os.X_OK)
	              and not n.endswith(('.o', '.moc.cpp')))
	failed = []
	for name in exes:
		path = os.path.join(tdir.abspath(), name)
		if os.path.isdir(path):
			continue
		r = subprocess.run([path], cwd=ctx.path.abspath(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
		ok = r.returncode == 0
		Logs.pprint('GREEN' if ok else 'RED', '%-28s %s' % (name, 'passed' if ok else 'FAILED'))
		if not ok:
			failed.append(name)
			Logs.info(r.stdout.decode(errors='replace')[-2000:])
	Logs.pprint('GREEN' if not failed else 'RED', '%d of %d tests passed' % (len(exes) - len(failed), len(exes)))
	if failed:
		ctx.fatal('failed: ' + ', '.join(failed))
