# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

project(disc_probe LANGUAGES C CXX ASM)
add_executable(${PROJECT_NAME})
wut_create_rpx(${PROJECT_NAME})

wut_create_wuhb(${PROJECT_NAME}
	NAME       "${PROJECT_NAME}"
)

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
	-Wextra
)

target_sources(${PROJECT_NAME} PRIVATE
	source/check.c
	source/main.c
)

target_include_directories(${PROJECT_NAME} PRIVATE
	"$ENV{DEVKITPRO}/portlibs/wiiu/include"
)

# SHA-1, from the build image's portlibs.
target_link_libraries(${PROJECT_NAME} PRIVATE
	"$ENV{DEVKITPRO}/portlibs/wiiu/lib/libmbedcrypto.a"
)
