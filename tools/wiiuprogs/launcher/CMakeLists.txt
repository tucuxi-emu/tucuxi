# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.13)

# CXX: CafeGLSL, linked through tucuxi_ui, is C++ inside.
project(launcher LANGUAGES C CXX)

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
	source/icon_loader.c
	source/main.c
	source/menu.c
	source/menu_draw.c
)

# The app scan (wii/homebrew.h, in the portable VM), the hand-off
# (vm/launch.h) and the 2D drawing (vm/canvas.h), see lib/README.md.
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm tucuxi_ui)

wut_create_rpx(${PROJECT_NAME})
dkp_target_generate_symbol_list(${PROJECT_NAME})

# The menu shows the Tucuxi icon too: /vol/content/icon.png.
dkp_add_asset_target(${PROJECT_NAME}_content ${CMAKE_CURRENT_SOURCE_DIR}/../meta)
wut_create_wuhb(${PROJECT_NAME}
	NAME       "Tucuxi"
	ICON       ${CMAKE_CURRENT_SOURCE_DIR}/../meta/icon.png
	CONTENT    ${PROJECT_NAME}_content
)

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
)
