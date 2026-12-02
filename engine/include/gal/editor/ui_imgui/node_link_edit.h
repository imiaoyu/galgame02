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
#include "gal/util/string_util.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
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

// ---------------------------------------------------------------------------
// 画布批量编辑的共享纯函数：批量删除引用统计、框选命中、搜索过滤、已有连线目标端命中。
// 全部无 ImGui 依赖，画布交互与 gal_engine_tests 单测共用同一份判定。
// ---------------------------------------------------------------------------

// 批量删除前的"悬空引用"统计：待删集合之外、仍留在场景里的节点指向这批节点的引用条数。
// 与 RemoveNodesCommand::execute 的 clear_refs 口径一致（被删节点之间的互相引用不算，
// 它们会一起消失）。确认弹窗用 N 节点 / M 悬空引用展示，就是这两个数。
inline int count_dangling_refs_to_set(const ir::Scene& scene,
                                      const std::vector<std::size_t>& indices) {
    // 待删下标排序去重，后面用二分判断"某个引用者自己是否也在待删集合里"。
    std::vector<std::size_t> sorted(indices);
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    std::vector<std::string> doomed_ids; // 待删节点的 id（空 id 不可能被引用，跳过）
    doomed_ids.reserve(sorted.size());
    for (std::size_t index : sorted) {
        if (index < scene.nodes.size() && !scene.nodes[index].id.empty()) {
            doomed_ids.push_back(scene.nodes[index].id);
        }
    }
    if (doomed_ids.empty()) return 0;
    int total = 0;
    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        // 引用者自己也在待删集合里时跳过：它随批次一起消失，不产生悬空引用。
        if (std::binary_search(sorted.begin(), sorted.end(), i)) continue;
        for (const ir::Action& action : scene.nodes[i].actions) {
            ir::for_each_node_ref(action, [&](const std::string& target, ir::NodeRefKind) {
                for (const std::string& doomed : doomed_ids) {
                    if (target == doomed) {
                        ++total;
                        break;
                    }
                }
            });
        }
    }
    return total;
}

// 框选命中：节点屏幕矩形（任意类型，只要有 x/y/宽/高）与选框 [lo, hi] 是否相交。
// 采用"相交即选中"（部分压线也算），比"完全包含"对扫过边缘节点更友好。
template <typename Rect>
inline bool marquee_rect_hit(const Rect& rect, float lo_x, float lo_y, float hi_x, float hi_y) {
    const float left = rect.x;
    const float top = rect.y;
    const float right = rect.x + rect.w;
    const float bottom = rect.y + rect.h;
    return left <= hi_x && right >= lo_x && top <= hi_y && bottom >= lo_y;
}

// 框选命中（画布专用重载）：传入节点的屏幕左上 / 右下两点，判定是否与选框相交。
inline bool marquee_rect_hit(float node_left, float node_top, float node_right, float node_bottom,
                             float lo_x, float lo_y, float hi_x, float hi_y) {
    return node_left <= hi_x && node_right >= lo_x && node_top <= hi_y && node_bottom >= lo_y;
}

// 搜索过滤：节点的 title 或 id 命中查询串即算匹配（大小写不敏感，复用
// gal::util::contains_case_insensitive 的 ASCII 折叠 + 中文按字节口径）。
// 空查询视为全部匹配（画布不淡化任何节点）。
inline bool node_matches_query(const ir::Node& node, std::string_view query) {
    if (query.empty()) return true;
    if (gal::util::contains_case_insensitive(node.title, query)) return true;
    return gal::util::contains_case_insensitive(node.id, query);
}

// 已有连线"目标端"命中的结果：(源节点下标, 源上的出口下标)，定位那条指向 target 的连线。
struct LinkEndpointHit {
    int source = -1;          // 连线源节点下标
    std::size_t out_slot = 0; // 源节点上的出口序号（第几个可跳转引用）
};

// 画布上的一个连线尾端：这条连线的源出口，以及它在屏幕上的落点像素。
// 落点通常在目标节点的输入口；目标跨层 / 悬空时画布只画一小段红线 + 问号，
// 那种连线尾端没有输入口，不参与"拖箭头改目标"（endpoint 置 NaN 让本函数跳过）。
struct LinkEndpoint {
    int source = -1;
    std::size_t out_slot = 0;
    float x = 0.0f;
    float y = 0.0f;
};

// 已有连线"目标端"命中：从候选尾端里找出落在鼠标点 (px, py) 半径 radius 内、
// 且确实指向 target_node_id 的那条（按字段直读当前值，Condition 真分支为空时不被
// 假分支的值误认领，与画布绘制同口径）。命中即拖箭头改目标的语义入口；无命中返回 source=-1。
// 纯几何 + 字段判定，画布与单测共用（单测给矩形中心即可，不必真跑 ImGui）。
inline LinkEndpointHit find_link_endpoint_hit(const ir::Scene& scene,
                                              const std::vector<LinkEndpoint>& endpoints,
                                              std::string_view target_node_id, float px, float py,
                                              float radius) {
    LinkEndpointHit miss;
    if (target_node_id.empty()) return miss;
    const float r2 = radius * radius;
    for (const LinkEndpoint& endpoint : endpoints) {
        if (endpoint.source < 0 || endpoint.x != endpoint.x || endpoint.y != endpoint.y) {
            continue; // 悬空 / 跨层尾端没有可拖的输入口落点，跳过
        }
        const float dx = px - endpoint.x;
        const float dy = py - endpoint.y;
        if (dx * dx + dy * dy > r2) continue;
        // 命中几何：再确认这条连线确实指向 target（防止同位置被别的引用占用时误拖）。
        if (endpoint.source >= static_cast<int>(scene.nodes.size())) continue;
        const ir::Node& node = scene.nodes[static_cast<std::size_t>(endpoint.source)];
        // out_slots 返回临时 vector：必须先存进具名局部量再取元素，否则引用会指向
        // 已销毁的临时量（读到大半是垃圾值，命中判定静默失效）。
        const std::vector<NodeOutPort> slots = out_slots(node);
        if (endpoint.out_slot >= slots.size()) continue;
        // 重新按 (action, choice) 取该出口当前指向，确认等于 target。
        const NodeOutPort& slot = slots[endpoint.out_slot];
        if (slot.action_index >= node.actions.size()) continue;
        const ir::Action& action = node.actions[slot.action_index];
        std::string target;
        if (slot.is_choice) {
            if (slot.choice_index < action.choices.size()) {
                target = action.choices[slot.choice_index].target_node;
            }
        } else {
            target = core::action_field_get(
                action, slot.kind == ir::NodeRefKind::BranchTrue
                            ? core::ActionField::TrueNode
                            : slot.kind == ir::NodeRefKind::BranchFalse
                                  ? core::ActionField::FalseNode
                                  : core::ActionField::TargetNode);
        }
        if (target != target_node_id) continue;
        return LinkEndpointHit{endpoint.source, endpoint.out_slot};
    }
    return miss;
}

} // namespace gal::editor::ui_imgui
