// 独立播放器入口：不带任何编辑器代码，双击即可运行导出后的作品。
//
// 用法：
//   gal_player.exe                          # 读取同目录 project.gal.json
//   gal_player.exe my_story.gal.json        # 指定工程文件
//   gal_player.exe --project a.json         # 显式参数
//   gal_player.exe --dump-project out.json  # 写出内置示例工程（供导出脚本首次使用）
//   gal_player.exe --dump-template out.json # 写出多结局模板工程（导出验证/模板分发）
// 验证/截图用（不传时行为与之前完全一致）：
//   gal_player.exe --scene main             # 跳到指定场景 id（不用从第一幕点）
//   gal_player.exe --goto node_01           # 进游戏后跳到指定节点
//   gal_player.exe --no-title               # 跳过标题门直接进游戏
//   gal_player.exe --screenshot out.png     # 进游戏后渲染一帧存 PNG 即退出（无需鼠标，
//                                           # 供沙箱/CI 视觉冒烟；配 GAL_SNOW=1 等看特效）
//   gal_player.exe --screenshot out.png --screenshot-warmup 1.5
//                                           # 演出时钟推进到 1.5s（雪/雨铺开后）再抓，
//                                           # 首帧大部分粒子尚未出生，雪很少看不出观感

#include "gal/ir/ir_document.h"
#include "gal/player/player_app.h"

#include <cstdio>
#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    std::string project_path = "project.gal.json";
    std::string dump_path;
    std::string scene_arg;   // --scene <id>：跳到指定场景
    std::string goto_arg;    // --goto <node_id>：进游戏后跳到指定节点
    std::string screenshot_arg; // --screenshot <path>：进游戏后渲染一帧存 PNG 即退出
    float screenshot_warmup = 0.0f; // --screenshot-warmup <sec>：演出时钟推进到该值后再抓
    bool no_title = false;   // --no-title：跳过标题门直接进游戏
    std::string dump_template; // --dump-template <path>：把多结局模板存成工程 JSON
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--project" && i + 1 < argc) {
            project_path = argv[++i];
        } else if (arg == "--dump-project" && i + 1 < argc) {
            dump_path = argv[++i];
        } else if (arg == "--dump-template" && i + 1 < argc) {
            dump_template = argv[++i];
        } else if (arg == "--scene" && i + 1 < argc) {
            scene_arg = argv[++i];
        } else if (arg == "--goto" && i + 1 < argc) {
            goto_arg = argv[++i];
        } else if (arg == "--screenshot" && i + 1 < argc) {
            screenshot_arg = argv[++i];
        } else if (arg == "--screenshot-warmup" && i + 1 < argc) {
            screenshot_warmup = static_cast<float>(std::atof(argv[++i]));
        } else if (arg == "--no-title") {
            no_title = true;
        } else if (!arg.empty() && arg[0] != '-') {
            project_path = arg;
        }
    }

    // 导出脚本在没有工程文件时用它生成示例，避免"必须先用编辑器手动保存"这一前置步骤。
    if (!dump_path.empty()) {
        std::string error;
        if (!gal::ir::project_save(gal::ir::make_sample_project(), dump_path, &error)) {
            return 1;
        }
        return 0;
    }
    // --dump-template：把多结局模板存成工程 JSON。供导出验证 / 模板分发使用——
    // 不依赖编辑器手动保存，命令行就能拿到一份能跑的模板工程。
    if (!dump_template.empty()) {
        std::string error;
        std::fprintf(stderr, "[diag] dump-template: before project_save: %s\n",
                     dump_template.c_str());
        std::fflush(stderr);
        if (!gal::ir::project_save(gal::ir::make_multi_ending_template(),
                                   dump_template, &error)) {
            std::fprintf(stderr, "dump-template 失败: %s\n", error.c_str());
            return 1;
        }
        std::fprintf(stderr, "[diag] dump-template: project_save OK, returning 0\n");
        std::fflush(stderr);
        return 0;
    }

    gal::player::PlayerApp app;
    if (!app.initialize(project_path)) return 1;
    // 验证/截图跳转：只在命令行显式传了对应参数时才执行，否则默认行为不变。
    // 顺序：--scene 跳场景 -> --goto 跳节点。两者都会在尚未开局时自行 new_game()
    // （等价于点「开始新游戏」，复用 GAL_AUTOSTART 的入口），因此无需单独的
    // --no-title 分支；沙箱无法注入鼠标时用它跳过标题门。--no-title 单独使用时
    // 也直接进游戏。
    if (no_title && scene_arg.empty() && goto_arg.empty()) {
        app.start_without_title(); // 仅 --no-title：跳过标题门直接进游戏
    }
    if (!scene_arg.empty() && !app.jump_to_scene(scene_arg)) return 1;
    if (!goto_arg.empty() && !app.goto_node(goto_arg)) return 1;
    // --screenshot：进游戏后首个渲染帧落盘即退出（request_screenshot 挂 post_render_hook，
    // capture_frame_png 在 swap 前读 framebuffer 存 PNG，run() 据此 break）。配合 GAL_SNOW=1 /
    // GAL_RAIN=1 等环境变量，可在沙箱无鼠标时拿到含特效的真机画面。--screenshot-warmup 让
    // 演出时钟先推进到指定秒数再抓（雪/雨铺开后），否则首帧大部分粒子尚未出生、雪很少。
    if (!screenshot_arg.empty()) app.request_screenshot(screenshot_arg, screenshot_warmup);
    app.run();
    app.shutdown();
    return 0;
}
