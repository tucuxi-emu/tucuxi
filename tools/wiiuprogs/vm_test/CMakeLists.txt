cmake_minimum_required(VERSION 3.13)

project(vm_test LANGUAGES C)

if(NOT DEFINED CPU_DIR)
	set(CPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../cpu")
endif()

add_executable(${PROJECT_NAME}
	source/main.c
	source/wpad_wiiu.c
	${CPU_DIR}/src/boot.c
	${CPU_DIR}/src/cpu.c
	${CPU_DIR}/src/dol.c
	${CPU_DIR}/src/ios.c
	${CPU_DIR}/src/bt.c
	${CPU_DIR}/src/wpad.c
	${CPU_DIR}/src/irq.c
	${CPU_DIR}/src/dsp.c
	${CPU_DIR}/src/memory.c
)

target_include_directories(${PROJECT_NAME} PRIVATE
	${CPU_DIR}/include
)

wut_create_rpx(${PROJECT_NAME})
dkp_target_generate_symbol_list(${PROJECT_NAME})

wut_create_wuhb(${PROJECT_NAME}
	NAME       "${PROJECT_NAME}"
)

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
)
