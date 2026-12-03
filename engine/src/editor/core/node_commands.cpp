#include "gal/editor/core/node_commands.h"

#include "gal/editor/core/scene_ops.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace gal::editor::core {

AddNodeCommand::AddNodeCommand(ir::Scene* scene, ir::Node node, SelectionModel* selection)
    : scene_(scene), node_(std::move(node)), selection_(selection) {}

std::string AddNodeCommand::label() const {
    return "新增节点：" + node_.title;
}

bool AddNodeCommand::execute() {
    if (scene_ == nullptr) return false;
    if (!captured_ && selection_ != nullptr) {
        prev_ids_ = selection_->ids();
        captured_ = true;
    }
    scene_->nodes.push_back(node_);
    if (selection_ != nullptr) {
        selection_->set_single(node_entity(scene_->nodes.size() - 1));
    }
    return true;
}

bool AddNodeCommand::undo() {
    if (scene_ == nullptr || scene_->nodes.empty()) return false;
    scene_->nodes.pop_back();
    if (selection_ != nullptr) {
        // 撤销新增后，回到新增前的选区（若为空则清空）。
        if (prev_ids_.empty()) {
            selection_->clear();
        } else {
            selection_->set_many(prev_ids_);
        }
    }
    return true;
}

RemoveNodeCommand::RemoveNodeCommand(ir::Scene* scene, std::size_t index, SelectionModel* selection,
                                     bool clear_refs)
    : scene_(scene), index_(index), selection_(selection), clear_refs_(clear_refs) {}

std::string RemoveNodeCommand::label() const {
    return "删除节点：" + removed_.title;
}

bool RemoveNodeCommand::execute() {
    if (scene_ == nullptr || index_ >= scene_->nodes.size()) return false;
    if (!captured_ && selection_ != nullptr) {
        prev_ids_ = selection_->ids();
        captured_ = true;
    }
    removed_ = std::move(scene_->nodes[index_]);
    scene_->nodes.erase(scene_->nodes.begin() + static_cast<std::ptrdiff_t>(index_));

    // 先删再清引用：此时下标已经收敛，记录的位置与 undo 重新插入后的下标一致。
    cleared_locations_.clear();
    cleared_values_.clear();
    if (clear_refs_ && !removed_.id.empty()) {
        cleared_locations_ = ir::find_references(*scene_, removed_.id, -1);
        cleared_values_.reserve(cleared_locations_.size());
        for (const ir::NodeRefLocation& location : cleared_locations_) {
            // execute 可能因 redo 再次进入，这里先取值再清空，保证 undo 有原值可用。
            const ir::Node& source = scene_->nodes[location.node_index];
            const ir::Action& action = source.actions[location.action_index];
            if (location.choice_index >= 0) {
                cleared_values_.push_back(
                    action.choices[static_cast<std::size_t>(location.choice_index)].target_node);
            } else if (location.kind == ir::NodeRefKind::Jump) {
                cleared_values_.push_back(action.target_node);
            } else if (location.kind == ir::NodeRefKind::BranchTrue) {
                cleared_values_.push_back(action.true_node);
            } else {
                cleared_values_.push_back(action.false_node);
            }
            ir::set_reference(*scene_, location, std::string());
        }
    }

    if (selection_ != nullptr) {
        if (scene_->nodes.empty()) {
            selection_->clear();
        } else {
            // 删的是选中节点时退到相邻节点，否则把后面的实体下标前移一位。
            std::vector<EntityId> ids;
            ids.reserve(selection_->ids().size());
            for (EntityId id : selection_->ids()) {
                if (id == node_entity(index_)) continue;
                ids.push_back(id > node_entity(index_) ? id - 1 : id);
            }
            if (ids.empty() && !scene_->nodes.empty()) {
                const std::size_t neighbor = index_ > 0 ? index_ - 1 : 0;
                ids.push_back(node_entity(neighbor));
            }
            selection_->set_many(std::move(ids));
        }
    }
    return true;
}

bool RemoveNodeCommand::undo() {
    if (scene_ == nullptr || index_ > scene_->nodes.size()) return false;
    scene_->nodes.insert(scene_->nodes.begin() + static_cast<std::ptrdiff_t>(index_),
                         std::move(removed_));

    for (std::size_t i = 0; i < cleared_locations_.size() && i < cleared_values_.size(); ++i) {
        // 记录的位置是"删除后"的下标：位于插入点之后的节点会整体后移一位，必须补偿，
        // 否则引用的恢复会写到相邻节点上（静默改错数据）。
        ir::NodeRefLocation location = cleared_locations_[i];
        if (location.node_index >= index_) ++location.node_index;
        ir::set_reference(*scene_, location, cleared_values_[i]);
    }

    if (selection_ != nullptr && !prev_ids_.empty()) {
        selection_->set_many(prev_ids_);
    }
    return true;
}

MoveNodeCommand::MoveNodeCommand(ir::Scene* scene, std::size_t index, float dx, float dy)
    : scene_(scene), index_(index), dx_(dx), dy_(dy) {}

std::string MoveNodeCommand::label() const {
    return "移动节点";
}

bool MoveNodeCommand::execute() {
    if (scene_ == nullptr || index_ >= scene_->nodes.size()) return false;
    scene_->nodes[index_].editor_x += dx_;
    scene_->nodes[index_].editor_y += dy_;
    return true;
}

bool MoveNodeCommand::undo() {
    if (scene_ == nullptr || index_ >= scene_->nodes.size()) return false;
    scene_->nodes[index_].editor_x -= dx_;
    scene_->nodes[index_].editor_y -= dy_;
    return true;
}

MoveNodesCommand::MoveNodesCommand(ir::Scene* scene, std::vector<std::size_t> indices,
                                   float dx, float dy)
    : scene_(scene), indices_(std::move(indices)), dx_(dx), dy_(dy) {
    std::sort(indices_.begin(), indices_.end());
    indices_.erase(std::unique(indices_.begin(), indices_.end()), indices_.end());
}

std::string MoveNodesCommand::label() const {
    return "移动节点";
}

bool MoveNodesCommand::execute() {
    if (scene_ == nullptr || indices_.empty()) return false;
    // 任一越界整体失败：不允许"一部分节点动了、另一部分没动"的半成品。
    for (std::size_t index : indices_) {
        if (index >= scene_->nodes.size()) return false;
    }
    for (std::size_t index : indices_) {
        scene_->nodes[index].editor_x += dx_;
        scene_->nodes[index].editor_y += dy_;
    }
    return true;
}

bool MoveNodesCommand::undo() {
    if (scene_ == nullptr || indices_.empty()) return false;
    for (std::size_t index : indices_) {
        if (index >= scene_->nodes.size()) return false;
    }
    for (std::size_t index : indices_) {
        scene_->nodes[index].editor_x -= dx_;
        scene_->nodes[index].editor_y -= dy_;
    }
    return true;
}

// ---- 批量改父节点（成组折叠）----
SetNodesParentCommand::SetNodesParentCommand(ir::Scene* scene,
                                             std::vector<std::size_t> indices,
                                             std::string parent_id)
    : scene_(scene), indices_(std::move(indices)), parent_id_(std::move(parent_id)) {
    std::sort(indices_.begin(), indices_.end());
    indices_.erase(std::unique(indices_.begin(), indices_.end()), indices_.end());
}

std::string SetNodesParentCommand::label() const {
    return parent_id_.empty() ? "移出分组" : "成组到父节点";
}

bool SetNodesParentCommand::execute() {
    if (scene_ == nullptr || indices_.empty()) return false;
    for (std::size_t index : indices_) {
        if (index >= scene_->nodes.size()) return false;
    }
    // 首次执行时捕获旧 parent_id（命令可能被 redo 复用，只在未捕获时记一次）。
    if (!captured_) {
        old_parents_.clear();
        for (std::size_t index : indices_) {
            old_parents_.push_back(scene_->nodes[index].parent_id);
        }
        captured_ = true;
    }
    for (std::size_t index : indices_) {
        scene_->nodes[index].parent_id = parent_id_;
    }
    return true;
}

bool SetNodesParentCommand::undo() {
    if (scene_ == nullptr || !captured_ || old_parents_.size() != indices_.size()) return false;
    for (std::size_t i = 0; i < indices_.size(); ++i) {
        if (indices_[i] >= scene_->nodes.size()) return false;
    }
    for (std::size_t i = 0; i < indices_.size(); ++i) {
        scene_->nodes[indices_[i]].parent_id = old_parents_[i];
    }
    return true;
}

// 读取一条引用当前位置的值（与 RemoveNodeCommand 同口径：按类别取字段）。
namespace {

std::string reference_value_at(const ir::Node& source, const ir::NodeRefLocation& location) {
    const ir::Action& action = source.actions[location.action_index];
    if (location.choice_index >= 0) {
        return action.choices[static_cast<std::size_t>(location.choice_index)].target_node;
    }
    switch (location.kind) {
        case ir::NodeRefKind::Jump:
            return action.target_node;
        case ir::NodeRefKind::BranchTrue:
            return action.true_node;
        case ir::NodeRefKind::BranchFalse:
            return action.false_node;
        case ir::NodeRefKind::Choice:
            break;
    }
    return std::string();
}

} // namespace

RemoveNodesCommand::RemoveNodesCommand(ir::Scene* scene, std::vector<std::size_t> indices,
                                       SelectionModel* selection, bool clear_refs)
    : scene_(scene), indices_(std::move(indices)), selection_(selection),
      clear_refs_(clear_refs) {
    // 排序去重：降序擦除依赖升序；重复下标只删一次。越界下标保留，由 execute 统一判失败。
    std::sort(indices_.begin(), indices_.end());
    indices_.erase(std::unique(indices_.begin(), indices_.end()), indices_.end());
}

std::string RemoveNodesCommand::label() const {
    return "删除 " + std::to_string(indices_.size()) + " 个节点";
}

bool RemoveNodesCommand::execute() {
    if (scene_ == nullptr || indices_.empty()) return false;
    for (std::size_t index : indices_) {
        if (index >= scene_->nodes.size()) return false; // 越界安全失败，不动 IR
    }
    if (!captured_ && selection_ != nullptr) {
        prev_ids_ = selection_->ids();
        captured_ = true;
    }

    // 按升序保存被删节点本体。redo 时 undo 已把 removed_ 移回场景，这里重新抓取。
    removed_.clear();
    removed_.reserve(indices_.size());
    for (std::size_t index : indices_) removed_.push_back(scene_->nodes[index]);

    // 记录删除后剩余节点的原始下标：清除引用时拿到的是"删除后"下标，
    // undo 插回本命令删除的节点后用它换算回原下标。
    survivors_.clear();
    survivors_.reserve(scene_->nodes.size() - indices_.size());
    for (std::size_t i = 0; i < scene_->nodes.size(); ++i) {
        if (!std::binary_search(indices_.begin(), indices_.end(), i)) survivors_.push_back(i);
    }

    // 降序擦除：先删大下标，小下标保持有效。
    for (auto it = indices_.rbegin(); it != indices_.rend(); ++it) {
        scene_->nodes.erase(scene_->nodes.begin() + static_cast<std::ptrdiff_t>(*it));
    }

    // 清引用：逐条记录原值再置空。所有待删节点都已不在场景里，find_references
    // 天然只看到"幸存者"指向它们的引用，不会误清被删节点之间的互相引用。
    cleared_locations_.clear();
    cleared_values_.clear();
    if (clear_refs_) {
        for (const ir::Node& removed : removed_) {
            if (removed.id.empty()) continue;
            const std::vector<ir::NodeRefLocation> locations =
                ir::find_references(*scene_, removed.id, -1);
            for (const ir::NodeRefLocation& location : locations) {
                cleared_locations_.push_back(location);
                cleared_values_.push_back(
                    reference_value_at(scene_->nodes[location.node_index], location));
                ir::set_reference(*scene_, location, std::string());
            }
        }
    }

    // 选区跟着下标走：删掉的下标丢弃，幸存下标按"前面删了几个"前移。
    if (selection_ != nullptr) {
        std::vector<EntityId> next;
        next.reserve(selection_->ids().size());
        for (EntityId id : selection_->ids()) {
            std::size_t old_index = 0;
            if (!entity_to_node_index(id, &old_index)) continue;
            if (old_index >= scene_->nodes.size() + indices_.size()) continue; // 陈旧越界
            if (std::binary_search(indices_.begin(), indices_.end(), old_index)) continue; // 已删
            const std::size_t shift = static_cast<std::size_t>(
                std::lower_bound(indices_.begin(), indices_.end(), old_index) -
                indices_.begin());
            const std::size_t new_index = old_index - shift;
            if (new_index < scene_->nodes.size()) next.push_back(node_entity(new_index));
        }
        if (next.empty() && !scene_->nodes.empty()) {
            // 全选被删完时退到相邻节点，保持"总有一个活动节点"的既有语义。
            std::size_t neighbor = indices_.front() > 0 ? indices_.front() - 1 : 0;
            if (neighbor >= scene_->nodes.size()) neighbor = scene_->nodes.size() - 1;
            next.push_back(node_entity(neighbor));
        }
        selection_->set_many(std::move(next));
    }
    return true;
}

bool RemoveNodesCommand::undo() {
    if (scene_ == nullptr) return false;
    if (removed_.size() != indices_.size()) return false;
    for (std::size_t index : indices_) {
        if (index > scene_->nodes.size()) return false;
    }

    // 升序插回原下标：先插小下标会把后面的节点顶回去，正好恢复原顺序。
    for (std::size_t k = 0; k < indices_.size(); ++k) {
        scene_->nodes.insert(scene_->nodes.begin() + static_cast<std::ptrdiff_t>(indices_[k]),
                             std::move(removed_[k]));
    }

    // 恢复引用：位置是删除后的下标，先经 survivors_ 换算回原始下标再写。
    for (std::size_t i = 0; i < cleared_locations_.size() && i < cleared_values_.size(); ++i) {
        ir::NodeRefLocation location = cleared_locations_[i];
        if (location.node_index < survivors_.size()) {
            location.node_index = survivors_[location.node_index];
        }
        ir::set_reference(*scene_, location, cleared_values_[i]);
    }

    if (selection_ != nullptr && !prev_ids_.empty()) {
        selection_->set_many(prev_ids_);
    }
    return true;
}

} // namespace gal::editor::core
