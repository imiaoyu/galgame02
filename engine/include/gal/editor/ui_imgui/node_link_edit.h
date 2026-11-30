#pragma once

// ---------------------------------------------------------------------------
// 节点图画布「连线编辑」的共享语义（不含任何 ImGui 类型，可被核心层单测覆盖）。
//
// 背景：画布原先只读——draw_link 只把 IR 里已有的引用画出来，作者没法在画布上
// 连线，新建节点更连不上。这里把"一个节点有哪些可跳转出口""拖一条线该写哪个字段"
// 收口成纯函数，画布交互与单测共用同一份语义，避免出现第四份 switch。
//
// 语义仍然只由 ir::for_each_node_ref 决定：out_slots 只是按 (action, choice) 维度
// 展开它的回调，字段 -> NodeRefKind 的映射不在这里重复。
// ---------------------------------------------------------------------------

#include "gal/editor/core/action_commands.h"
#include "gal/editor/core/command_bus.h"
#include "gal/ir/ir_document.h"
#include "gal/ir/references.h"

#include <cstddef>
#include <string>
#include <vector>

namespace gal::editor::ui_imgui {

// 一次"已拖到目标、但还没落地"的连线。
// 存在多个出口（多选项 / 条件真假）时先记住这次拖拽，弹菜单让作者挑连到哪个口；
// 拖拽从输出出发时记输出端口，反向（从输入拖到源节点）时记 is_from_input 并给 to_slot。
struct PendingLink {
    int source = -1;              // 源节点下标
    int target = -1;              // 目标节点下标
    std::size_t to_slot = 0;      // 从输出拖时：源节点上的第几个出口
    bool is_from_input = false;   // true 表示拖拽从目标节点的输入口反向发起
    std::size_t from_slot = 0;    // is_from_input 时：目标节点上的第几个出口
    bool is_choice = false;       // 出口是否为选项（决定弹菜单时的措辞）

    PendingLink() = default;
    PendingLink(int src, int dst, std::size_t out_slot, bool from_input, bool choice)
        : source(src), target(dst), to_slot(out_slot), is_from_input(from_input),
          is_choice(choice) {}
};

// 节点的一个"输出端口"：对应某条可跳转引用（Jump.target_node / Condition 的真或假 /
// 某个选项的 target_node）。is_choice=false 时落在 Action 自身字段上（choice_index 无意义）。
// action_index + choice_index 唯一确定一个端口，也是回写时定位字段的依据。
struct NodeOutPort {
    NodeOutPort() = default;
    std::size_t action_index = 0;
    std::size_t choice_index = 0;
    bool is_choice = false;
    ir::NodeRefKind kind = ir::NodeRefKind::Jump;
};

// 一个节点全部的输出端口，按 action 顺序、选项顺序排列。
// 纯 Say / SetVariable / End 等没有可跳转字段时返回空 -> 画布上从默认出口拖线会补一条 Jump。
inline std::vector<NodeOutPort> out_slots(const ir::Node& node) {
    std::vector<NodeOutPort> slots;
    for (std::size_t a = 0; a < node.actions.size(); ++a) {
        const ir::Action& action = node.actions[a];
        if (action.type == ir::ActionType::Jump) {
            slots.push_back({a, 0, false, ir::NodeRefKind::Jump});
        } else if (action.type == ir::ActionType::Condition) {
            slots.push_back({a, 0, false, ir::NodeRefKind::BranchTrue});
            slots.push_back({a, 0, false, ir::NodeRefKind::BranchFalse});
        } else if (action.type == ir::ActionType::Choice) {
            for (std::size_t c = 0; c < action.choices.size(); ++c) {
                slots.push_back({a, c, true, ir::NodeRefKind::Choice});
            }
        }
    }
    return slots;
}

// 某类指令是否可能有出向引用。用于判断"这个节点能否不补 Jump 直接拖线"。
inline bool action_has_out_ref(ir::ActionType type) {
    return type == ir::ActionType::Jump || type == ir::ActionType::Condition ||
           type == ir::ActionType::Choice;
}

// 端口的中文标签（"跳转""真分支""假分支""选项 N"），弹菜单时给作者区分同名端口。
inline std::string out_slot_label(const ir::Node& node, const NodeOutPort& slot) {
    if (slot.action_index >= node.actions.size()) return "跳转";
    const ir::Action& action = node.actions[slot.action_index];
    switch (slot.kind) {
        case ir::NodeRefKind::Jump: return "跳转";
        case ir::NodeRefKind::BranchTrue: return "真分支";
        case ir::NodeRefKind::BranchFalse: return "假分支";
        case ir::NodeRefKind::Choice: {
            std::string label = "选项 ";
            if (slot.choice_index + 1 < 10) label += static_cast<char>('1' + slot.choice_index);
            if (slot.choice_index < action.choices.size() &&
                !action.choices[slot.choice_index].text.empty()) {
                label += "：";
                label += action.choices[slot.choice_index].text;
            }
            return label;
        }
    }
    return "跳转";
}

// 把一条连线写回 IR，全部经 CommandBus（可撤销）。
//   slot.is_choice == false -> SetActionFieldCommand（Jump.target_node / Condition 真假）
//   slot.is_choice == true  -> SetChoiceFieldCommand（选项 target_node）
// 目标与现状相同、或定位越界时不入历史，返回 false。
inline bool dispatch_node_link_target(core::CommandBus& commands, ir::Scene* scene,
                                      const std::string& source_node_id, const NodeOutPort& slot,
                                      const std::string& target_node_id) {
    if (scene == nullptr || target_node_id.empty() || target_node_id == source_node_id) return false;
    const ir::Node* node = scene->find_node(source_node_id);
    if (node == nullptr || slot.action_index >= node->actions.size()) return false;
    const ir::Action& action = node->actions[slot.action_index];
    if (!action_has_out_ref(action.type)) return false;

    if (slot.is_choice) {
        if (slot.choice_index >= action.choices.size()) return false;
        if (action.choices[slot.choice_index].target_node == target_node_id) return false;
        commands.dispatch(std::make_unique<core::SetChoiceFieldCommand>(
            scene, source_node_id, slot.action_index, slot.choice_index,
            core::ChoiceField::TargetNode, target_node_id));
        return true;
    }

    // 按当前值判断是否真的变化，避免"连到已连的节点"产生一条空撤销记录。
    // 直接按字段读（而不是在 for_each_node_ref 里按 kind 认领）：Condition 的 true_node
    // 为空时，遍历会把 false_node 的值误当成"真分支当前值"。
    const core::ActionField field = slot.kind == ir::NodeRefKind::BranchTrue
                                        ? core::ActionField::TrueNode
                                        : slot.kind == ir::NodeRefKind::BranchFalse
                                              ? core::ActionField::FalseNode
                                              : core::ActionField::TargetNode;
    if (core::action_field_get(action, field) == target_node_id) return false;

    commands.dispatch(std::make_unique<core::SetActionFieldCommand>(scene, source_node_id,
                                                                    slot.action_index, field,
                                                                    target_node_id));
    return true;
}

// 为还没有可跳转指令的节点（纯 Say 等）生成一条默认 Jump（target 留空）。
// 插入位置由调用方按 action_append_position 决定（跳过结尾的收口指令），
// 保证运行时执行得到；随后用 dispatch_node_link_target 写回目标。
inline ir::Action auto_append_jump_action() {
    ir::Action jump;
    jump.type = ir::ActionType::Jump;
    return jump;
}


} // namespace gal::editor::ui_imgui
