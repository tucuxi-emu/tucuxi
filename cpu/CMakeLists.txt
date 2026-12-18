# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.16)

project(wii_cpu C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# The interpreter spends its time in cross-file calls (guest memory translation,
# FP status bookkeeping, the device tick). Interprocedural optimisation folds
# them away and is worth about 15% of the benchmark. Host builds only: the Wii U
# targets keep their own source list and toolchain flags in lib/CMakeLists.txt
# and tools/wiiuprogs.
if(NOT CMAKE_CROSSCOMPILING)
	include(CheckIPOSupported)
	check_ipo_supported(RESULT WII_IPO_SUPPORTED OUTPUT WII_IPO_ERROR)
	if(WII_IPO_SUPPORTED)
		set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
	else()
		message(STATUS "IPO unsupported: ${WII_IPO_ERROR}")
	endif()
endif()

add_library(wii_cpu STATIC
	src/memory.c
	src/dol.c
	src/ios.c
	src/nand.c
	src/nand_host.c
	src/di.c
	src/sysconf.c
	src/wpad.c
	src/bt.c
	src/bt_remote.c
	src/pqueue.c
	src/irq.c
	src/dsp.c
	src/si.c
	src/ai.c
	src/vi.c
	src/boot.c
	src/fpu_estimate.c
	src/cpu.c
	src/recomp.c
	src/recomp_emit.c
	src/recomp_mem.c
	src/recomp_names.c
)

target_include_directories(wii_cpu PUBLIC include)
target_compile_options(wii_cpu PRIVATE -Wall -Wextra -Werror)
target_link_libraries(wii_cpu PUBLIC m)


add_executable(run_guest tools/run_guest.c tools/recomp_sim.c)
target_link_libraries(run_guest PRIVATE wii_cpu)
target_compile_options(run_guest PRIVATE -Wall -Wextra -Werror)

# run_guest links gxToGx2's capture and decode layers so guest GX command
# streams are decoded on the host. The check keeps cpu/ buildable on its own.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../gxToGx2/CMakeLists.txt)
   add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../gxToGx2 ${CMAKE_CURRENT_BINARY_DIR}/gxToGx2)
   # The guest GX device lives with the VM but depends on gxToGx2.
   add_library(wii_gpu STATIC src/gpu.c)
   target_link_libraries(wii_gpu PUBLIC wii_cpu gx_to_gx2)
   target_compile_options(wii_gpu PRIVATE -Wall -Wextra -Werror)
   target_link_libraries(run_guest PRIVATE wii_gpu)
   target_compile_definitions(run_guest PRIVATE WII_HAVE_GXTOGX2=1)
endif()

enable_testing()

add_executable(wii_cpu_tests
	tests/test_main.c
	tests/test_memory.c
	tests/test_loader.c
	tests/test_ios.c
	tests/test_nand.c
	tests/test_ios_fs.c
	tests/test_ios_es.c
	tests/test_ios_stm.c
	tests/test_ios_di.c
	tests/test_wpad.c
	tests/test_bt.c
	tests/test_bt_remote.c
	tests/test_pqueue.c
	tests/test_irq.c
	tests/test_dsp.c
	tests/test_si.c
	tests/test_ai.c
	tests/test_icache.c
	tests/test_locked_cache.c
	tests/test_vi.c
	tests/test_boot.c
	tests/test_cpu.c
	tests/test_supervisor.c
	tests/test_recomp.c
	tests/test_recomp_emit.c
	tests/test_recomp_mem.c
	tests/test_recomp_exec.c
)
target_link_libraries(wii_cpu_tests PRIVATE wii_cpu)
target_include_directories(wii_cpu_tests PRIVATE tests)
target_compile_options(wii_cpu_tests PRIVATE -Wall -Wextra -Werror)

# The GX device tests need gxToGx2, like the device itself.
if(TARGET wii_gpu)
   target_sources(wii_cpu_tests PRIVATE tests/test_gpu.c)
   target_link_libraries(wii_cpu_tests PRIVATE wii_gpu)
endif()

add_test(NAME wii_cpu_tests COMMAND wii_cpu_tests)
