# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.16)

project(wii_cpu C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(wii_cpu STATIC
	src/memory.c
	src/dol.c
	src/ios.c
	src/net.c
	src/nand.c
	src/nand_host.c
	src/nand_image.c
	src/sd.c
	src/sd_rules.c
	src/homebrew.c
	src/title.c
	src/channel_icon.c
	src/crypto.c
	src/wad.c
	src/disc.c
	src/disc_boot.c
	src/disc_scan.c
	src/drive.c
	src/drive_files.c
	third_party/fatfs/ff.c
	third_party/fatfs/ffunicode.c
	src/session.c
	src/di.c
	src/sysconf.c
	src/wpad.c
	src/pad_map.c
	src/config.c
	src/bt.c
	src/bt_remote.c
	src/pqueue.c
	src/irq.c
	src/dsp.c
	src/ax.c
	src/dsp_mixer.c
	src/audio_ring.c
	src/audio_stretch.c
	src/si.c
	src/ai.c
	src/vi.c
	src/boot.c
	src/fpu_estimate.c
	src/cpu.c
	src/code_map.c
	src/recomp.c
	src/recomp_emit.c
	src/recomp_mem.c
	src/recomp_names.c
	src/profile.c
	src/pace.c
)

target_include_directories(wii_cpu PUBLIC include)
target_compile_options(wii_cpu PRIVATE -Wall -Wextra -Werror)
# Not our code: its warnings are not ours to fix.
set_source_files_properties(third_party/fatfs/ff.c third_party/fatfs/ffunicode.c
	PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(wii_cpu PUBLIC m)


# Look into the guest's NAND, and copy between a folder and a NAND file.
add_executable(nand_tool tools/nand_tool.c)
target_include_directories(nand_tool PRIVATE src)
target_link_libraries(nand_tool PRIVATE wii_cpu)
target_compile_options(nand_tool PRIVATE -Wall -Wextra -Werror)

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
   # WII_GX_THREAD=1 decodes on a pthread worker (ADR 0016).
   find_package(Threads REQUIRED)
   target_sources(run_guest PRIVATE tools/gx_thread.c)
   target_link_libraries(run_guest PRIVATE wii_gpu Threads::Threads)
   target_compile_definitions(run_guest PRIVATE WII_HAVE_GXTOGX2=1)
endif()

enable_testing()

add_executable(wii_cpu_tests
	tests/test_main.c
	tests/test_memory.c
	tests/test_loader.c
	tests/test_ios.c
	tests/test_ios_net.c
	tests/test_nand.c
	tests/test_nand_image.c
	tests/test_sd.c
	tests/test_sd_rules.c
	tests/test_homebrew.c
	tests/test_title.c
	tests/test_channel_icon.c
	tests/test_wad.c
	tests/test_disc.c
	tests/test_drive.c
	tests/test_drive_files.c
	tests/disc_test.c
	tests/encrypt_test.c
	tests/test_session.c
	tests/test_ios_fs.c
	tests/test_ios_es.c
	tests/test_ios_stm.c
	tests/test_ios_di.c
	tests/test_wpad.c
	tests/test_pad_map.c
	tests/test_config.c
	tests/test_bt.c
	tests/test_bt_remote.c
	tests/test_pqueue.c
	tests/test_irq.c
	tests/test_dsp.c
	tests/test_dsp_mixer.c
	tests/test_audio_ring.c
	tests/test_audio_stretch.c
	tests/test_si.c
	tests/test_ai.c
	tests/test_icache.c
	tests/test_locked_cache.c
	tests/test_vi.c
	tests/test_tick_gate.c
	tests/test_boot.c
	tests/test_cpu.c
	tests/test_supervisor.c
	tests/test_recomp.c
	tests/test_recomp_emit.c
	tests/test_recomp_mem.c
	tests/test_profile.c
	tests/test_pace.c
	tests/test_recomp_exec.c
)
target_link_libraries(wii_cpu_tests PRIVATE wii_cpu)
target_include_directories(wii_cpu_tests PRIVATE tests)
target_compile_options(wii_cpu_tests PRIVATE -Wall -Wextra -Werror)

# The GX device tests need gxToGx2, like the device itself.
if(TARGET wii_gpu)
   target_sources(wii_cpu_tests PRIVATE tests/test_gpu.c tests/test_gpu_async.c
      tools/gx_thread.c)
   target_include_directories(wii_cpu_tests PRIVATE tools)
   target_link_libraries(wii_cpu_tests PRIVATE wii_gpu Threads::Threads)
endif()

add_test(NAME wii_cpu_tests COMMAND wii_cpu_tests)
