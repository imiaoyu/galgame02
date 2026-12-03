#pragma once

// ---------------------------------------------------------------------------
// 节点级编辑命令：新增 / 删除 / 移动。
//
// 此前节点图直接改 scene.nodes，Ctrl+Z 对节点操作完全无效——而计划 B8 要求
// "所有改动发命令、可撤销"。这三个命令把节点结构变更纳入 CommandBus。
//
// 生命周期约束：命令持有 ir::Scene*，场景被删除或工程被整体替换（重载示例、
// 新建工程）后必须调用 CommandBus::clear_history()，否则撤销会踩到悬空指针。
// ---------------------------------------------------------------------------

#include "gal/editor/core/command_bus.h"
#include "gal/editor/core/selection.h"
#include "gal/ir/ir_document.h"
#include "gal/ir/references.h"

#include <cstddef>
#include <string>
#include <vector>

namespace gal::editor::core {

class AddNodeCommand : public Command {
public:
    AddNodeCommand(ir::Scene* scene, ir::Node node, SelectionModel* selection);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    ir::Node node_;
    SelectionModel* selection_ = nullptr;

    bool captured_ = false;
    std::vector<EntityId> prev_ids_;
};

class RemoveNodeCommand : public Command {
public:
    // clear_refs=true 时先把指向该节点的引用置空；撤销会把它们原样写回。
    RemoveNodeCommand(ir::Scene* scene, std::size_t index, SelectionModel* selection,
                      bool clear_refs = false);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::size_t index_ = 0;
    SelectionModel* selection_ = nullptr;
    bool clear_refs_ = false;

    ir::Node removed_;
    // 被清空的引用及其原值，undo 时逐条恢复
    std::vector<ir::NodeRefLocation> cleared_locations_;
    std::vector<std::string> cleared_values_;

    bool captured_ = false;
    std::vector<EntityId> prev_ids_;
};

class MoveNodeCommand : public Command {
public:
    MoveNodeCommand(ir::Scene* scene, std::size_t index, float dx, float dy);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::size_t index_ = 0;
    float dx_ = 0.0f;
    float dy_ = 0.0f;
};

// 批量移动：拖动任一选中节点时整组一起移动。整组只产生一条历史记录，
// 一次 Ctrl+Z 全部归位（循环派发 MoveNodeCommand 会变成 N 条记录，逐个撤销）。
class MoveNodesCommand : public Command {
public:
    // indices 可乱序 / 可重复，内部排序去重；任一越界则整体执行失败。
    MoveNodesCommand(ir::Scene* scene, std::vector<std::size_t> indices, float dx, float dy);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::vector<std::size_t> indices_; // 升序、去重
    float dx_ = 0.0f;
    float dy_ = 0.0f;
};

// 批量改父节点（成组折叠的基础）：把一批节点收进某个父节点（parent_id）下，
// 顶层画布只显示父节点，双击进子层才看到这批节点。
//
// 为什么需要整批一条命令：成组是"选中 N 个节点 -> 归到一个组"的原子操作，
// 循环派发会留下 N 条历史（Ctrl+Z 一次只还原一个），且中途状态是"一半进组一半没进"。
// 这里记录每个节点的旧 parent_id，undo 时逐个写回。
//
// 约束：不校验 parent_id 是否真的存在（孤立层回落顶层由 node_visible 的回溯逻辑兜住，
// 见节点图层级过滤），也不阻止把节点挂到自己身上——调用方保证语义，命令只负责可撤销地改字段。
class SetNodesParentCommand : public Command {
public:
    // indices 为待改节点的 scene.nodes 下标，可乱序 / 可重复，内部排序去重。
    SetNodesParentCommand(ir::Scene* scene, std::vector<std::size_t> indices,
                          std::string parent_id);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

    // 待改节点数（去重后），供 UI 提示。
    std::size_t count() const { return indices_.size(); }

private:
    ir::Scene* scene_ = nullptr;
    std::vector<std::size_t> indices_;   // 升序、去重
    std::string parent_id_;              // 目标父节点 id（空串 = 回到顶层）

    // 与 indices_ 平行：每个节点改前的旧 parent_id，undo 时按位写回。
    std::vector<std::string> old_parents_;
    bool captured_ = false;
};

// 批量删除：一次 dispatch 删掉多个节点，一条历史记录即可整体撤销。
// 循环派发 RemoveNodeCommand 会在历史里留下 N 条记录（Ctrl+Z 一次只还原一个），
// 且中途的引用清理会互相看到"半删除"的场景；这里把整批当成一个原子操作。
class RemoveNodesCommand : public Command {
public:
    // indices 为待删节点的 scene.nodes 下标，可乱序 / 可重复，内部会排序去重。
    // clear_refs=true 时先把"仍留在场景里"的节点指向这批节点的引用置空（悬空引用清理），
    // 撤销时按记录的位置原样写回。
    RemoveNodesCommand(ir::Scene* scene, std::vector<std::size_t> indices,
                       SelectionModel* selection, bool clear_refs = false);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

    // 待删节点数（去重后），供确认弹窗展示。
    std::size_t count() const { return indices_.size(); }

private:
    ir::Scene* scene_ = nullptr;
    std::vector<std::size_t> indices_; // 升序、去重
    SelectionModel* selection_ = nullptr;
    bool clear_refs_ = false;

    std::vector<ir::Node> removed_; // 按 indices_ 顺序（升序）保存被删节点本体
    // 删除后仍留在场景里的节点的"原始下标"（升序）。清除引用时记录的是删除后的
    // 下标，undo 插回节点后用这张表换算回原下标，避免多删时的下标补偿写错位置。
    std::vector<std::size_t> survivors_;
    // 被清空的引用及其原值，undo 时逐条恢复（位置为"删除后"的下标）。
    std::vector<ir::NodeRefLocation> cleared_locations_;
    std::vector<std::string> cleared_values_;

    bool captured_ = false;
    std::vector<EntityId> prev_ids_;
};

} // namespace gal::editor::core
