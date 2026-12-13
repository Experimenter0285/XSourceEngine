# Third-party components

XSource is distributed under the **MIT OR Apache-2.0** dual license. See
`LICENSE`, `LICENSE-MIT`, and `LICENSE-APACHE`.

The following components are included in the source tree or used by the build.
Each component keeps its own license.

| Component | Location | License | Use |
|---|---|---|---|
| LZMA SDK (Igor Pavlov) | `third_party/lzma/` | Public domain | decoding LZMA-compressed BSP lumps and LZMA ZIP entries |
| miniz (Rich Geldreich / RAD) | `third_party/miniz/` | MIT (`third_party/miniz/LICENSE.TXT`) | `tinfl` for DEFLATE PAKFILE entries |
| Vulkan-Headers (Khronos) | `third_party/vulkan/` | Apache-2.0 / MIT (texts under `third_party/vulkan/LICENSES/`) | vendored Vulkan API headers |
| volk (Arseny Kapoulkine) | `third_party/volk/` | MIT (`third_party/volk/LICENSE.md`) | dynamic Vulkan loader loading |
| Box3D (Erin Catto) | `third_party/box3d/` | MIT | rigid-body physics behind the `xphysics` shim |
| sourcepp: mdlpp and parser core (Laura Lewis) | `third_party/sourcepp/` | MIT | MDL/VTX/VVD model parsing |
| BufferStream (Laura Lewis) | `third_party/bufferstream/` | MIT | binary reading for mdlpp |
| source-parsers: phyparser (TASBox) | `third_party/source-parsers/` | MIT | `.phy` collision parsing |
| half (Christian Rau) | `third_party/half/` | MIT | 16-bit floating point values for mdlpp |
| SDL2 | system library | zlib | window, input, audio, OpenGL context |
| FreeType | system library | FreeType License / GPL-2.0 | UI text rendering |
| OpenAL Soft | system library | LGPL-2.0-or-later | 3D audio |
| libmpg123 | system library | LGPL-2.1-or-later | MP3 decoding |
| Vulkan loader | system library | Apache-2.0 | loading the Vulkan driver |

## Not included

The repository does not contain or link against the Source SDK 2013,
`source-engine`, or other proprietary Valve engine sources. Those projects were
read only as factual references for format and behavior checks; no code from
them is copied into XSource.

Game assets from Half-Life 2 or other Valve games are not part of this
repository. The engine reads them from a user-provided game installation at
runtime.

## Local changes to sourcepp (MIT)

- `include/sourcepp/Math.h`: `QuatCompressed64` uses `uint64_t` bit fields
  (8 bytes, matching Source's `Quaternion64`). The original `uint32_t` fields
  made the structure 12 bytes and broke animations with 64-bit raw rotations.
- `src/mdlpp/structs/MDL.cpp` and `include/mdlpp/structs/MDL.h` (marked
  "XSource patch"):
  - bone data parsing is a free function `parseBoneData`; RLE tracks are read
    over the block's own frame count (a section holds `sectionFrames + 1`
    frames);
  - every used section of a long animation is parsed into
    `AnimDesc::sectionBones` (section 0 replaces the descriptor's own data when
    it points elsewhere; the separate last-frame section is included);
  - `MDL::loadAnimationBlocks()` reads animations and sections stored in the
    external `.ani` file (`animBlock > 0`: the block's `dataStart + animIndex`;
    index 0 is a valid start of a block).
