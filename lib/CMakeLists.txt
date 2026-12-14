# SPDX-License-Identifier: GPL-2.0-or-later
#
# tucuxi_vm: Wii U-side pieces of a VM host (guest machine, RAM mapping,
# input, counters), shared by the programs in tools/wiiuprogs. It uses
# coreinit, so it only builds with the wut toolchain. Programs pull it in with:
#
#   add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
#   target_link_libraries(<program> PRIVATE tucuxi_vm)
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

add_library(tucuxi_vm STATIC
	source/file.c
	source/machine.c
	source/memory.c
	source/perf.c
	source/wpad.c
)

target_include_directories(tucuxi_vm
	# The vm/ headers build on the portable VM's wii/ types.
	PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include ${CPU_DIR}/include
)

target_compile_options(tucuxi_vm PRIVATE -Wall)

if(EXISTS ${GXTOGX2_DIR}/src/render/gx2_renderer.c)
	add_library(tucuxi_vm_gx STATIC
		source/display.c
		${CPU_DIR}/src/gpu.c
		${GXTOGX2_DIR}/src/capture/capture.c
		${GXTOGX2_DIR}/src/decode/bp_state.c
		${GXTOGX2_DIR}/src/decode/cp_state.c
		${GXTOGX2_DIR}/src/decode/fifo.c
		${GXTOGX2_DIR}/src/decode/vertex.c
		${GXTOGX2_DIR}/src/decode/texture.c
		${GXTOGX2_DIR}/src/decode/xf_state.c
		${GXTOGX2_DIR}/src/draw/packet.c
		${GXTOGX2_DIR}/src/render/gx2_renderer.c
	)
	target_include_directories(tucuxi_vm_gx PUBLIC ${GXTOGX2_DIR}/include)
	target_compile_definitions(tucuxi_vm_gx PUBLIC WII_HAVE_GXTOGX2=1)
	target_link_libraries(tucuxi_vm_gx PUBLIC tucuxi_vm)
	target_compile_options(tucuxi_vm_gx PRIVATE -Wall)
endif()
