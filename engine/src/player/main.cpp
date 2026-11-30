// 独立播放器入口：不带任何编辑器代码，双击即可运行导出后的作品。
//
// 用法：
//   gal_player.exe                          # 读取同目录 project.gal.json
//   gal_player.exe my_story.gal.json        # 指定工程文件
//   gal_player.exe --project a.json         # 显式参数
//   gal_player.exe --dump-project out.json  # 写出内置示例工程（供导出脚本首次使用）

#include "gal/ir/ir_document.h"
#include "gal/player/player_app.h"

#include <string>

int main(int argc, char** argv) {
    std::string project_path = "project.gal.json";
    std::string dump_path;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--project" && i + 1 < argc) {
            project_path = argv[++i];
        } else if (arg == "--dump-project" && i + 1 < argc) {
            dump_path = argv[++i];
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

    gal::player::PlayerApp app;
    if (!app.initialize(project_path)) return 1;
    app.run();
    app.shutdown();
    return 0;
}
