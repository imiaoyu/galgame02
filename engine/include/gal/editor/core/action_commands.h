#pragma once

// ---------------------------------------------------------------------------
// Action 级编辑命令（B-01）。
//
// 背景：此前剧情编辑器直接改 node.actions，Ctrl+Z 只对节点增删移动生效，
// 作者最高频的操作（改对白、加指令）恰好不可撤销，会形成「有时灵有时不灵」的心智模型。
//
// 命令覆盖「增 / 删 / 移 / 改字符串字段 / 改数值字段 / 改选项 / 改标题」，
// 全部经 CommandBus，可撤销可重做。
//
// 定位方式：场景指针 + 节点 id，而不是 Node*。节点被删除后 Node* 会悬空，
// undo 时就是 UAF；用 id 查不到最多让该条命令失败，不会拖垮进程。
// 下标语义以执行时刻的 node->actions 为准，命令栈 LIFO 保证 undo 时下标重新有效。
// ---------------------------------------------------------------------------

#include "gal/editor/core/command_bus.h"
#include "gal/ir/ir_document.h"

#include <cstddef>
#include <string>

namespace gal::editor::core {

// 可被命令化修改的字符串字段。
// 注意：枚举值只用于进程内的 merge_key，不落盘，追加成员不影响老工程。
enum class ActionField {
    Speaker,
    Text,
    Voice,        // Say 的语音：运行时缺失即静默跳过，编辑器只当普通文本处理
    ResourceId,
    TargetNode,
    // Condition 的两个出口与 Jump 的 target_node 是三个不同成员。
    // 共用 TargetNode 会把真假分支写进 target_node：控件回弹、字段被污染。
    TrueNode,
    FalseNode,
    Expression,
    VariableName,
    VariableValue,
    AudioChannel,
    AudioOp,
    Slot,
};

const char* action_field_label(ActionField field);
std::string action_field_get(const ir::Action& action, ActionField field);
void action_field_set(ir::Action& action, ActionField field, std::string value);

// 可被命令化修改的数值字段。早期版本只覆盖字符串字段，fade_ms / duration_ms
// 由 UI 直接写 IR，改完无法撤销，这两处现已命令化。
enum class NumberField {
    FadeMs,
    DurationMs,
};

// 选项内部的字段（选项不是独立的 IR 实体，只能靠 action_index + choice_index 定位）。
enum class ChoiceField {
    Text,
    TargetNode,
};

// 在 index 处插入一条指令（index 由调用方按「收口指令之前」算好）。
class AppendActionCommand : public Command {
public:
    AppendActionCommand(ir::Scene* scene, std::string node_id, ir::Action action,
                        std::size_t index);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    ir::Action action_;
    std::size_t index_ = 0;
};

class RemoveActionCommand : public Command {
public:
    RemoveActionCommand(ir::Scene* scene, std::string node_id, std::size_t index);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t index_ = 0;
    ir::Action removed_;
    bool captured_ = false;
};

class MoveActionCommand : public Command {
public:
    MoveActionCommand(ir::Scene* scene, std::string node_id, std::size_t from, std::size_t to);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t from_ = 0;
    std::size_t to_ = 0;
};

// 改单个字符串字段。连续输入通过 merge_key 合并成一条撤销记录。
class SetActionFieldCommand : public Command {
public:
    SetActionFieldCommand(ir::Scene* scene, std::string node_id, std::size_t action_index,
                          ActionField field, std::string value);

    std::string label() const override;
    bool execute() override;
    bool undo() override;
    bool merge_with(const Command& next) override;
    std::string merge_key() const override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t index_ = 0;
    ActionField field_ = ActionField::Text;
    std::string value_;
    std::string old_value_;
    bool captured_ = false;
};

// 改单个数值字段（Sprite 的 fade_ms / Wait 的 duration_ms）。
// before/after 都以 double 保存，避免 "0.5" 这类输入经字符串往返丢精度。
class SetActionNumberCommand : public Command {
public:
    SetActionNumberCommand(ir::Scene* scene, std::string node_id, std::size_t action_index,
                           NumberField field, double value);

    std::string label() const override;
    bool execute() override;
    bool undo() override;
    bool merge_with(const Command& next) override;
    std::string merge_key() const override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t index_ = 0;
    NumberField field_ = NumberField::FadeMs;
    double value_ = 0.0;
    double old_value_ = 0.0;
    bool captured_ = false;
};

// 改选项的文本 / 跳转目标。旧值在 execute 时从 IR 读取，UI 只负责给出最终值。
class SetChoiceFieldCommand : public Command {
public:
    SetChoiceFieldCommand(ir::Scene* scene, std::string node_id, std::size_t action_index,
                          std::size_t choice_index, ChoiceField field, std::string value);

    std::string label() const override;
    bool execute() override;
    bool undo() override;
    bool merge_with(const Command& next) override;
    std::string merge_key() const override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t action_index_ = 0;
    std::size_t choice_index_ = 0;
    ChoiceField field_ = ChoiceField::Text;
    std::string value_;
    std::string old_value_;
    bool captured_ = false;
};

// 追加一个空选项（默认追加到末尾）；undo 按下标删除已插入的那一项。
class AddChoiceCommand : public Command {
public:
    AddChoiceCommand(ir::Scene* scene, std::string node_id, std::size_t action_index);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t action_index_ = 0;
    std::size_t index_ = 0; // 实际插入位置，首次 execute 时确定为当时列表末尾
    ir::Choice choice_;
    bool captured_ = false;
};

// 删除一项选项；保存被删项（含文本与目标），undo 原样插回原下标。
class RemoveChoiceCommand : public Command {
public:
    RemoveChoiceCommand(ir::Scene* scene, std::string node_id, std::size_t action_index,
                        std::size_t choice_index);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::size_t action_index_ = 0;
    std::size_t choice_index_ = 0;
    ir::Choice removed_;
    bool captured_ = false;
};

// 改节点标题（节点不是 Action，索引退化为 node_id 定位）。
class SetNodeTitleCommand : public Command {
public:
    SetNodeTitleCommand(ir::Scene* scene, std::string node_id, std::string new_title);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;
    std::string title_;
    std::string old_title_;
    bool captured_ = false;
};

// 设为场景入口：改的是场景级单值 scene->entry_node，不落在任何 Action 上。
// 此前工程树与剧情编辑器两处都直写 entry_node，Ctrl+Z 撤不回；现在走命令即可撤销。
// 只改 entry_node 这一个字符串，不触碰节点结构，execute/undo 都按 id 写回。
class SetSceneEntryCommand : public Command {
public:
    SetSceneEntryCommand(ir::Scene* scene, std::string node_id);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string node_id_;   // 新入口节点 id
    std::string old_entry_; // execute 时捕获的旧入口，undo 写回
    bool captured_ = false;
};

// 改场景标题：场景级单值 scene->title，此前工程树直写、Ctrl+Z 撤不回。
// 只改 title 这一个字符串，execute 首次捕获旧值、undo 写回。
class SetSceneTitleCommand : public Command {
public:
    SetSceneTitleCommand(ir::Scene* scene, std::string new_title);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Scene* scene_ = nullptr;
    std::string title_;     // 新标题
    std::string old_title_; // execute 时捕获的旧标题，undo 写回
    bool captured_ = false;
};

// 设为入口场景：改的是工程级单值 project->entry_scene。此前 set_entry_scene
// 直写、Ctrl+Z 撤不回；现在走命令即可撤销。新入口场景必须真实存在。
class SetEntrySceneCommand : public Command {
public:
    SetEntrySceneCommand(ir::Project* project, std::string scene_id);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Project* project_ = nullptr;
    std::string scene_id_;    // 新入口场景 id
    std::string old_scene_;   // execute 时捕获的旧入口场景，undo 写回
    bool captured_ = false;
};

} // namespace gal::editor::core
