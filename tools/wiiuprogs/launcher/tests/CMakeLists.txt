# SPDX-License-Identifier: GPL-2.0-or-later
#
# Host tests and preview of the launcher's menu. The menu and lib/'s canvas
# are portable, so they run here as they do on the Wii U.
cmake_minimum_required(VERSION 3.16)

project(launcher_tests C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../lib")
set(CPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../cpu")

add_library(menu_host STATIC
	../source/compat.c
	../source/menu.c
	../source/menu_draw.c
	${LIB_DIR}/source/canvas.c
	${LIB_DIR}/source/font.c
	${LIB_DIR}/source/overlay.c
	${CPU_DIR}/src/config.c
	${CPU_DIR}/src/pad_map.c
)
target_include_directories(menu_host PUBLIC ${LIB_DIR}/include ${CPU_DIR}/include)
target_compile_options(menu_host PRIVATE -Wall -Wextra -Werror)
target_link_libraries(menu_host PUBLIC m)

enable_testing()

# The test runner is cpu/'s.
set(RUNNER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../cpu/tests")
add_executable(launcher_tests ${RUNNER_DIR}/test_main.c test_compat.c test_menu.c test_canvas.c
	test_overlay.c)
target_include_directories(launcher_tests PRIVATE ${RUNNER_DIR})
target_link_libraries(launcher_tests PRIVATE menu_host)
target_compile_options(launcher_tests PRIVATE -Wall -Wextra -Werror)

# Icons and fonts need libpng and FreeType. The Wii U build always has them;
# a host without them runs the other tests.
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(PNG QUIET IMPORTED_TARGET libpng)
	pkg_check_modules(FREETYPE QUIET IMPORTED_TARGET freetype2)
endif()
if(TARGET PkgConfig::PNG)
	target_sources(launcher_tests PRIVATE test_png.c ${LIB_DIR}/source/png.c)
	target_link_libraries(launcher_tests PRIVATE PkgConfig::PNG)
else()
	message(WARNING "libpng not found: the icon tests are left out")
endif()
if(TARGET PkgConfig::PNG AND TARGET PkgConfig::FREETYPE)
	add_executable(menu_preview preview.c ${LIB_DIR}/source/png.c ${LIB_DIR}/source/ttf.c)
	target_link_libraries(menu_preview PRIVATE menu_host PkgConfig::PNG PkgConfig::FREETYPE)
	target_compile_options(menu_preview PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME launcher_tests COMMAND launcher_tests)
