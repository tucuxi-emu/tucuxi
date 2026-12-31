# SPDX-License-Identifier: GPL-2.0-or-later
#
# tucuxi_vm: Wii U-side pieces of a VM host (guest machine, RAM mapping,
# input, counters), shared by the programs in tools/wiiuprogs. It uses
# coreinit, so it only builds with the wut toolchain. Programs pull it in with:
#
#   add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
#   target_link_libraries(<program> PRIVATE tucuxi_vm)
#
# tucuxi_wii is the portable VM (cpu/src) compiled for the Wii U; tucuxi_vm
# links it, so programs do not list cpu/ sources themselves.
#
# tucuxi_ui draws menus (vm/canvas.h, vm/ttf.h, vm/png.h) when CafeGLSL,
# FreeType and libpng are found, as they are in the build image; check
# if(TARGET tucuxi_ui). It needs neither the VM nor gxToGx2.
#
# tucuxi_vm_gx adds the GX path (vm/display.h, the wii_gpu device and
# gxToGx2) when gxToGx2 is found; check if(TARGET tucuxi_vm_gx).
cmake_minimum_required(VERSION 3.13)

if(NOT DEFINED CPU_DIR)
	set(CPU_DIR "${CMAKE_CURRENT_LIST_DIR}/../cpu")
endif()
if(NOT DEFINED GXTOGX2_DIR)
	set(GXTOGX2_DIR "${CMAKE_CURRENT_LIST_DIR}/../gxToGx2")
endif()

# Same sources as the host build's wii_cpu (cpu/CMakeLists.txt); keep the two
# lists in step. gpu.c goes with the GX path below.
add_library(tucuxi_wii STATIC
	${CPU_DIR}/src/memory.c
	${CPU_DIR}/src/dol.c
	${CPU_DIR}/src/ios.c
	${CPU_DIR}/src/net.c
	${CPU_DIR}/src/nand.c
	${CPU_DIR}/src/nand_host.c
	${CPU_DIR}/src/nand_image.c
	${CPU_DIR}/src/sd.c
	${CPU_DIR}/src/sd_rules.c
	${CPU_DIR}/src/homebrew.c
	${CPU_DIR}/src/title.c
	${CPU_DIR}/src/channel_icon.c
	${CPU_DIR}/src/crypto.c
	${CPU_DIR}/src/wad.c
	${CPU_DIR}/src/disc.c
	${CPU_DIR}/src/disc_boot.c
	${CPU_DIR}/src/disc_scan.c
	${CPU_DIR}/src/drive.c
	${CPU_DIR}/src/drive_files.c
	${CPU_DIR}/third_party/fatfs/ff.c
	${CPU_DIR}/third_party/fatfs/ffunicode.c
	${CPU_DIR}/src/session.c
	${CPU_DIR}/src/di.c
	${CPU_DIR}/src/sysconf.c
	${CPU_DIR}/src/wpad.c
	${CPU_DIR}/src/pad_map.c
	${CPU_DIR}/src/config.c
	${CPU_DIR}/src/bt.c
	${CPU_DIR}/src/bt_remote.c
	${CPU_DIR}/src/pqueue.c
	${CPU_DIR}/src/irq.c
	${CPU_DIR}/src/dsp.c
	${CPU_DIR}/src/ax.c
	${CPU_DIR}/src/dsp_mixer.c
	${CPU_DIR}/src/audio_ring.c
	${CPU_DIR}/src/audio_stretch.c
	${CPU_DIR}/src/si.c
	${CPU_DIR}/src/ai.c
	${CPU_DIR}/src/vi.c
	${CPU_DIR}/src/boot.c
	${CPU_DIR}/src/fpu_estimate.c
	${CPU_DIR}/src/cpu.c
	${CPU_DIR}/src/code_map.c
	${CPU_DIR}/src/recomp.c
	${CPU_DIR}/src/recomp_emit.c
	${CPU_DIR}/src/recomp_mem.c
	${CPU_DIR}/src/recomp_names.c
	${CPU_DIR}/src/profile.c
	${CPU_DIR}/src/pace.c
)
target_include_directories(tucuxi_wii PUBLIC ${CPU_DIR}/include)
target_compile_options(tucuxi_wii PRIVATE -Wall)

add_library(tucuxi_vm STATIC
	source/audio.c
	source/codegen.c
	source/config.c
	source/console_keys.c
	source/file.c
	source/launch.c
	source/machine.c
	source/memory.c
	source/perf.c
	source/profiler.c
	source/raw_device.c
	source/recomp.c
	source/session.c
	source/usb_files.c
	source/wpad.c
)

target_include_directories(tucuxi_vm PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include)
# The vm/ headers build on the portable VM's wii/ types.
target_link_libraries(tucuxi_vm PUBLIC tucuxi_wii)

target_compile_options(tucuxi_vm PRIVATE -Wall)

# The build installed beside a release (vm/build.h, tools/dev-build.sh).
option(TUCUXI_DEV "Build Tucuxi Dev, with bundles and files of its own" OFF)
if(TUCUXI_DEV)
	target_compile_definitions(tucuxi_vm PUBLIC TUCUXI_DEV=1)
endif()

# 2D drawing. CafeGLSL is C++ inside, so programs linking it enable CXX.
find_package(cafeglsl QUIET)
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(VM_UI QUIET freetype2 libpng)
endif()
if(cafeglsl_FOUND AND VM_UI_FOUND)
	add_library(tucuxi_ui STATIC EXCLUDE_FROM_ALL
		source/canvas.c
		source/canvas_gx2.c
		source/font.c
		source/overlay.c
		source/png.c
		source/ttf.c
	)
	target_include_directories(tucuxi_ui PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include
		${CPU_DIR}/include)
	target_include_directories(tucuxi_ui PRIVATE ${VM_UI_STATIC_INCLUDE_DIRS})
	# Static: the libraries' own dependencies (zlib, bzip2, brotli) too.
	target_link_directories(tucuxi_ui PUBLIC ${VM_UI_STATIC_LIBRARY_DIRS})
	target_link_libraries(tucuxi_ui PUBLIC cafeglsl::cafeglsl ${VM_UI_STATIC_LIBRARIES})
	target_compile_options(tucuxi_ui PRIVATE -Wall)
endif()

if(EXISTS ${GXTOGX2_DIR}/src/render/gx2_renderer.c)
	add_library(tucuxi_vm_gx STATIC
		source/display.c
		source/frame_dump.c
		source/gx_worker.c
		source/runner.c
		${CPU_DIR}/src/gpu.c
		${GXTOGX2_DIR}/src/capture/capture.c
		${GXTOGX2_DIR}/src/capture/ring.c
		${GXTOGX2_DIR}/src/capture/command_log.c
		${GXTOGX2_DIR}/src/decode/bp_state.c
		${GXTOGX2_DIR}/src/decode/cp_state.c
		${GXTOGX2_DIR}/src/decode/fifo.c
		${GXTOGX2_DIR}/src/decode/vertex.c
		${GXTOGX2_DIR}/src/decode/texture.c
		${GXTOGX2_DIR}/src/decode/texture_image.c
		${GXTOGX2_DIR}/src/draw/palettes.c
		${GXTOGX2_DIR}/src/decode/xf_state.c
		${GXTOGX2_DIR}/src/decode/lighting.c
		${GXTOGX2_DIR}/src/draw/packet.c
		${GXTOGX2_DIR}/src/draw/dump.c
		${GXTOGX2_DIR}/src/draw/vertex_batch.c
		${GXTOGX2_DIR}/src/draw/vertex_loop.c
		${GXTOGX2_DIR}/src/draw/efb_textures.c
		${GXTOGX2_DIR}/src/draw/frame_textures.c
		${GXTOGX2_DIR}/src/draw/texture_cache.c
		${GXTOGX2_DIR}/src/render/arena.c
		${GXTOGX2_DIR}/src/render/blend.c
		${GXTOGX2_DIR}/src/render/cull.c
		${GXTOGX2_DIR}/src/render/screen.c
		${GXTOGX2_DIR}/src/render/gx2_renderer.c
		${GXTOGX2_DIR}/src/shader/shader_cache.c
		${GXTOGX2_DIR}/src/shader/shader_id.c
		${GXTOGX2_DIR}/src/shader/shader_store.c
		${GXTOGX2_DIR}/src/shader/copy_glsl.c
		${GXTOGX2_DIR}/src/shader/tev_glsl.c
	)
	target_include_directories(tucuxi_vm_gx PUBLIC ${GXTOGX2_DIR}/include)
	target_compile_definitions(tucuxi_vm_gx PUBLIC WII_HAVE_GXTOGX2=1)
	target_link_libraries(tucuxi_vm_gx PUBLIC tucuxi_vm)
	target_compile_options(tucuxi_vm_gx PRIVATE -Wall)

	# Frame dumps are packed when zlib is there, as it is in the build image.
	if(PKG_CONFIG_FOUND)
		pkg_check_modules(VM_ZLIB QUIET zlib)
	endif()
	if(VM_ZLIB_FOUND)
		target_include_directories(tucuxi_vm_gx PRIVATE ${VM_ZLIB_STATIC_INCLUDE_DIRS})
		target_link_directories(tucuxi_vm_gx PUBLIC ${VM_ZLIB_STATIC_LIBRARY_DIRS})
		target_link_libraries(tucuxi_vm_gx PUBLIC ${VM_ZLIB_STATIC_LIBRARIES})
		target_compile_definitions(tucuxi_vm_gx PRIVATE VM_HAVE_ZLIB=1)
	endif()

	# The shader compile thread needs CafeGLSL, which the build image ships
	# (tools/container). It is C++ inside, so programs linking it enable CXX.
	find_package(cafeglsl QUIET)
	if(cafeglsl_FOUND)
		target_sources(tucuxi_vm_gx PRIVATE source/shader_blob.c source/shader_compiler.c)
		target_link_libraries(tucuxi_vm_gx PUBLIC cafeglsl::cafeglsl)
		target_compile_definitions(tucuxi_vm_gx PUBLIC VM_HAVE_CAFEGLSL=1)
	endif()
endif()
