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
	source/compat.c
	source/compat_loader.c
	source/console_keys.c
	source/icon_loader.c
	source/main.c
	source/menu.c
	source/menu_draw.c
	source/nand_mover.c
	source/wad_installer.c
)

# The app scan (wii/homebrew.h, in the portable VM), the hand-off
# (vm/launch.h) and the 2D drawing (vm/canvas.h), see lib/README.md.
add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lib)
target_link_libraries(${PROJECT_NAME} PRIVATE tucuxi_vm tucuxi_ui)

# The compatibility list comes over HTTPS.
find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED libcurl)
target_include_directories(${PROJECT_NAME} PRIVATE ${CURL_INCLUDE_DIRS})
target_link_directories(${PROJECT_NAME} PRIVATE ${CURL_LIBRARY_DIRS})
target_link_libraries(${PROJECT_NAME} PRIVATE ${CURL_LIBRARIES})

wut_create_rpx(${PROJECT_NAME})
dkp_target_generate_symbol_list(${PROJECT_NAME})

# /vol/content: the Tucuxi icon, which the menu shows too, and the
# certificate authorities a web site is checked against. Those come from the
# build image's ca-certificates (Mozilla's list), so they are as new as it is.
set(CERTIFICATES /etc/ssl/certs/ca-certificates.crt)
if(NOT EXISTS ${CERTIFICATES})
	message(FATAL_ERROR "${CERTIFICATES} not found: build in the project's container")
endif()
set(CONTENT_DIR ${CMAKE_CURRENT_BINARY_DIR}/content)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../meta/icon.png ${CONTENT_DIR}/icon.png COPYONLY)
configure_file(${CERTIFICATES} ${CONTENT_DIR}/cacert.pem COPYONLY)
dkp_add_asset_target(${PROJECT_NAME}_content ${CONTENT_DIR})
# "... Dev" is installed beside a release (lib/include/vm/build.h).
set(BUNDLE_NAME "Tucuxi")
if(TUCUXI_DEV)
	string(APPEND BUNDLE_NAME " Dev")
endif()
wut_create_wuhb(${PROJECT_NAME}
	NAME       "${BUNDLE_NAME}"
	ICON       ${CMAKE_CURRENT_SOURCE_DIR}/../meta/icon.png
	CONTENT    ${PROJECT_NAME}_content
)

# Shown in the menu (lib/include/vm/build.h).
if(TUCUXI_VERSION)
	target_compile_definitions(${PROJECT_NAME} PRIVATE TUCUXI_VERSION="${TUCUXI_VERSION}")
endif()

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
)
