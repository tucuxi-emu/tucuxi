# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

# CXX: CafeGLSL, linked through tucuxi_vm_gx, is C++ inside.
project(vm_test LANGUAGES C CXX)

if(NOT DEFINED CPU_DIR)
	set(CPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../cpu")
endif()
if(NOT DEFINED LIB_DIR)
	set(LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../lib")
endif()
if(NOT DEFINED GXTOGX2_DIR)
	set(GXTOGX2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../gxToGx2")
endif()

add_executable(${PROJECT_NAME}
	source/main.c
)

# The VM and the shared Wii U host code (tucuxi_vm brings the portable VM,
# tucuxi_wii, with it), see lib/README.md.
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm)

wut_create_rpx(${PROJECT_NAME})
dkp_target_generate_symbol_list(${PROJECT_NAME})

# "... Dev" is installed beside a release (lib/include/vm/build.h).
set(BUNDLE_NAME "Tucuxi VM")
if(TUCUXI_DEV)
	string(APPEND BUNDLE_NAME " Dev")
endif()

# With gxToGx2 (lib/'s tucuxi_vm_gx), vm_test is the full Wii to Wii U
# graphics path: the guest's GX stream is decoded by wii_gpu and replayed
# through GX2. Pointing GXTOGX2_DIR elsewhere builds the console-only
# harness instead.
if(TARGET tucuxi_vm_gx)
	target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm_gx)
	# The shader compile benchmark; empty unless CafeGLSL was found.
	target_sources(${PROJECT_NAME} PRIVATE source/shader_bench.c)
	# The debug overlay draws text with lib/'s canvas.
	if(TARGET tucuxi_ui)
		target_sources(${PROJECT_NAME} PRIVATE source/debug_overlay.c)
		target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_ui)
		target_compile_definitions(${PROJECT_NAME} PRIVATE VM_TEST_OVERLAY=1)
	endif()

	# The fixed position/colour shader shared with gx2_triangle.
	dkp_add_asset_target(${PROJECT_NAME}_content
		${CMAKE_CURRENT_SOURCE_DIR}/../gx2_triangle/content)
	wut_create_wuhb(${PROJECT_NAME}
		NAME       "${BUNDLE_NAME}"
		ICON       ${CMAKE_CURRENT_SOURCE_DIR}/../meta/icon.png
		CONTENT    ${PROJECT_NAME}_content
	)
else()
	wut_create_wuhb(${PROJECT_NAME}
		NAME       "${BUNDLE_NAME}"
		ICON       ${CMAKE_CURRENT_SOURCE_DIR}/../meta/icon.png
	)
endif()

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
)

# For the session records (lib/include/vm/session.h).
if(TUCUXI_COMMIT)
	target_compile_definitions(${PROJECT_NAME} PRIVATE TUCUXI_COMMIT="${TUCUXI_COMMIT}")
endif()

# For the start log (lib/include/vm/build.h).
if(TUCUXI_VERSION)
	target_compile_definitions(${PROJECT_NAME} PRIVATE TUCUXI_VERSION="${TUCUXI_VERSION}")
endif()

option(TUCUXI_RECOMPILER "Run guest code through the block recompiler" OFF)
if(TUCUXI_RECOMPILER)
	target_compile_definitions(${PROJECT_NAME} PRIVATE TUCUXI_RECOMPILER=1)
endif()
