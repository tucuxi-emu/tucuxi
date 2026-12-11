cmake_minimum_required(VERSION 3.16)

project(wii_cpu C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(wii_cpu STATIC
	src/memory.c
	src/dol.c
	src/ios.c
	src/pqueue.c
	src/irq.c
	src/dsp.c
	src/boot.c
	src/cpu.c
)

target_include_directories(wii_cpu PUBLIC include)
target_compile_options(wii_cpu PRIVATE -Wall -Wextra -Werror)

add_executable(run_guest tools/run_guest.c)
target_link_libraries(run_guest PRIVATE wii_cpu)
target_compile_options(run_guest PRIVATE -Wall -Wextra -Werror)

enable_testing()

add_executable(wii_cpu_tests
	tests/test_main.c
	tests/test_memory.c
	tests/test_loader.c
	tests/test_ios.c
	tests/test_pqueue.c
	tests/test_irq.c
	tests/test_dsp.c
	tests/test_boot.c
	tests/test_cpu.c
	tests/test_supervisor.c
)
target_link_libraries(wii_cpu_tests PRIVATE wii_cpu)
target_include_directories(wii_cpu_tests PRIVATE tests)
target_compile_options(wii_cpu_tests PRIVATE -Wall -Wextra -Werror)

add_test(NAME wii_cpu_tests COMMAND wii_cpu_tests)
