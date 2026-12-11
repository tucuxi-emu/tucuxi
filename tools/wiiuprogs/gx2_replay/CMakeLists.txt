cmake_minimum_required(VERSION 3.13)

project(gx2_replay LANGUAGES C CXX ASM)
add_executable(${PROJECT_NAME})
wut_create_rpx(${PROJECT_NAME})

dkp_add_asset_target(${PROJECT_NAME}_content content)
dkp_track_assets(${PROJECT_NAME}_content FILES
	pos_col_shader.gsh
	triangle.gxp
)

dkp_target_generate_symbol_list(${PROJECT_NAME})

wut_create_wuhb(${PROJECT_NAME}
	NAME       "${PROJECT_NAME}"
	CONTENT    ${PROJECT_NAME}_content
)

target_include_directories(${PROJECT_NAME} PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}/../../../gxToGx2/include"
)

target_compile_options(${PROJECT_NAME} PRIVATE
	-Wall
	$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
)

target_sources(${PROJECT_NAME} PRIVATE
	source/main.c
	../../../gxToGx2/src/draw/packet.c
)
