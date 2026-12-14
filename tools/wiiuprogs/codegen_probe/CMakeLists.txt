# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

project(codegen_probe LANGUAGES C CXX ASM)
add_executable(${PROJECT_NAME})
wut_create_rpx(${PROJECT_NAME})

# Symbol list and map help when the probe is used from a debugger.
dkp_target_generate_symbol_list(${PROJECT_NAME})

wut_create_wuhb(${PROJECT_NAME}
	NAME       "${PROJECT_NAME}"
)

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
	$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_sources(${PROJECT_NAME} PRIVATE
	source/main.c
)
