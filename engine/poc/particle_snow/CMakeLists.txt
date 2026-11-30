# =============================================================================
# 确定性下雪粒子 PoC：独立 CMake 工程，可脱离主工程单独构建
#     cmake -S engine/poc/particle_snow -B engine/poc/particle_snow/build
#     cmake --build engine/poc/particle_snow/build --config Release
# 只依赖 C++ 标准库（自带最小 PNG 编码器），不碰主工程任何文件。
# =============================================================================
if(NOT DEFINED PROJECT_NAME)
    cmake_minimum_required(VERSION 3.20)
    project(poc_particle_snow LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8)
endif()

add_executable(poc_particle_snow snow.cpp)

if(MSVC)
    target_compile_options(poc_particle_snow PRIVATE /W4 /utf-8)
else()
    target_compile_options(poc_particle_snow PRIVATE -Wall -Wextra)
endif()

# 把 PNG 输出落到本目录，便于直接打开查看
set_target_properties(poc_particle_snow PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")