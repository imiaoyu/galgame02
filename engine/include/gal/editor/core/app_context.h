#pragma once

#include "gal/editor/core/command_bus.h"
#include "gal/editor/core/selection.h"
#include "gal/ir/field_meta.h"
#include "gal/ui/theme.h"

#include <cstdint>

#include <string>

namespace gal::editor::core {

// 面板层可见的全部全局服务。刻意不包含任何第三方 UI 头文件，
// 这样核心层可以脱离 ImGui / SDL3 单独编译与测试。
struct AppContext {
    gal::ir::MetaRegistry meta;
    gal::ui::Theme theme;
    CommandBus commands;
    SelectionModel selection;
    // 当前正在编辑的场景 id。IR 支持多场景，UI 需要明确"现在编辑哪一个"，
    // 否则节点图/剧情编辑/预览会各自回退到 entry_scene 而互相不一致。
    std::string active_scene;

    // 工程代次：载入/新建工程时 +1。缓存了 IR 指针的面板（舞台预览的 StoryRunner
    // 持有 const Node*）必须靠它判断"指针是否还属于当前工程"，否则会读已释放内存。
    std::uint64_t project_generation = 0;
};

} // namespace gal::editor::core
