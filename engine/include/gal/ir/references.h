#pragma once

// ---------------------------------------------------------------------------
// 节点引用的单一真相源。
//
// "哪些字段指向另一个节点"这件事原先在 node_graph_panel.cpp 里写了两遍
// （count_node_references 与 apply_delete 的 clear_refs），校验器还需要第三遍；
// 连线绘制还有第四遍（按跳转/真/假/选项挑颜色）。一旦 IR 新增可跳转字段而漏改
// 其中一处，就会出现"删不掉、查不到、画不出"的幽灵引用。
//
// 这里用 for_each_node_ref 收口：命中哪些字段、属于哪类引用，只由这一个 switch
// 决定。引用计数、删除前清理、重命名重定向、校验、连线着色全部复用它。
// ---------------------------------------------------------------------------

#include "gal/ir/ir_document.h"

#include <cstddef>
#include <string>
#include <vector>

namespace gal::ir {

// 引用类别：只影响展示（连线颜色 / 提示文案），语义由 ActionType 决定。
enum class NodeRefKind { Jump, BranchTrue, BranchFalse, Choice };

// 遍历一条 Action 的节点引用字段；回调签名 fn(std::string& target, NodeRefKind kind)。
template <typename Fn>
inline void for_each_node_ref(Action& action, Fn&& fn) {
    switch (action.type) {
        case ActionType::Jump:
            fn(action.target_node, NodeRefKind::Jump);
            break;
        case ActionType::Condition:
            fn(action.true_node, NodeRefKind::BranchTrue);
            fn(action.false_node, NodeRefKind::BranchFalse);
            break;
        case ActionType::Choice:
            for (Choice& choice : action.choices) fn(choice.target_node, NodeRefKind::Choice);
            break;
        default:
            break;
    }
}

// const 重载：校验器与统计只需要读。
template <typename Fn>
inline void for_each_node_ref(const Action& action, Fn&& fn) {
    switch (action.type) {
        case ActionType::Jump:
            fn(action.target_node, NodeRefKind::Jump);
            break;
        case ActionType::Condition:
            fn(action.true_node, NodeRefKind::BranchTrue);
            fn(action.false_node, NodeRefKind::BranchFalse);
            break;
        case ActionType::Choice:
            for (const Choice& choice : action.choices) fn(choice.target_node, NodeRefKind::Choice);
            break;
        default:
            break;
    }
}

// 场景内指向 node_id 的引用条数；skip_index 用于排除"正在被删除的节点自己"。
inline int count_references(const Scene& scene, const std::string& node_id, int skip_index = -1) {
    if (node_id.empty()) return 0;
    int count = 0;
    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        if (static_cast<int>(i) == skip_index) continue;
        for (const Action& action : scene.nodes[i].actions) {
            for_each_node_ref(action, [&](const std::string& target, NodeRefKind) {
                if (target == node_id) ++count;
            });
        }
    }
    return count;
}

// 把所有指向 node_id 的引用置空（删除节点前的安全清理）。
inline void clear_references(Scene& scene, const std::string& node_id, int skip_index = -1) {
    if (node_id.empty()) return;
    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        if (static_cast<int>(i) == skip_index) continue;
        for (Action& action : scene.nodes[i].actions) {
            for_each_node_ref(action, [&](std::string& target, NodeRefKind) {
                if (target == node_id) target.clear();
            });
        }
    }
}

// 把所有指向 from 的引用改到 to（节点改 id / 合并节点时用）。
inline bool retarget_references(Scene& scene, const std::string& from, const std::string& to) {
    if (from.empty() || from == to) return false;
    bool changed = false;
    for (Node& node : scene.nodes) {
        for (Action& action : node.actions) {
            for_each_node_ref(action, [&](std::string& target, NodeRefKind) {
                if (target != from) return;
                target = to;
                changed = true;
            });
        }
    }
    return changed;
}

// 场景内所有非空引用（含重复），供可达性分析使用。
inline void collect_references(const Scene& scene, std::vector<std::string>* out) {
    if (out == nullptr) return;
    for (const Node& node : scene.nodes) {
        for (const Action& action : node.actions) {
            for_each_node_ref(action, [&](const std::string& target, NodeRefKind) {
                if (!target.empty()) out->push_back(target);
            });
        }
    }
}

// 一条引用的精确位置，用于"清空后还能原样恢复"（撤销删除节点时）。
struct NodeRefLocation {
    std::size_t node_index = 0;
    std::size_t action_index = 0;
    int choice_index = -1; // >=0 表示在 Action::choices[choice_index] 里
    NodeRefKind kind = NodeRefKind::Jump;
};

// 找出指向 node_id 的所有引用位置。
inline std::vector<NodeRefLocation> find_references(const Scene& scene, const std::string& node_id,
                                                    int skip_index = -1) {
    std::vector<NodeRefLocation> found;
    if (node_id.empty()) return found;
    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        if (static_cast<int>(i) == skip_index) continue;
        const Node& node = scene.nodes[i];
        for (std::size_t a = 0; a < node.actions.size(); ++a) {
            const Action& action = node.actions[a];
            switch (action.type) {
                case ActionType::Jump:
                    if (action.target_node == node_id) {
                        found.push_back({i, a, -1, NodeRefKind::Jump});
                    }
                    break;
                case ActionType::Condition:
                    if (action.true_node == node_id) {
                        found.push_back({i, a, -1, NodeRefKind::BranchTrue});
                    }
                    if (action.false_node == node_id) {
                        found.push_back({i, a, -1, NodeRefKind::BranchFalse});
                    }
                    break;
                case ActionType::Choice:
                    for (std::size_t c = 0; c < action.choices.size(); ++c) {
                        if (action.choices[c].target_node == node_id) {
                            found.push_back({i, a, static_cast<int>(c), NodeRefKind::Choice});
                        }
                    }
                    break;
                default:
                    break;
            }
        }
    }
    return found;
}

// 按位置写回引用值；位置越界返回 false。
inline bool set_reference(Scene& scene, const NodeRefLocation& location, const std::string& value) {
    if (location.node_index >= scene.nodes.size()) return false;
    Node& node = scene.nodes[location.node_index];
    if (location.action_index >= node.actions.size()) return false;
    Action& action = node.actions[location.action_index];

    if (location.choice_index >= 0) {
        if (action.type != ActionType::Choice) return false;
        const auto index = static_cast<std::size_t>(location.choice_index);
        if (index >= action.choices.size()) return false;
        action.choices[index].target_node = value;
        return true;
    }

    switch (location.kind) {
        case NodeRefKind::Jump: action.target_node = value; return true;
        case NodeRefKind::BranchTrue: action.true_node = value; return true;
        case NodeRefKind::BranchFalse: action.false_node = value; return true;
        case NodeRefKind::Choice: return false;
    }
    return false;
}

} // namespace gal::ir
