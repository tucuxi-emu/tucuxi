# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

project(launcher LANGUAGES C)

if(NOT DEFINED CPU_DIR)
	set(CPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../cpu")
endif()
if(NOT DEFINED LIB_DIR)
	set(LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../lib")
endif()
# The launcher is only a menu: it hands the chosen program to vm_test
# (ADR 0013) and never draws guest graphics, so lib/ is built without its
# GX library (tucuxi_vm_gx).
set(GXTOGX2_DIR "${CMAKE_CURRENT_BINARY_DIR}/no-gxtogx2")

add_executable(${PROJECT_NAME}
	source/main.c
)

# The app scan (wii/homebrew.h, in the portable VM) and the hand-off
# (vm/launch.h), see lib/README.md.
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm)

wut_create_rpx(${PROJECT_NAME})
dkp_target_generate_symbol_list(${PROJECT_NAME})

wut_create_wuhb(${PROJECT_NAME}
	NAME       "${PROJECT_NAME}"
	ICON       ${CMAKE_CURRENT_SOURCE_DIR}/../meta/icon.png
)

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
)
