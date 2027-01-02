# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.16)

project(gxToGx2 C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Everything that builds on the host. The GX2 renderer
# (src/render/gx2_renderer.c) is not listed here; it needs wut and is built
# separately.
add_library(gx_to_gx2 STATIC
	src/decode/bp_state.c
	src/decode/cp_state.c
	src/decode/fifo.c
	src/decode/lighting.c
	src/decode/vertex.c
	src/decode/texture.c
	src/decode/texture_image.c
	src/draw/palettes.c
	src/decode/xf_state.c
	src/capture/capture.c
	src/capture/ring.c
	src/capture/command_log.c
	src/draw/packet.c
	src/draw/dump.c
	src/draw/vertex_batch.c
	src/draw/vertex_loop.c
	src/draw/efb_textures.c
	src/draw/frame_textures.c
	src/draw/texture_cache.c
	src/render/arena.c
	src/render/blend.c
	src/render/cull.c
	src/render/screen.c
	src/shader/shader_id.c
	src/shader/shader_cache.c
	src/shader/shader_store.c
	src/shader/copy_glsl.c
	src/shader/tev_glsl.c
)

target_include_directories(gx_to_gx2 PUBLIC include)
# sqrtf in the texgen normalize.
target_link_libraries(gx_to_gx2 PUBLIC m)
target_compile_options(gx_to_gx2 PRIVATE -Wall -Wextra -Werror)

enable_testing()

add_executable(gx_to_gx2_tests
	tests/test_main.c
	tests/test_cp_state.c
	tests/test_fifo.c
	tests/test_vertex.c
	tests/test_capture.c
	tests/test_ring.c
	tests/test_command_log.c
	tests/test_dump.c
	tests/test_packet.c
	tests/test_vertex_batch.c
	tests/test_vertex_loop.c
	tests/test_texture.c
	tests/test_bp_state.c
	tests/test_xf_state.c
	tests/test_lighting.c
	tests/test_shader_id.c
	tests/test_shader_cache.c
	tests/test_shader_store.c
	tests/test_copy_glsl.c
	tests/test_tev_glsl.c
	tests/test_frame_textures.c
	tests/test_efb_textures.c
	tests/test_texture_image.c
	tests/test_palettes.c
	tests/test_texture_cache.c
	tests/test_arena.c
	tests/test_blend.c
	tests/test_cull.c
	tests/test_screen.c
)
target_link_libraries(gx_to_gx2_tests PRIVATE gx_to_gx2 m)
target_include_directories(gx_to_gx2_tests PRIVATE tests)
# The cull rules need GX2's enum names; their values are part of the
# ABI, so the host build takes them from a tiny stub instead of wut.
target_include_directories(gx_to_gx2 PRIVATE ../tools/host-stubs)
target_include_directories(gx_to_gx2_tests PRIVATE ../tools/host-stubs)
# Golden TEV shaders (tests/golden), compared by test_tev_glsl.c.
target_compile_definitions(gx_to_gx2_tests PRIVATE
	GX_TEST_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
target_compile_options(gx_to_gx2_tests PRIVATE -Wall -Wextra -Werror)

add_test(NAME gx_to_gx2_tests COMMAND gx_to_gx2_tests)
