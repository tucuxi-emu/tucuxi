# SPDX-License-Identifier: GPL-2.0-or-later
#
# tucuxi_vm: Wii U-side pieces of a VM host (guest RAM mapping, ...), shared
# by the programs in tools/wiiuprogs. It uses coreinit, so it only builds with
# the wut toolchain. Programs pull it in with:
#
#   add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
#   target_link_libraries(<program> PRIVATE tucuxi_vm)
cmake_minimum_required(VERSION 3.13)

if(NOT DEFINED CPU_DIR)
	set(CPU_DIR "${CMAKE_CURRENT_LIST_DIR}/../cpu")
endif()

add_library(tucuxi_vm STATIC
	source/memory.c
)

target_include_directories(tucuxi_vm
	PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include
	# wii/memory.h for the bank sizes.
	PRIVATE ${CPU_DIR}/include
)

target_compile_options(tucuxi_vm PRIVATE -Wall)
