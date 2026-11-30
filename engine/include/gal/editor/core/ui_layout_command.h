#pragma once

// ---------------------------------------------------------------------------
// 界面布局编辑命令
//
// 为什么存「整份 UiLayout 快照」而不是逐字段命令：
//   UiLayout 只有 5 个元素、几百字节，复制成本可以忽略；
//   而逐字段要写 20+ 组 getter/setter，漏一个字段就会变成
//   「Ctrl+Z 之后颜色回来了、字号没回来」这种最难查的 bug。
//   整份快照把「漏记字段」这类风险直接归零。
//
// 合并策略：同一操作（同一次拖动、同一个滑杆）产生多条时靠 merge_key 合并，
// 由设计器在「交互开始/结束」两端控制，命令自身不做时间判断。
// ---------------------------------------------------------------------------

#include "gal/editor/core/command_bus.h"
#include "gal/ir/ir_document.h"
#include "gal/ui/ui_layout.h"

#include <string>

namespace gal::editor::core {

class EditUiLayoutCommand : public Command {
public:
    EditUiLayoutCommand(gal::ir::Project* project, gal::ui::UiLayout before,
                        gal::ui::UiLayout after, std::string label, std::string merge_key = {});

    std::string label() const override;
    bool execute() override;
    bool undo() override;
    // 合并：同一次拖动里后来的快照只替换终态，起点保持不变。
    bool merge_with(const Command& next) override;
    std::string merge_key() const override;

private:
    gal::ir::Project* project_ = nullptr;
    gal::ui::UiLayout before_;
    gal::ui::UiLayout after_;
    std::string label_;
    std::string key_;
};

} // namespace gal::editor::core
