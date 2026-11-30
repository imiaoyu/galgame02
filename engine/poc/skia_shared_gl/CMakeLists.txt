# C-01 PoC：ImGui(OpenGL3) + Skia Ganesh 共享同一 GL Context
#
# 独立目标，**不接入主构建**（顶层 CMakeLists.txt 不引用本目录）。
# 主工程一行不改；本目录失败不影响 gal_core / gal_editor / gal_player / gal_tests。
#
# ── Skia 从哪来 ─────────────────────────────────────────────
# 本环境没有系统 Skia、没有 vcpkg/pkg-config，联网无法走官方
# depot_tools + gclient sync（chromium.googlesource.com 被阻断）。
# 因此需要一个**已编译好**的 Skia：设置 SKIA_DIR 指向它，布局为
#   ${SKIA_DIR}/include/...        (含 include/gpu/ganesh/...)
#   ${SKIA_DIR}/lib/skia.lib       (或 libskia.a)
# 给了 SKIA_DIR 就启用 GAL_POC_HAVE_SKIA，完整验证 Q1-Q4；
# 不给则只编译 ImGui 跑帧（证明 PoC 外壳本身 OK，Skia 路径未编译）。
#
# ── 怎么单独构建 ─────────────────────────────────────────────
#   cmake -S engine/poc/skia_shared_gl -B engine/build-poc -G Ninja ^
#         -DCMAKE_BUILD_TYPE=Debug -DSKIA_DIR=G:/third_party/skia/out/Static
#   cmake --build engine/build-poc
# SDL3 / ImGui 复用主工程 third_party/ 下的本地副本（离线可用）。

cmake_minimum_required(VERSION 3.20)
project(poc_skia_shared_gl LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    add_compile_options(/utf-8)
endif()

# ── SDL3：复用主工程本地副本 ────────────────────────────────
set(GAL_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party")
if(NOT EXISTS "${GAL_THIRD_PARTY}/sdl3/include/SDL3/SDL.h")
    message(FATAL_ERROR "找不到本地 SDL3：${GAL_THIRD_PARTY}/sdl3")
endif()
add_library(poc_sdl3 STATIC IMPORTED)
set_target_properties(poc_sdl3 PROPERTIES
    IMPORTED_LOCATION "${GAL_THIRD_PARTY}/sdl3/lib/x64/SDL3.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${GAL_THIRD_PARTY}/sdl3/include")
set(POC_SDL3_DLL "${GAL_THIRD_PARTY}/sdl3/lib/x64/SDL3.dll")

# ── ImGui：复用主工程本地副本，只编 OpenGL3 后端 ─────────────
if(NOT EXISTS "${GAL_THIRD_PARTY}/imgui/imgui.h")
    message(FATAL_ERROR "找不到本地 ImGui：${GAL_THIRD_PARTY}/imgui")
endif()
set(IMGUI_DIR "${GAL_THIRD_PARTY}/imgui")
add_library(poc_imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(poc_imgui PUBLIC
    ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(poc_imgui PUBLIC poc_sdl3)

# ── Skia：可选 ───────────────────────────────────────────────
set(POC_HAVE_SKIA OFF)
if(SKIA_DIR)
    if(NOT EXISTS "${SKIA_DIR}/include/core/SkCanvas.h")
        message(FATAL_ERROR "SKIA_DIR 下找不到 include/core/SkCanvas.h：${SKIA_DIR}")
    endif()
    # 找 skia 静态库（Windows .lib / 其它 .a）
    find_library(POC_SKIA_LIB NAMES skia libskia
        PATHS "${SKIA_DIR}" "${SKIA_DIR}/lib" "${SKIA_DIR}/out/Static"
        NO_DEFAULT_PATH)
    if(NOT POC_SKIA_LIB)
        message(FATAL_ERROR "SKIA_DIR 下找不到 skia.lib/libskia.a：${SKIA_DIR}")
    endif()
    set(POC_HAVE_SKIA ON)
    message(STATUS "PoC 启用 Skia: ${POC_SKIA_LIB}")
else()
    message(STATUS "未设 SKIA_DIR：只编译 ImGui 外壳，Skia 路径不编译（见 README）")
endif()

add_executable(poc_skia main.cpp)
target_link_libraries(poc_skia PRIVATE poc_imgui poc_sdl3)
if(WIN32)
    target_link_libraries(poc_skia PRIVATE opengl32)
endif()
if(POC_HAVE_SKIA)
    target_compile_definitions(poc_skia PRIVATE GAL_POC_HAVE_SKIA=1)
    target_include_directories(poc_skia PRIVATE "${SKIA_DIR}")
    target_link_libraries(poc_skia PRIVATE ${POC_SKIA_LIB})
endif()

# 拷 SDL3.dll，否则 exe 双击启动就报缺 DLL
if(WIN32 AND EXISTS "${POC_SDL3_DLL}")
    add_custom_command(TARGET poc_skia POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${POC_SDL3_DLL}" "$<TARGET_FILE_DIR:poc_skia>"
        COMMENT "复制 SDL3.dll 到 poc_skia 输出目录")
endif()
