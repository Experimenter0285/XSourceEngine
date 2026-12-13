<div align="center">

<img src="assets/icon.png" width="128" alt="XSource icon">

# XSource

**A clean-room Source engine reimplementation for Half-Life 2 maps, written in C++20.**

![Status: experimental](https://img.shields.io/badge/status-very%20early-orange)
![License: MIT OR Apache-2.0](https://img.shields.io/badge/license-MIT%20OR%20Apache--2.0-blue)
![Platforms: Linux and Windows](https://img.shields.io/badge/platform-Linux%20%7C%20Windows-lightgrey)
![Renderers: OpenGL and Vulkan](https://img.shields.io/badge/renderer-OpenGL%20%7C%20Vulkan-green)

</div>

> [!WARNING]
> **XSource is a very raw, unfinished prototype.** It is not a drop-in Source
> replacement, it is not feature-complete, and it is not production-ready.
> Expect crashes, missing systems, rendering bugs, and breaking changes.
> You can test it, fork it, modify it, and use it for anything permitted by
> the license. It is published as-is, with no warranty or support guarantee.

XSource loads the map and asset formats used by **Half-Life 2** and renders them
with its own OpenGL/Vulkan renderer, entity system, physics integration, UI, and
game loop. It does **not** include Valve game content, game binaries, maps,
models, sounds, or VPKs. You must point it at your own legally owned game
installation.

## Supported game version

XSource targets the **Steam release of Half-Life 2 (App ID 220)**. The current
development target is the post-20th-Anniversary Steam content; the test
installation reports `PatchVersion=5377866` in `steam.inf`.

| Content | Status |
|---|---|
| Half-Life 2 (base game) | Primary tested target |
| Half-Life 2: Episode One / Episode Two / Lost Coast | Profiles are recognized, but less tested than the base game |
| Older retail/GCF and pre-Anniversary layouts | May load partially; not supported |
| Other Source games and third-party Source builds | Not supported |

No game files are included. Use a legally owned, locally installed copy of the
supported game.

## Screenshots

These screenshots were captured in XSource using the user's own Half-Life 2
installation. The game content shown remains © Valve Corporation and is **not**
included in this repository.

| Outdoor world rendering | NPC characters |
|---|---|
| <img src="assets/screenshots/coast.png" alt="Coast map rendered by XSource" width="100%"> | <img src="assets/screenshots/citizens.png" alt="Citizen NPCs rendered by XSource" width="100%"> |
| BSP world, lightmaps, props, sky, HUD, and fog. | Half-Life 2 citizen models loaded from the local game install. |

<p align="center">
  <img src="assets/screenshots/station.png" alt="Trainstation scene rendered by XSource" width="820">
  <br>
  <em>Trainstation scene: brush geometry, props, lighting, and NPCs.</em>
</p>

## What works

- **Map and archive formats:** Source BSP v19–v21, embedded PAKFILE, VPK,
  including the packed-store VPK v2 layout used by newer Source builds.
- **Compression:** LZMA-compressed BSP lumps and PAKFILE entries, DEFLATE, and
  stored ZIP entries.
- **Assets:** VTF textures, VMT materials, MDL/VVD/VTX studio models, PHY
  collision data, WAV/MP3 audio, and Source navigation meshes.
- **Rendering:** OpenGL 3.3+ and Vulkan 1.1+ backends, HDR/bloom, skyboxes,
  lightmaps, fog, water, decals, dynamic props, render-target cameras, and a
  legacy OpenGL 2.x path.
- **Gameplay systems:** player movement, collision, entity I/O, logic entities,
  triggers, doors, buttons, physics props, ragdolls, weapons, item pickups,
  NPC agents, dialogue captions, and GameUI screens built from the game's own
  resource files.
- **Physics:** Box3D-based rigid bodies, convex collision, constraints, carried
  props, and ragdoll simulation.
- **Build:** CMake and waf, Linux and Windows, optional Rust memory accounting
  component.

## Status

XSource is intentionally published while it is still rough. Current limitations
include:

- incomplete NPC combat AI and schedules;
- partial particle, rope, beam, and screen-effect coverage;
- binary VCD scene playback is not complete;
- vehicles and many Source gameplay entities are missing;
- save/load and mod compatibility are limited;
- performance and stability vary significantly by map;
- visual fidelity is not yet at Source's level.

Use it as an experiment, a reference implementation, or a base for your own
clean-room work — not as a finished game engine.

## Building

### Requirements

- A C++20 compiler
- CMake 3.20+ or Python + waf
- SDL2 and FreeType
- OpenGL 3.3 drivers; Vulkan 1.1+ and `glslc` are optional
- OpenAL Soft and libmpg123 for the full audio path
- Rust is optional, used only for `rust/xs_memory`

### Distribution packages

**Debian / Ubuntu**

```sh
sudo apt install build-essential cmake libsdl2-dev libfreetype-dev \
  libopenal-dev libmpg123-dev libvulkan-dev glslc
```

**Arch Linux**

```sh
sudo pacman -S --needed base-devel cmake sdl2-compat freetype2 \
  openal mpg123 vulkan-headers vulkan-icd-loader shaderc
```

`sdl2-compat` provides the SDL2 API used by XSource. On older Arch
installations the package may still be called `sdl2`.

**Fedora**

```sh
sudo dnf install gcc-c++ cmake SDL2-devel freetype-devel \
  openal-soft-devel mpg123-devel vulkan-headers vulkan-loader-devel glslc
```

On Fedora 42 and newer, `SDL2-devel` may be replaced by
`sdl2-compat-devel`; either package provides the SDL2 development files.
`glslc` belongs to the `shaderc` package on both Arch and Fedora.

The Vulkan packages and `glslc` are only needed for the Vulkan renderer. The
OpenGL-only build works without them. Add `rust` (Arch) or `rust cargo`
(Fedora) only if you want the optional memory-accounting component.

**Windows**

The recommended Windows toolchain is **MSYS2 UCRT64**. Install the compiler,
CMake, Ninja, pkg-config, and the native dependencies from an MSYS2 UCRT64
shell:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-pkgconf \
  mingw-w64-ucrt-x86_64-sdl2-compat mingw-w64-ucrt-x86_64-freetype \
  mingw-w64-ucrt-x86_64-openal mingw-w64-ucrt-x86_64-mpg123 \
  mingw-w64-ucrt-x86_64-vulkan-headers mingw-w64-ucrt-x86_64-vulkan-loader \
  mingw-w64-ucrt-x86_64-shaderc
```

With Visual Studio 2022, install the **Desktop development with C++**
workload and get the dependencies through vcpkg:

```powershell
vcpkg install sdl2 freetype openal-soft mpg123 vulkan-headers vulkan-loader shaderc
cmake -S . -B build -G Ninja ^
  -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake
cmake --build build
```

The Vulkan runtime comes with the graphics driver; the Vulkan SDK is only
needed for shader compilation (`glslc`) if you do not use vcpkg or MSYS2
packages. OpenGL support ships with Windows.

### CMake

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

### waf

```sh
./waf configure
./waf build -j"$(nproc)"
./waf test
```

Legacy OpenGL 2.x build without Vulkan:

```sh
./waf configure --legacy --renderer=gl2
```

Windows builds use the same CMake project with MinGW-w64 or MSVC. Cross-building
with waf is also supported:

```sh
./waf configure --windows --renderer=all
./waf build
```

## Running

XSource does not ship a game. Point it at your own Half-Life 2 installation:

```sh
./build/xs_demo \
  "/path/to/Half-Life 2/hl2/maps/d1_trainstation_01.bsp" \
  -game "/path/to/Half-Life 2/hl2" \
  --play
```

Select a renderer explicitly:

```sh
./build/xs_demo "/path/to/Half-Life 2/hl2/maps/d1_town_01.bsp" \
  -game "/path/to/Half-Life 2/hl2" --play --api vulkan
```

Useful command-line options:

| Option | Description |
|---|---|
| `--play` | Walk on the map instead of using the free-fly camera. |
| `--api opengl` | Use the OpenGL renderer. |
| `--api vulkan` | Use the Vulkan renderer. |
| `--width N --height N` | Set the window size. |
| `-game <dir>` | Select the game directory containing `gameinfo.txt`. |
| `--menu` | Start with the GameUI menu. |

The console opens with the tilde key. It supports `help`, `map`, `changelevel`,
`setpos`, `noclip`, `god`, `fps`, `quit`, and the standard `+`/`-` button
commands. Test hooks such as `XS_CMDS`, `XS_KEYS`, and `XS_SCREENSHOT` are
available for headless checks.

### Tools

- `xs_mapinfo <map.bsp> [--entities] [--textures] [--export-obj out.obj]` —
  inspect BSP geometry, entities, and textures.
- `mktestmap <dir>` — generate structurally valid synthetic test maps.
- `studio_dump`, `vtfdump`, `vkprobe` — inspect models, textures, and Vulkan
  capabilities.

## Project layout

```
apps/xs_demo/        game client, HUD, menu, rendering loop
apps/xs_mapinfo/     BSP inspection tool
include/xsource/     public engine headers
src/formats/         BSP, VPK, VTF, VMT, MDL, PHY, ZIP, compression readers
src/world/           world loading and material resolution
src/game/            entity I/O and game-side systems
src/physics/         physics interface and Box3D integration
src/rhi/             OpenGL and Vulkan renderers and shaders
src/platform/        window, input, audio, threads
test/                unit, format, and round-trip tests
third_party/         vendored libraries and their licenses
```

## Legal

- XSource is **not affiliated with or endorsed by Valve Corporation**.
- XSource does **not** include Half-Life 2 game assets, maps, VPKs, models,
  textures, sounds, or game binaries. You must provide your own legally owned
  copy of the game.
- No leaked or proprietary engine source code is included in this repository.
  Public Source SDK code and other engine sources were consulted only as
  factual references; the implementation here is original code.
- Half-Life, Half-Life 2, Source, Steam, and related marks are trademarks of
  Valve Corporation. Screenshots in this README depict the user's own game
  content and are included solely to demonstrate XSource rendering.
- XSource is licensed under **MIT OR Apache-2.0**. See `LICENSE`,
  `LICENSE-MIT`, and `LICENSE-APACHE`.
- Third-party components retain their own licenses. See `THIRD_PARTY.md` and
  the license files under `third_party/`.

## Contributing

This is an experimental project and the architecture is still moving. Bug
reports, experiments, clean-room format readers, renderer work, and map
compatibility fixes are welcome. Please do not submit game assets, extracted
Valve content, or code copied from non-open-source engine sources.
