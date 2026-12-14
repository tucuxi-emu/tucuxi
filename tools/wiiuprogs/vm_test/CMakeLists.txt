# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

project(vm_test LANGUAGES C)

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
	${CPU_DIR}/src/boot.c
	${CPU_DIR}/src/cpu.c
	${CPU_DIR}/src/dol.c
	${CPU_DIR}/src/ios.c
	${CPU_DIR}/src/nand.c
	${CPU_DIR}/src/nand_host.c
	${CPU_DIR}/src/sysconf.c
	${CPU_DIR}/src/bt.c
	${CPU_DIR}/src/wpad.c
	${CPU_DIR}/src/irq.c
	${CPU_DIR}/src/dsp.c
	${CPU_DIR}/src/memory.c
)

target_include_directories(${PROJECT_NAME} PRIVATE
	${CPU_DIR}/include
)

# Shared Wii U VM host code (guest RAM mapping, ...), see lib/README.md.
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm)

wut_create_rpx(${PROJECT_NAME})
dkp_target_generate_symbol_list(${PROJECT_NAME})

# With gxToGx2 (lib/'s tucuxi_vm_gx), vm_test is the full Wii to Wii U
# graphics path: the guest's GX stream is decoded by wii_gpu and replayed
# through GX2. Pointing GXTOGX2_DIR elsewhere builds the console-only
# harness instead.
if(TARGET tucuxi_vm_gx)
	target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm_gx)

	# The fixed position/colour shader shared with gx2_triangle.
	dkp_add_asset_target(${PROJECT_NAME}_content
		${CMAKE_CURRENT_SOURCE_DIR}/../gx2_triangle/content)
	wut_create_wuhb(${PROJECT_NAME}
		NAME       "${PROJECT_NAME}"
		CONTENT    ${PROJECT_NAME}_content
	)
else()
	wut_create_wuhb(${PROJECT_NAME}
		NAME       "${PROJECT_NAME}"
	)
endif()

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
)
