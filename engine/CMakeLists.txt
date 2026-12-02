cmake_minimum_required(VERSION 3.20)
project(galgame_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 源码含中文注释，必须显式指定 UTF-8，否则 MSVC 会按系统代码页解析并破坏语法
if(MSVC)
    add_compile_options(/utf-8)
endif()

# GAL_BUILD_TESTS：核心层（IR / 主题 / 命令总线 / 面板注册 / Inspector 模型）无第三方依赖，可独立构建与测试
option(GAL_BUILD_TESTS "构建核心层自动化测试" ON)
# GAL_BUILD_APP：SDL3 + Dear ImGui 编辑器外壳，需要拉取第三方依赖
option(GAL_BUILD_APP "构建 SDL3 + Dear ImGui 编辑器外壳" OFF)
# 导出玩家版时必须打开：Debug 构建依赖 VCRUNTIME140D.dll 等调试运行库，
# 普通玩家机器上没有，双击会直接报"缺少 DLL"。
option(GAL_STATIC_RUNTIME "静态链接 MSVC 运行库（导出包免装 VC++ 运行库）" OFF)
if(MSVC AND GAL_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(gal_core STATIC
    src/core/json.cpp
    src/ir/ir.cpp
    src/ir/ir_document.cpp
    src/ir/migration.cpp
    src/ir/validation.cpp
    src/ui/theme.cpp
    src/ui/ui_layout.cpp
    src/editor/core/command_bus.cpp
    src/editor/core/selection.cpp
    src/editor/core/set_field_command.cpp
    src/editor/core/scene_ops.cpp
    src/editor/core/node_commands.cpp
    src/editor/core/action_commands.cpp
    src/editor/core/character_commands.cpp
    src/editor/core/resource_commands.cpp
    src/editor/core/ui_layout_command.cpp
    src/editor/core/ui_edit_session.cpp
    src/editor/panel/panel_registry.cpp
    src/editor/ui/expression.cpp
    src/editor/ui/inspector_model.cpp
    src/game/story_runner.cpp
    src/game/save_system.cpp
    src/game/game_settings.cpp
    src/game/read_marks.cpp
    src/game/gallery_store.cpp
    src/game/resource_manager.cpp
)
target_include_directories(gal_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(gal_core PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(gal_core PRIVATE /W4 /utf-8)
else()
    target_compile_options(gal_core PRIVATE -Wall -Wextra)
endif()

if(GAL_BUILD_TESTS)
    enable_testing()
    add_executable(gal_tests tests/test_core.cpp)
    target_link_libraries(gal_tests PRIVATE gal_core)
    if(MSVC)
        target_compile_options(gal_tests PRIVATE /W4 /utf-8)
    else()
        target_compile_options(gal_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME gal_core_tests COMMAND gal_tests)

    add_executable(gal_engine_tests tests/test_engine.cpp)
    target_link_libraries(gal_engine_tests PRIVATE gal_core)
    if(MSVC)
        target_compile_options(gal_engine_tests PRIVATE /W4 /utf-8)
    else()
        target_compile_options(gal_engine_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME gal_engine_tests COMMAND gal_engine_tests)
endif()

if(GAL_BUILD_APP)
    # 依赖优先使用 third_party 下的本地副本（离线可用），缺失时再走 FetchContent
    set(GAL_THIRD_PARTY ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

    if(NOT EXISTS ${GAL_THIRD_PARTY}/sdl3/include/SDL3/SDL.h)
        include(FetchContent)
        FetchContent_Declare(sdl3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG release-3.2.0
        )
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(sdl3)
    else()
        message(STATUS "使用本地 SDL3: ${GAL_THIRD_PARTY}/sdl3")
        add_library(sdl3 STATIC IMPORTED)
        set_target_properties(sdl3 PROPERTIES
            IMPORTED_LOCATION "${GAL_THIRD_PARTY}/sdl3/lib/x64/SDL3.lib"
            INTERFACE_INCLUDE_DIRECTORIES "${GAL_THIRD_PARTY}/sdl3/include")
        # SDL3.lib 是导入库，运行时必须要 DLL 在旁边。以前这一步是手工拷的，
        # 结果新建的构建目录（尤其 build-release）里没有 SDL3.dll，exe 双击直接报错。
        set(GAL_SDL3_DLL "${GAL_THIRD_PARTY}/sdl3/lib/x64/SDL3.dll")
    endif()

    if(NOT EXISTS ${GAL_THIRD_PARTY}/imgui/imgui.h)
        include(FetchContent)
        # docking 功能只在 docking 分支，release tag 不含 DockBuilder
        FetchContent_Declare(imgui
            GIT_REPOSITORY https://github.com/ocornut/imgui
            GIT_TAG docking
        )
        FetchContent_MakeAvailable(imgui)
        set(IMGUI_DIR ${imgui_SOURCE_DIR})
    else()
        message(STATUS "使用本地 ImGui: ${GAL_THIRD_PARTY}/imgui")
        set(IMGUI_DIR ${GAL_THIRD_PARTY}/imgui)
    endif()

    set(IMGUI_SOURCES
        ${IMGUI_DIR}/imgui.cpp
        ${IMGUI_DIR}/imgui_draw.cpp
        ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp
        ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
        ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    )
    # ImGui 1.93 起内部实现并入 imgui.cpp，旧版本仍需单独编译 imgui_internal.cpp
    if(EXISTS ${IMGUI_DIR}/imgui_internal.cpp)
        list(APPEND IMGUI_SOURCES ${IMGUI_DIR}/imgui_internal.cpp)
    endif()

    add_library(gal_imgui STATIC ${IMGUI_SOURCES})
    target_include_directories(gal_imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends ${IMGUI_DIR}/misc/cpp)
    target_link_libraries(gal_imgui PUBLIC sdl3)

    # 运行时与播放器共用：不含任何编辑器面板
    set(GAL_RUNTIME_SOURCES
        src/game/runtime_stage.cpp
        src/game/audio_bus.cpp
        src/game/window_mode.cpp
        src/game/texture_manager.cpp
        src/game/save_overlay.cpp
        src/game/game_draw.cpp
        src/game/game_page.cpp
        src/game/record_page.cpp
        src/game/gallery_page.cpp
        src/game/game_ui.cpp
        src/game/ui_kit.cpp
        src/game/title_screen.cpp
    )
    # 两端共用的 UI 基础设施：窗口宿主、字体加载、主题映射
    set(GAL_UI_BASE_SOURCES
        src/ui_imgui/sdl_imgui_host.cpp
        src/ui_imgui/font_manager.cpp
        src/ui_imgui/theme_manager.cpp
    )

    # 把 SDL3.dll 拷到可执行文件旁边：没有它 exe 根本无法启动，
    # 而「谁负责拷」这件事以前没人管，只在装过 Visual Studio、从 IDE 里跑时才不暴露。
    function(gal_copy_runtime_dlls target)
        if(WIN32 AND GAL_SDL3_DLL AND EXISTS "${GAL_SDL3_DLL}")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${GAL_SDL3_DLL}" "$<TARGET_FILE_DIR:${target}>"
                COMMENT "复制 SDL3.dll 到 $<TARGET_FILE_DIR:${target}>")
        endif()
    endfunction()

    # ---- Windows 版本信息 + 图标资源（.rc）----
    # 版本号单一真相源是顶部的 project(... VERSION 0.1.0)，即 PROJECT_VERSION。
    # 这里用 configure_file 把它注入 .rc，避免 .rc 里再硬编码一份版本号导致两处不一致。
    # .ico 由 tools/gen_app_icon.py 从 assets 立绘生成，提交在 resources/app.ico。
    # 模板与生成的 .rc 全为纯 ASCII，规避 rc.exe 在中文 Windows 上的代码页问题。
    set(GAL_APP_RC_IN "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc.in")
    set(GAL_APP_ICON  "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.ico")

    if(WIN32 AND EXISTS "${GAL_APP_RC_IN}" AND EXISTS "${GAL_APP_ICON}")
        # target:      目标名（gal_player / gal_editor），同时用作 InternalName
        # description: FileDescription，右键属性→详细信息里显示的那一行
        function(gal_add_app_rc target description)
            set(GAL_RC_TARGET        "${target}")
            set(GAL_RC_VERSION       "${PROJECT_VERSION}")
            # VERSIONINFO 的 FILEVERSION/PRODUCTVERSION 必须是「逗号分隔的四个整数」，
            # 所以把 0.1.0 拆开补成 0,1,0,0。
            set(_v ${PROJECT_VERSION})
            string(REGEX REPLACE "[.]" "," GAL_RC_VERSION_CSV "${_v}.0")
            set(GAL_RC_COMPANY_NAME  "galgame_engine")
            set(GAL_RC_PRODUCT_NAME  "galgame_engine")
            set(GAL_RC_FILE_DESCRIPTION "${description}")
            set(GAL_RC_COPYRIGHT     "Copyright (C) 2026")
            set(GAL_RC_ORIG_FILENAME "${target}.exe")
            # rc.exe 会把字符串里的反斜杠当转义（\r、\a 被吃掉），所以这里必须用正斜杠；
            # rc.exe 接受正斜杠路径。
            set(GAL_RC_ICON_PATH "${GAL_APP_ICON}")
            set(_rc "${CMAKE_CURRENT_BINARY_DIR}/${target}_app.rc")
            configure_file("${GAL_APP_RC_IN}" "${_rc}" @ONLY)
            target_sources(${target} PRIVATE "${_rc}")
        endfunction()
    else()
        # 非 Windows 或缺资源文件时跳过：.rc / .ico 仅对 MSVC 有意义，其它平台忽略。
        function(gal_add_app_rc target description)
        endfunction()
    endif()

    add_executable(gal_editor
        src/editor/app/editor_app.cpp
        src/editor/app/main.cpp
        src/editor/app/preview_panel.cpp
        src/editor/ui_imgui/widgets.cpp
        src/editor/ui_imgui/widgets_asset.cpp
        src/editor/ui_imgui/dock_host.cpp
        src/editor/ui_imgui/inspector_panel.cpp
        src/editor/ui_imgui/canvas_panel.cpp
        src/editor/ui_imgui/asset_browser_panel.cpp
        src/editor/ui_imgui/validation_panel.cpp
        src/editor/ui_imgui/node_graph_panel.cpp
        src/editor/ui_imgui/dialogue_editor_panel.cpp
        src/editor/ui_imgui/character_panel.cpp
        src/editor/ui_imgui/ui_designer_panel.cpp
        src/ui/text_engine.cpp
        ${GAL_UI_BASE_SOURCES}
        ${GAL_RUNTIME_SOURCES}
    )
    # stb_image.h / dr_mp3.h 单头文件解码库
    target_include_directories(gal_editor PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party
        ${CMAKE_CURRENT_SOURCE_DIR}/poc/common)  # min_png.h：编辑器截图冒烟存 PNG 用（header-only 零依赖）
    target_link_libraries(gal_editor PRIVATE gal_core gal_imgui sdl3)
    if(WIN32)
        # opengl32: GL 渲染；ole32: 导出向导用 ShellExecuteExW 打开产物目录（需 COM）
        target_link_libraries(gal_editor PRIVATE opengl32 ole32)
    endif()
    gal_copy_runtime_dlls(gal_editor)
    gal_add_app_rc(gal_editor "Galgame Editor")

    # 独立播放器（导出用）：只带运行时 + 最小 UI，不含编辑器面板与节点图。
    # 这样导出包不会泄露剧情结构，包体也更小。
    add_executable(gal_player
        src/player/main.cpp
        src/player/player_app.cpp
        ${GAL_UI_BASE_SOURCES}
        ${GAL_RUNTIME_SOURCES}
    )
    target_include_directories(gal_player PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party
        ${CMAKE_CURRENT_SOURCE_DIR}/poc/common)  # min_png.h：--screenshot 落盘 PNG 用（header-only 零依赖）
    target_link_libraries(gal_player PRIVATE gal_core gal_imgui sdl3)
    if(WIN32)
        target_link_libraries(gal_player PRIVATE opengl32)
    endif()
    gal_copy_runtime_dlls(gal_player)
    gal_add_app_rc(gal_player "Galgame Player")
endif()
