#pragma once

// ---------------------------------------------------------------------------
// 界面编辑事务
//
// 解决的问题：属性面板是「控件直接写 struct」的立即模式，每一帧都可能产生新值。
// 若每帧都 dispatch 一条命令，撤销栈会被几十条中间状态刷爆；若只在松手时记录，
// 起点又已经丢了（撤回去只是"上一帧"，不是"操作之前"）。
//
// 做法：交互开始时快照整份 UiLayout，交互结束时比较；只有真的变了才提交一条
// EditUiLayoutCommand。于是：
//   - 一次拖动 = 一条历史，Ctrl+Z 回到拖动前；
//   - 点了但没改（锁定元素、滑杆回到原值）= 不入历史；
//   - begin 在已激活时是 no-op，重复调用不会把中途状态当成起点。
//
// 刻意不依赖 ImGui：面板只负责告诉它"现在开始/结束"，其余逻辑可单测。
// ---------------------------------------------------------------------------

#include "gal/editor/core/command_bus.h"
#include "gal/ir/ir_document.h"
#include "gal/ui/ui_layout.h"

#include <string>

namespace gal::editor::core {

class UiEditSession {
public:
    enum class Kind { None, Move, Resize, Property };

    // snapshot 必须是"这次交互开始前"的布局。
    void begin(Kind kind, std::string element_id, std::string element_label, std::string key,
               const gal::ui::UiLayout& snapshot);

    bool active() const { return kind_ != Kind::None; }
    Kind kind() const { return kind_; }
    const std::string& element_id() const { return element_id_; }

    // 提交：布局与快照一致时不产生命令（返回 false），并清空事务。
    // 返回值表示"是否真的写入了一条可撤销记录"。
    bool commit(gal::ir::Project* project, CommandBus& bus);

    // 放弃当前事务（例如工程被整体替换）。
    void cancel();

private:
    Kind kind_ = Kind::None;
    std::string element_id_;
    std::string element_label_;
    std::string key_;
    gal::ui::UiLayout before_;
};

// 一次性操作（重置元素 / 恢复默认）用：快照已在调用方取好，这里只负责
// "有变化才 dispatch"。merge_key 留空，避免被并进上一次拖动。
bool dispatch_layout_change(gal::ir::Project* project, CommandBus& bus,
                            gal::ui::UiLayout before, const std::string& label,
                            std::string merge_key = {});

} // namespace gal::editor::core
