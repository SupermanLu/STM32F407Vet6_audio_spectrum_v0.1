cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME Music-v0.1)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
    ${CMAKE_CURRENT_SOURCE_DIR}/Core/Src/audio.c
    ${CMAKE_CURRENT_SOURCE_DIR}/Core/Src/scope.c
    ${CMAKE_CURRENT_SOURCE_DIR}/Core/Src/speaker.c
    ${CMAKE_CURRENT_SOURCE_DIR}/BSP/LCD/lcd.c
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
    ${CMAKE_CURRENT_SOURCE_DIR}/BSP/LCD
)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
)

# ---------------------------------------------------------------------------
# CMSIS-DSP（音频 FFT / 音高检测）
# 只编译用到的函数；ARM_DSP_CONFIG_TABLES + ARM_FFT_ALLOW_TABLES 配合下面的
# 尺寸宏，使 arm_common_tables.c 只生成 f32 16~2048 点的旋转因子/位反转表，
# 否则默认会把所有表都编进来，白占几百 KB Flash（F407VGT6 共 1MB）。
# 后续若改 FFT_SIZE，同步增删对应的 ARM_TABLE_*_F32_xxx 宏。
# ---------------------------------------------------------------------------
set(DSP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Drivers/CMSIS/DSP)

add_library(cmsis_dsp STATIC
    ${DSP_DIR}/Source/BasicMathFunctions/arm_mult_f32.c
    ${DSP_DIR}/Source/BasicMathFunctions/arm_offset_f32.c
    ${DSP_DIR}/Source/ComplexMathFunctions/arm_cmplx_mag_f32.c
    ${DSP_DIR}/Source/StatisticsFunctions/arm_max_f32.c
    ${DSP_DIR}/Source/StatisticsFunctions/arm_mean_f32.c
    ${DSP_DIR}/Source/StatisticsFunctions/arm_rms_f32.c
    ${DSP_DIR}/Source/TransformFunctions/arm_bitreversal.c
    ${DSP_DIR}/Source/TransformFunctions/arm_bitreversal2.c
    ${DSP_DIR}/Source/TransformFunctions/arm_cfft_f32.c
    ${DSP_DIR}/Source/TransformFunctions/arm_cfft_init_f32.c
    ${DSP_DIR}/Source/TransformFunctions/arm_cfft_radix8_f32.c
    ${DSP_DIR}/Source/TransformFunctions/arm_rfft_fast_f32.c
    ${DSP_DIR}/Source/TransformFunctions/arm_rfft_fast_init_f32.c
    ${DSP_DIR}/Source/CommonTables/arm_common_tables.c
    ${DSP_DIR}/Source/CommonTables/arm_const_structs.c
)

target_include_directories(cmsis_dsp PUBLIC
    ${DSP_DIR}/Include
    ${DSP_DIR}/Include/dsp
    ${DSP_DIR}/PrivateInclude
    ${CMAKE_CURRENT_SOURCE_DIR}/Drivers/CMSIS/Include
)

target_compile_definitions(cmsis_dsp PRIVATE
    ARM_DSP_CONFIG_TABLES
    ARM_FFT_ALLOW_TABLES
    # cfft/位反转表（f32，16~2048 点）
    ARM_TABLE_TWIDDLECOEF_F32_16
    ARM_TABLE_TWIDDLECOEF_F32_32
    ARM_TABLE_TWIDDLECOEF_F32_64
    ARM_TABLE_TWIDDLECOEF_F32_128
    ARM_TABLE_TWIDDLECOEF_F32_256
    ARM_TABLE_TWIDDLECOEF_F32_512
    ARM_TABLE_TWIDDLECOEF_F32_1024
    ARM_TABLE_TWIDDLECOEF_F32_2048
    ARM_TABLE_BITREVIDX_FXT_16
    ARM_TABLE_BITREVIDX_FXT_32
    ARM_TABLE_BITREVIDX_FXT_64
    ARM_TABLE_BITREVIDX_FXT_128
    ARM_TABLE_BITREVIDX_FXT_256
    ARM_TABLE_BITREVIDX_FXT_512
    ARM_TABLE_BITREVIDX_FXT_1024
    ARM_TABLE_BITREVIDX_FXT_2048
    ARM_TABLE_BITREVIDX_FLT_16
    ARM_TABLE_BITREVIDX_FLT_32
    ARM_TABLE_BITREVIDX_FLT_64
    ARM_TABLE_BITREVIDX_FLT_128
    ARM_TABLE_BITREVIDX_FLT_256
    ARM_TABLE_BITREVIDX_FLT_512
    ARM_TABLE_BITREVIDX_FLT_1024
    ARM_TABLE_BITREVIDX_FLT_2048
    # rfft 附加旋转因子表（rfft N 点对应 cfft N/2 点）
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_32
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_64
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_128
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_256
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_512
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_1024
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_2048
    ARM_TABLE_TWIDDLECOEF_RFFT_F32_4096
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx
    cmsis_dsp

    # Add user defined libraries
)
