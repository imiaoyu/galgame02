#include "gal/editor/app/editor_app.h"

int main(int argc, char** argv) {
    // 向后兼容：argv[1] 仍是窗口标题；新增 argv[2] 为要打开的真实工程 .gal.json 路径。
    //   gal_editor                          -> 标题默认，加载示例工程兜底
    //   gal_editor "我的编辑器"              -> 自定义标题
    //   gal_editor "我的编辑器" path/x.gal.json -> 直接打开真实工程（开发面板可编辑真实文件）
    const char* title = "Galgame Editor";
    const char* project_path = nullptr;
    if (argc > 1 && argv[1][0] != '\0') title = argv[1];
    if (argc > 2 && argv[2][0] != '\0') project_path = argv[2];

    gal::editor::app::EditorApp app;
    if (project_path != nullptr) {
        // 走带路径的构造：启动即加载真实工程（失败则回退示例工程，不让编辑器空白）
        if (!app.initialize(title, project_path)) return 1;
    } else if (!app.initialize(title)) {
        return 1;
    }
    app.run();
    app.shutdown();
    return 0;
}
