# SPDX-License-Identifier: GPL-2.0-or-later
#
# Host tests of the file manager's screens and file operations. They work in
# a temporary folder.
cmake_minimum_required(VERSION 3.16)

project(file_manager_tests C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON) # POSIX: dirent's d_type, mkdtemp

enable_testing()

# The test runner is cpu/'s.
set(RUNNER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../cpu/tests")
add_executable(file_manager_tests ${RUNNER_DIR}/test_main.c test_file_manager.c
	../source/app.c ../source/files.c)
target_include_directories(file_manager_tests PRIVATE ${RUNNER_DIR} ../source)
target_compile_options(file_manager_tests PRIVATE -Wall -Wextra -Werror)

add_test(NAME file_manager_tests COMMAND file_manager_tests)
