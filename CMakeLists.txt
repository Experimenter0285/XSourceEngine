cmake_minimum_required(VERSION 3.16)
project(XSource LANGUAGES C CXX VERSION 0.0.1 DESCRIPTION
        "Clean-room re-implementation of the Source engine for Half-Life 2 and SDK 2013 mods")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(WIN32)
  # Windows 7 x64 is the oldest supported target; keep the SDK declarations and
  # the MinGW runtime at 6.1 so no Vista+/Win8+ API is required.
  add_compile_definitions(_WIN32_WINNT=0x0601 WINVER=0x0601 NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

option(XS_BUILD_TESTS "Build unit tests" ON)
option(XS_BUILD_TOOLS "Build content tools (test map generator)" ON)
option(XS_BUILD_PHYS "Build box3d physics demo (P3)" ON)
option(XS_SDL_PLATFORM "Use SDL2 for platform layer" ON)
# the same switches as the waf build (./waf configure --help)
option(XS_LEGACY "Legacy profile: GL 2.0, no HDR/bloom, simple water, light physics" OFF)
if(WIN32)
  set(XS_GL_LIB opengl32)
else()
  set(XS_GL_LIB GL)
endif()
if(XS_LEGACY)
  add_compile_definitions(XS_LEGACY=1)
endif()

# the engine library, one folder per subsystem (src/<subsystem>/)
add_library(xsource STATIC
  # filesystem: loose folders, VPK and the BSP's pakfile as one search path
  src/filesystem/fs.cpp
  src/filesystem/source_fs.cpp
  # formats: the game files' readers
  src/formats/bsp_vh.cpp
  src/formats/entities.cpp
  src/formats/keyvalues.cpp
  src/formats/pixels.cpp
  src/formats/studio_model.cpp
  src/formats/vmt.cpp
  src/formats/vpk.cpp
  src/formats/vtf.cpp
  src/formats/vtf_decode.cpp
  src/formats/zip.cpp
  src/formats/compression.cpp
  src/formats/game_icon.cpp
  # world: the map turned into drawable data
  src/world/displacement.cpp
  src/world/lightmap.cpp
  src/world/source_materials.cpp
  src/world/static_props.cpp
  src/world/xworld.cpp
  src/world/world_vis.cpp
  # physics: traces and collision (Box3D side added below)
  src/physics/collision.cpp
  src/physics/prop_collision.cpp
  src/physics/trace_hull.cpp
  # game: entity inputs and outputs, the event queue, the logic entities of the map
  src/game/entity_io.cpp
  src/game/brush_entities.cpp
  src/game/area_portals.cpp
  # render: Source's integer-HDR exposure control (histogram, adaptation, bloom amount)
  src/render/hdr_tonemap.cpp
  # rhi: renderers (Vulkan added below when available)
  src/rhi/rhi.cpp
  src/rhi/rhi_gl.cpp
  # platform: the system analyzer, the worker pool (xsource_mcore) and the
  # optional Rust memory bridge
  src/platform/sysinfo.cpp
  src/platform/threads.cpp
  src/platform/memory_stats.cpp
  # ui
  src/ui/hud_animation.cpp
  src/ui/platform_ui.cpp
)
target_include_directories(xsource PUBLIC include)

# compression: public-domain LZMA SDK decoder and miniz's deflate
add_library(xs_lzma STATIC third_party/lzma/LzmaDec.c)
target_include_directories(xs_lzma PUBLIC third_party/lzma)
add_library(xs_miniz STATIC third_party/miniz/miniz.c)
target_include_directories(xs_miniz PUBLIC third_party/miniz)
target_link_libraries(xsource PRIVATE xs_lzma xs_miniz)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(xsource PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---- Rust memory component (optional: the C++ bridge falls back to no-op)
find_program(CARGO_EXECUTABLE cargo)
if(CARGO_EXECUTABLE)
  if(WIN32)
    set(XS_MEMORY_RUST_LIB "xs_memory.dll")
    if(MSVC)
      set(XS_RUST_TARGET "x86_64-pc-windows-msvc")
    else()
      set(XS_RUST_TARGET "x86_64-pc-windows-gnu")
    endif()
  else()
    set(XS_MEMORY_RUST_LIB "libxs_memory.so")
    set(XS_RUST_TARGET "")
  endif()
  if(XS_RUST_TARGET)
    set(XS_RUST_ARGS --target ${XS_RUST_TARGET})
    set(XS_RUST_OUT ${CMAKE_SOURCE_DIR}/rust/xs_memory/target/${XS_RUST_TARGET}/release/${XS_MEMORY_RUST_LIB})
  else()
    set(XS_RUST_ARGS "")
    set(XS_RUST_OUT ${CMAKE_SOURCE_DIR}/rust/xs_memory/target/release/${XS_MEMORY_RUST_LIB})
  endif()
  add_custom_target(xs_memory_rust ALL
    COMMAND ${CARGO_EXECUTABLE} build --release ${XS_RUST_ARGS}
            --manifest-path ${CMAKE_SOURCE_DIR}/rust/xs_memory/Cargo.toml
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${XS_RUST_OUT} ${CMAKE_BINARY_DIR}/${XS_MEMORY_RUST_LIB}
    BYPRODUCTS ${CMAKE_BINARY_DIR}/${XS_MEMORY_RUST_LIB}
    COMMENT "Building the Rust xs_memory component")
  add_dependencies(xsource xs_memory_rust)
endif()

# ---- models: mdlpp (MDL/VTX/VVD) from sourcepp, MIT, vendored with the pieces it
# needs (sourcepp parser core, BufferStream, half); see THIRD_PARTY.md
add_library(xs_mdlpp STATIC
  third_party/sourcepp/src/mdlpp/mdlpp.cpp
  third_party/sourcepp/src/mdlpp/structs/MDL.cpp
  third_party/sourcepp/src/mdlpp/structs/VTX.cpp
  third_party/sourcepp/src/mdlpp/structs/VVD.cpp
  third_party/sourcepp/src/sourcepp/parser/Binary.cpp)
target_include_directories(xs_mdlpp PUBLIC third_party/sourcepp/include
                                            third_party/bufferstream/include
                                            third_party/half/include)
target_compile_features(xs_mdlpp PUBLIC cxx_std_20)
target_link_libraries(xsource PUBLIC xs_mdlpp)

# ---- prop collision: phyparser (.phy) from source-parsers, MIT, vendored with the
# shared helpers it needs; see THIRD_PARTY.md
add_library(xs_phyparser STATIC
  third_party/source-parsers/packages/phyparser/phy.cpp
  third_party/source-parsers/packages/phyparser/helpers/surface-parser.cpp
  third_party/source-parsers/packages/phyparser/helpers/text-section-parser.cpp
  third_party/source-parsers/packages/source-parsers-shared/internal/offset-data-view.cpp)
target_include_directories(xs_phyparser PUBLIC third_party/source-parsers/packages)
target_compile_features(xs_phyparser PUBLIC cxx_std_20)
target_link_libraries(xsource PUBLIC xs_phyparser)
set_target_properties(xsource PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  OUTPUT_NAME xsource)

# ---- apps -------------------------------------------------------------
add_executable(xs_mapinfo apps/xs_mapinfo/main.cpp)
target_link_libraries(xs_mapinfo PRIVATE xsource)

option(XS_BUILD_DEMO "Build xs_demo (requires SDL2 + OpenGL)" ON)
# the engine's build number (BUILD_NUMBER, +1 with every update): the
# console's "XSource Engine 24 (build NNNN)" line
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/BUILD_NUMBER" XS_BUILD_NUMBER)
string(STRIP "${XS_BUILD_NUMBER}" XS_BUILD_NUMBER)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/BUILD_NUMBER")
add_compile_definitions(XS_BUILD_NUMBER=${XS_BUILD_NUMBER})
# the sound system on OpenAL (OpenAL Soft); without it the demo keeps the SDL mixer
find_package(PkgConfig QUIET)

pkg_check_modules(OPENAL_PC QUIET openal)
if(OPENAL_PC_FOUND)
  target_sources(xsource PRIVATE src/audio/audio.cpp)
  target_include_directories(xsource PRIVATE ${OPENAL_PC_INCLUDE_DIRS})
  target_link_directories(xsource PUBLIC ${OPENAL_PC_LIBRARY_DIRS})
  target_link_libraries(xsource PUBLIC ${OPENAL_PC_LIBRARIES})
  target_compile_definitions(xsource PUBLIC XS_HAVE_OPENAL=1)
  # the game's music and some effects are MP3 (sound/music/*.mp3): libmpg123
  # (LGPL-2.1, linked dynamically)
  pkg_check_modules(MPG123_PC QUIET libmpg123)
  if(MPG123_PC_FOUND)
    target_include_directories(xsource PRIVATE ${MPG123_PC_INCLUDE_DIRS})
    target_link_directories(xsource PUBLIC ${MPG123_PC_LIBRARY_DIRS})
    target_link_libraries(xsource PUBLIC ${MPG123_PC_LIBRARIES})
    target_compile_definitions(xsource PRIVATE XS_HAVE_MPG123=1)
  endif()
endif()
pkg_check_modules(SDL2_PC QUIET sdl2)
if(XS_BUILD_DEMO AND SDL2_PC_FOUND)
  target_sources(xsource PRIVATE src/platform/platform_sdl.cpp)
  # ---- Vulkan renderer: glslc builds the shaders; volk loads the Vulkan
  # loader at run time, so the executable starts on OpenGL-only machines too
  find_program(GLSLC glslc)
  if(GLSLC AND NOT XS_LEGACY)
    set(XS_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
    file(MAKE_DIRECTORY ${XS_GEN_DIR})
    set(XS_SHADER_INCS)
    foreach(name lit.vert lit.frag shadow.frag plain.vert plain.frag 2d.vert 2d.frag world.vert world.frag
                 post.vert post_downsample.frag post_blur.frag post_add.frag taa.frag)
      string(REPLACE "." "_" sym "xs_${name}")
      set(src ${CMAKE_SOURCE_DIR}/src/rhi/shaders/${name})
      set(spv ${XS_GEN_DIR}/${name}.spv)
      set(inc ${XS_GEN_DIR}/${name}.inc)
      add_custom_command(OUTPUT ${spv}
        COMMAND ${GLSLC} --target-env=vulkan1.1 -O -o ${spv} ${src}
        DEPENDS ${src} VERBATIM)
      add_custom_command(OUTPUT ${inc}
        COMMAND ${CMAKE_COMMAND} -DIN=${spv} -DOUT=${inc} -DSYM=${sym}
                -P ${CMAKE_SOURCE_DIR}/cmake/embed_spv.cmake
        DEPENDS ${spv} ${CMAKE_SOURCE_DIR}/cmake/embed_spv.cmake VERBATIM)
      list(APPEND XS_SHADER_INCS ${inc})
    endforeach()
    file(WRITE ${XS_GEN_DIR}/vk_shaders.hpp
      "// generated: the SPIR-V of the Vulkan shaders\n#pragma once\n"
      "#include \"lit.vert.inc\"\n#include \"lit.frag.inc\"\n#include \"shadow.frag.inc\"\n"
      "#include \"plain.vert.inc\"\n#include \"plain.frag.inc\"\n"
      "#include \"2d.vert.inc\"\n#include \"2d.frag.inc\"\n"
      "#include \"world.vert.inc\"\n#include \"world.frag.inc\"\n"
      "#include \"post.vert.inc\"\n#include \"post_downsample.frag.inc\"\n"
      "#include \"post_blur.frag.inc\"\n#include \"post_add.frag.inc\"\n"
      "#include \"taa.frag.inc\"\n")
    add_custom_target(xs_shaders DEPENDS ${XS_SHADER_INCS})
    add_dependencies(xsource xs_shaders)
    add_library(xs_volk STATIC third_party/volk/volk.c)
    target_include_directories(xs_volk PUBLIC third_party/volk third_party/vulkan/include)
    target_link_libraries(xs_volk PUBLIC ${CMAKE_DL_LIBS})
    target_sources(xsource PRIVATE src/rhi/rhi_vulkan.cpp)
    target_include_directories(xsource PRIVATE ${XS_GEN_DIR} third_party/volk third_party/vulkan/include)
    target_link_libraries(xsource PRIVATE xs_volk)
    target_compile_definitions(xsource PUBLIC XS_HAS_VULKAN=1)
    message(STATUS "Vulkan renderer: volk (runtime loader), shaders via ${GLSLC}")
  else()
    target_compile_definitions(xsource PUBLIC XS_HAS_VULKAN=0)
    if(XS_LEGACY)
      message(STATUS "Vulkan renderer disabled: the legacy profile is OpenGL 2.0 only")
    else()
      message(STATUS "Vulkan renderer disabled (needs glslc)")
    endif()
  endif()
  target_include_directories(xsource PRIVATE ${SDL2_PC_INCLUDE_DIRS})
  add_executable(xs_demo apps/xs_demo/main.cpp apps/xs_demo/game_menu.cpp)
  target_include_directories(xs_demo PRIVATE ${SDL2_PC_INCLUDE_DIRS})
  target_link_directories(xs_demo PRIVATE ${SDL2_PC_LIBRARY_DIRS})
  pkg_check_modules(FREETYPE_PC REQUIRED freetype2)  # text for the HUD and menus
  target_include_directories(xs_demo PRIVATE ${FREETYPE_PC_INCLUDE_DIRS})
  target_link_libraries(xs_demo PRIVATE xsource ${SDL2_PC_LIBRARIES} ${FREETYPE_PC_LIBRARIES} ${XS_GL_LIB})
  if(WIN32)
    # SDL2 is loaded at run time; put the DLL beside the built client.
    find_file(XS_SDL2_DLL NAMES SDL2.dll
      PATHS ${SDL2_PC_LIBRARY_DIRS}/../bin ${CMAKE_PREFIX_PATH}/bin
      NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    if(XS_SDL2_DLL)
      add_custom_command(TARGET xs_demo POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${XS_SDL2_DLL} $<TARGET_FILE_DIR:xs_demo>)
    endif()
    if(MINGW)
      target_link_options(xs_demo PRIVATE -static-libgcc -static-libstdc++)
      get_filename_component(XS_MINGW_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
      foreach(dll libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll)
        find_file(XS_MINGW_${dll} NAMES ${dll} PATHS ${XS_MINGW_BIN}
          NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        if(XS_MINGW_${dll})
          add_custom_command(TARGET xs_demo POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${XS_MINGW_${dll}} $<TARGET_FILE_DIR:xs_demo>)
        endif()
      endforeach()
    endif()
  endif()
  add_executable(xs_rendertest apps/xs_rendertest/main.cpp)
  target_include_directories(xs_rendertest PRIVATE ${SDL2_PC_INCLUDE_DIRS})
  target_link_directories(xs_rendertest PRIVATE ${SDL2_PC_LIBRARY_DIRS})
  target_link_libraries(xs_rendertest PRIVATE xsource ${SDL2_PC_LIBRARIES} ${XS_GL_LIB})
else()
  message(STATUS "SDL2 not found (or demo off); building without xs_demo/platform_sdl")
endif()

# ---- Box3D physics + phys demo (P3) ------------------------------------
# box3d (MIT) is vendored in third_party/box3d (the library part: CMakeLists.txt,
# src, include, LICENSE). XS_BOX3D_DIR points at another copy when set.
set(XS_BOX3D_DIR "" CACHE PATH "Box3D source folder (default: third_party/box3d)")
if(NOT XS_BOX3D_DIR)
  foreach(cand "${CMAKE_CURRENT_SOURCE_DIR}/third_party/box3d"
               "${CMAKE_CURRENT_SOURCE_DIR}/../09_PHYSICS_ENGINE/box3d")
    if(NOT XS_BOX3D_DIR AND EXISTS "${cand}/CMakeLists.txt")
      set(XS_BOX3D_DIR "${cand}")
    endif()
  endforeach()
endif()
if(XS_BUILD_PHYS AND XS_BUILD_DEMO AND SDL2_PC_FOUND)
  if(XS_BOX3D_DIR AND EXISTS "${XS_BOX3D_DIR}/CMakeLists.txt")
    # not top level -> box3d skips its own samples/tests
    add_subdirectory("${XS_BOX3D_DIR}" "box3d")
    target_sources(xsource PRIVATE src/physics/xs_physics.cpp src/physics/phys_surfaces.cpp)
    target_compile_definitions(xsource PUBLIC XS_HAVE_PHYSICS=1)
    target_include_directories(xsource PUBLIC "${XS_BOX3D_DIR}/include")
    add_executable(xs_physdemo apps/xs_physdemo/main.cpp)
    target_include_directories(xs_physdemo PRIVATE ${SDL2_PC_INCLUDE_DIRS})
    target_link_directories(xs_physdemo PRIVATE ${SDL2_PC_LIBRARY_DIRS})
    target_link_libraries(xs_physdemo PRIVATE xsource box3d ${SDL2_PC_LIBRARIES} ${XS_GL_LIB})
    message(STATUS "Box3D wired: xs_physdemo target on")
  else()
    message(STATUS "box3d not found next to xsource; skipping physics demo")
  endif()
endif()

# xs_demo play mode uses the physics shim: link Box3D into it as well
if(XS_BUILD_PHYS AND TARGET xs_demo AND TARGET box3d)
  target_link_libraries(xs_demo PRIVATE box3d)
endif()

# xs_demo is the sole game entry point; game content is colocated beside it.
if(XS_BUILD_TOOLS)
  add_executable(mktestmap tools/mktestmap/main.cpp)
  target_link_libraries(mktestmap PRIVATE xsource)
  add_executable(vtfdump tools/vtfdump/main.cpp)
  target_link_libraries(vtfdump PRIVATE xsource)
endif()

# ---- platform: SDL2 is introduced with the renderer stage (P2) -------------

# ---- tests ------------------------------------------------------------
if(XS_BUILD_TESTS)
  enable_testing()
  find_package(Threads REQUIRED)
  # generate reference maps first so load_tests has real input
  add_executable(xs_load_test test/load_test.cpp)
  target_link_libraries(xs_load_test PRIVATE xsource)
  set(TESTDATA_DIR ${CMAKE_CURRENT_BINARY_DIR}/test_data)
  file(MAKE_DIRECTORY ${TESTDATA_DIR})
  if(XS_BUILD_TOOLS)
    # reference maps are generated by mktestmap post-build
    add_custom_command(TARGET mktestmap POST_BUILD
      COMMAND $<TARGET_FILE:mktestmap> ${TESTDATA_DIR}
      COMMENT "generating reference test maps")
    add_test(NAME load_tests
      COMMAND xs_load_test ${TESTDATA_DIR}/testroom_v20.bsp)
    add_test(NAME roundtrip
      COMMAND ${CMAKE_COMMAND}
        -DTOOL_DIR=$<TARGET_FILE_DIR:mktestmap>
        -DTEST_DIR=$<TARGET_FILE_DIR:xs_load_test>
        -P ${CMAKE_SOURCE_DIR}/test/roundtrip.cmake)
  endif()
  add_executable(xs_entity_io_test test/entity_io_test.cpp)
  target_link_libraries(xs_entity_io_test PRIVATE xsource)
  add_test(NAME entity_io_tests COMMAND xs_entity_io_test)
  add_executable(xs_vtf_test test/vtf_test.cpp)
  target_link_libraries(xs_vtf_test PRIVATE xsource)
  add_test(NAME vtf_tests COMMAND xs_vtf_test)
  add_executable(xs_vpk_test test/vpk_test.cpp)
  target_link_libraries(xs_vpk_test PRIVATE xsource)
  add_test(NAME vpk_tests COMMAND xs_vpk_test)
  add_executable(xs_vmt_test test/vmt_test.cpp)
  target_link_libraries(xs_vmt_test PRIVATE xsource)
  add_test(NAME vmt_tests COMMAND xs_vmt_test)
  add_executable(xs_source_material_test test/source_material_test.cpp)
  target_link_libraries(xs_source_material_test PRIVATE xsource)
  add_test(NAME source_material_tests COMMAND xs_source_material_test)
  add_executable(xs_zip_test test/zip_test.cpp)
  target_link_libraries(xs_zip_test PRIVATE xsource)
  add_test(NAME zip_tests COMMAND xs_zip_test)
  add_executable(xs_compression_test test/compression_test.cpp)
  target_link_libraries(xs_compression_test PRIVATE xsource)
  add_test(NAME compression_tests COMMAND xs_compression_test)
  add_executable(xs_source_fs_test test/source_fs_test.cpp)
  target_link_libraries(xs_source_fs_test PRIVATE xsource)
  add_test(NAME source_fs_tests COMMAND xs_source_fs_test)
  add_executable(xs_brush_movers_test test/brush_movers_test.cpp)
  target_link_libraries(xs_brush_movers_test PRIVATE xsource)
  add_test(NAME brush_movers_tests COMMAND xs_brush_movers_test)
  add_executable(xs_hdr_tonemap_test test/hdr_tonemap_test.cpp)
  target_link_libraries(xs_hdr_tonemap_test PRIVATE xsource)
  add_test(NAME hdr_tonemap_tests COMMAND xs_hdr_tonemap_test)
  add_executable(xs_lightmap_test test/lightmap_test.cpp)
  target_link_libraries(xs_lightmap_test PRIVATE xsource)
  add_test(NAME lightmap_tests COMMAND xs_lightmap_test)
  add_executable(xs_collision_test test/collision_test.cpp)
  target_link_libraries(xs_collision_test PRIVATE xsource)
  add_test(NAME collision_tests COMMAND xs_collision_test)
  # Vulkan: the probe checks the loader and a driver; headers are vendored in third_party/
  find_library(VULKAN_LOADER vulkan)
  if(VULKAN_LOADER)
    add_executable(xs_vkprobe tools/vkprobe/main.cpp)
    target_include_directories(xs_vkprobe PRIVATE third_party/vulkan/include)
    target_link_libraries(xs_vkprobe PRIVATE ${VULKAN_LOADER})
  endif()
  add_executable(xs_cvars_test test/cvars_test.cpp)
  target_include_directories(xs_cvars_test PRIVATE apps/xs_demo)
  add_test(NAME cvars_tests COMMAND xs_cvars_test)
  add_executable(xs_settings_test test/settings_test.cpp)
  target_include_directories(xs_settings_test PRIVATE apps/xs_demo)
  add_test(NAME settings_tests COMMAND xs_settings_test)
  add_executable(xs_binds_test test/binds_test.cpp)
  target_include_directories(xs_binds_test PRIVATE apps/xs_demo)
  add_test(NAME binds_tests COMMAND xs_binds_test)
  if(FREETYPE_PC_FOUND)
    add_executable(xs_console_window_test test/console_window_test.cpp)
    target_include_directories(xs_console_window_test PRIVATE apps/xs_demo
                                                              ${FREETYPE_PC_INCLUDE_DIRS} include)
    target_link_libraries(xs_console_window_test PRIVATE ${FREETYPE_PC_LIBRARIES})
    add_test(NAME console_window_tests COMMAND xs_console_window_test)
  endif()
  add_executable(xs_wall_test test/wall_contact_test.cpp)
  target_link_libraries(xs_wall_test PRIVATE xsource)
  add_test(NAME wall_contact_tests COMMAND xs_wall_test)
  add_executable(xs_static_props_test test/static_props_test.cpp)
  target_link_libraries(xs_static_props_test PRIVATE xsource)
  add_test(NAME static_props_tests COMMAND xs_static_props_test)
  add_executable(xs_displacement_test test/displacement_test.cpp)
  target_link_libraries(xs_displacement_test PRIVATE xsource)
  add_test(NAME displacement_tests COMMAND xs_displacement_test)
  add_executable(xs_brush_entities_test test/brush_entities_test.cpp)
  target_link_libraries(xs_brush_entities_test PRIVATE xsource)
  add_test(NAME brush_entities_tests COMMAND xs_brush_entities_test)
  add_executable(xs_hud_animation_test test/hud_animation_test.cpp)
  target_link_libraries(xs_hud_animation_test PRIVATE xsource)
  add_test(NAME hud_animation_tests COMMAND xs_hud_animation_test)
  add_executable(xs_mips_test test/mips_test.cpp)
  target_link_libraries(xs_mips_test PRIVATE xsource)
  add_test(NAME mips_tests COMMAND xs_mips_test)
  add_executable(xs_console_history_test test/console_history_test.cpp)
  target_link_libraries(xs_console_history_test PRIVATE xsource)
  add_test(NAME console_history_tests COMMAND xs_console_history_test)
  if(OPENAL_PC_FOUND)
    add_executable(xs_audio_test test/audio_test.cpp)
    target_link_libraries(xs_audio_test PRIVATE xsource)
    add_test(NAME audio_tests COMMAND xs_audio_test)
  endif()
  add_executable(xs_movement_test test/movement_test.cpp)
  target_include_directories(xs_movement_test PRIVATE apps/xs_demo)
  target_link_libraries(xs_movement_test PRIVATE xsource)
  add_test(NAME movement_tests COMMAND xs_movement_test)
  add_executable(xs_duck_test test/duck_test.cpp)
  target_include_directories(xs_duck_test PRIVATE apps/xs_demo)
  target_link_libraries(xs_duck_test PRIVATE xsource)
  add_test(NAME duck_tests COMMAND xs_duck_test)
  add_executable(xs_platform_ui_test test/platform_ui_test.cpp)
  target_link_libraries(xs_platform_ui_test PRIVATE xsource)
  add_test(NAME platform_ui_tests COMMAND xs_platform_ui_test)
  add_executable(xs_sysinfo_test test/sysinfo_test.cpp)
  target_link_libraries(xs_sysinfo_test PRIVATE xsource)
  add_test(NAME sysinfo_tests COMMAND xs_sysinfo_test)
  add_executable(xs_threads_test test/threads_test.cpp)
  target_link_libraries(xs_threads_test PRIVATE xsource)
  add_test(NAME threads_tests COMMAND xs_threads_test)
  add_executable(xs_game_icon_test test/game_icon_test.cpp)
  target_link_libraries(xs_game_icon_test PRIVATE xsource)
  add_test(NAME game_icon_tests COMMAND xs_game_icon_test)
  add_executable(xs_game_menu_test test/game_menu_test.cpp apps/xs_demo/game_menu.cpp)
  target_include_directories(xs_game_menu_test PRIVATE apps/xs_demo)
  target_link_libraries(xs_game_menu_test PRIVATE xsource)
  add_test(NAME game_menu_tests COMMAND xs_game_menu_test)
  if(XS_BUILD_PHYS AND TARGET xs_physdemo)
    add_executable(xs_physics_test test/physics_test.cpp)
    target_link_libraries(xs_physics_test PRIVATE xsource box3d)
    add_test(NAME physics_tests COMMAND xs_physics_test)
    add_executable(xs_xsphysics_test test/xs_physics_test.cpp)
    target_link_libraries(xs_xsphysics_test PRIVATE xsource box3d)
    add_test(NAME xs_physics_behaviour COMMAND xs_xsphysics_test)
  endif()
endif()

install(TARGETS xsource xs_mapinfo
        ARCHIVE DESTINATION lib
        RUNTIME DESTINATION bin)
install(DIRECTORY include/ DESTINATION include/xsource)
