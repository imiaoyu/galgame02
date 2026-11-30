# =============================================================================
# A-02 阶段 0 spike：C++ 编译期 codegen 可行性验证
#
# 这是一个「独立 CMake 工程」，可以脱离主工程单独配置构建：
#     cmake -S poc/ir_codegen_spike -B poc/ir_codegen_spike/build_poc
#     cmake --build poc/ir_codegen_spike/build_poc
#
# 它复用主工程的 gal::core::Json（include/gal/core/json.h + src/core/json.cpp），
# 但只「读」这两个文件，绝不修改主工程任何源码或 CMakeLists。
# =============================================================================

# 独立工程时给个自己的 project()；被主工程 add_subdirectory 引入时跳过
if(NOT DEFINED PROJECT_NAME)
    cmake_minimum_required(VERSION 3.20)
    project(poc_ir_codegen LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # 源码含中文注释，MSVC 必须显式 /utf-8，否则按系统代码页解析会破坏语法
    add_compile_options(/utf-8)
endif()

# 主工程根目录（本文件位于 <root>/poc/ir_codegen_spike/）
set(GAL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

add_executable(poc_ir_codegen
    spike.cpp
    # 直接把主工程的 json 实现编进来，避免依赖主工程是否已经 build 出 gal_core.lib
    "${GAL_ROOT}/src/core/json.cpp"
)
target_include_directories(poc_ir_codegen PRIVATE "${GAL_ROOT}/include")

if(MSVC)
    target_compile_options(poc_ir_codegen PRIVATE /W4 /utf-8)
else()
    target_compile_options(poc_ir_codegen PRIVATE -Wall -Wextra)
endif()

# 可选：故意触发 static_assert 坏定义，验证报错可读（见 README.md）
# cmake -S ... -B ... -DSPIKE_TRIGGER_STATIC_ASSERT=ON
option(SPIKE_TRIGGER_STATIC_ASSERT "编译期故意触发两条 static_assert 失败" OFF)
if(SPIKE_TRIGGER_STATIC_ASSERT)
    target_compile_definitions(poc_ir_codegen PRIVATE SPIKE_TRIGGER_STATIC_ASSERT)
endif()
