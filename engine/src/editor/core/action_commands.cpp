#include "gal/editor/core/action_commands.h"

#include "gal/util/action_meta.h"

#include <utility>

namespace gal::editor::core {

namespace {

// 统一的节点解析入口：节点已被删除时返回 nullptr，命令据此安全失败。
ir::Node* resolve_node(ir::Scene* scene, const std::string& node_id) {
    if (scene == nullptr) return nullptr;
    return scene->find_node(node_id);
}

// 节点 + 指令下标一起解析。节点被删、或指令被删导致下标越界时返回 nullptr，
// 让命令静默失败而不是解引用野指针。
ir::Action* resolve_action(ir::Scene* scene, const std::string& node_id,
                           std::size_t action_index) {
    ir::Node* node = resolve_node(scene, node_id);
    if (node == nullptr || action_index >= node->actions.size()) return nullptr;
    return &node->actions[action_index];
}

const char* number_field_label(NumberField field) {
    switch (field) {
    case NumberField::FadeMs: return "淡入淡出时长";
    case NumberField::DurationMs: return "等待时长";
    }
    return "数值";
}

double number_field_get(const ir::Action& action, NumberField field) {
    switch (field) {
    case NumberField::FadeMs: return action.fade_ms;
    case NumberField::DurationMs: return action.duration_ms;
    }
    return 0.0;
}

void number_field_set(ir::Action& action, NumberField field, double value) {
    switch (field) {
    case NumberField::FadeMs: action.fade_ms = value; break;
    case NumberField::DurationMs: action.duration_ms = value; break;
    }
}

const char* choice_field_label(ChoiceField field) {
    switch (field) {
    case ChoiceField::Text: return "选项文本";
    case ChoiceField::TargetNode: return "选项目标";
    }
    return "选项字段";
}

std::string choice_field_get(const ir::Choice& choice, ChoiceField field) {
    switch (field) {
    case ChoiceField::Text: return choice.text;
    case ChoiceField::TargetNode: return choice.target_node;
    }
    return {};
}

void choice_field_set(ir::Choice& choice, ChoiceField field, std::string value) {
    switch (field) {
    case ChoiceField::Text: choice.text = std::move(value); break;
    case ChoiceField::TargetNode: choice.target_node = std::move(value); break;
    }
}

} // namespace

const char* action_field_label(ActionField field) {
    switch (field) {
    case ActionField::Speaker: return "说话人";
    case ActionField::Text: return "对白";
    case ActionField::Voice: return "语音";
    case ActionField::ResourceId: return "资源 id";
    case ActionField::TargetNode: return "目标节点";
    case ActionField::TrueNode: return "真 → 节点";
    case ActionField::FalseNode: return "假 → 节点";
    case ActionField::Expression: return "条件表达式";
    case ActionField::VariableName: return "变量名";
    case ActionField::VariableValue: return "变量值";
    case ActionField::AudioChannel: return "音频通道";
    case ActionField::AudioOp: return "音频操作";
    case ActionField::Slot: return "槽位";
    }
    return "字段";
}

std::string action_field_get(const ir::Action& action, ActionField field) {
    switch (field) {
    case ActionField::Speaker: return action.speaker;
    case ActionField::Text: return action.text;
    case ActionField::Voice: return action.voice;
    case ActionField::ResourceId: return action.resource_id;
    case ActionField::TargetNode: return action.target_node;
    case ActionField::TrueNode: return action.true_node;
    case ActionField::FalseNode: return action.false_node;
    case ActionField::Expression: return action.expression;
    case ActionField::VariableName: return action.variable_name;
    case ActionField::VariableValue: return action.variable_value;
    case ActionField::AudioChannel: return action.audio_channel;
    case ActionField::AudioOp: return action.audio_op;
    case ActionField::Slot: return action.slot;
    }
    return {};
}

void action_field_set(ir::Action& action, ActionField field, std::string value) {
    switch (field) {
    case ActionField::Speaker: action.speaker = std::move(value); break;
    case ActionField::Text: action.text = std::move(value); break;
    case ActionField::Voice: action.voice = std::move(value); break;
    case ActionField::ResourceId: action.resource_id = std::move(value); break;
    case ActionField::TargetNode: action.target_node = std::move(value); break;
    case ActionField::TrueNode: action.true_node = std::move(value); break;
    case ActionField::FalseNode: action.false_node = std::move(value); break;
    case ActionField::Expression: action.expression = std::move(value); break;
    case ActionField::VariableName: action.variable_name = std::move(value); break;
    case ActionField::VariableValue: action.variable_value = std::move(value); break;
    case ActionField::AudioChannel: action.audio_channel = std::move(value); break;
    case ActionField::AudioOp: action.audio_op = std::move(value); break;
    case ActionField::Slot: action.slot = std::move(value); break;
    }
}

// ---------------------------------------------------------------------------
// Append
// ---------------------------------------------------------------------------

AppendActionCommand::AppendActionCommand(ir::Scene* scene, std::string node_id,
                                         ir::Action action, std::size_t index)
    : scene_(scene), node_id_(std::move(node_id)), action_(std::move(action)), index_(index) {}

std::string AppendActionCommand::label() const {
    return std::string("添加 ") + ir::action_meta(action_.type).label_zh;
}

bool AppendActionCommand::execute() {
    ir::Node* node = resolve_node(scene_, node_id_);
    if (node == nullptr) return false;
    const std::size_t pos = index_ <= node->actions.size() ? index_ : node->actions.size();
    node->actions.insert(node->actions.begin() + static_cast<std::ptrdiff_t>(pos), action_);
    return true;
}

bool AppendActionCommand::undo() {
    ir::Node* node = resolve_node(scene_, node_id_);
    if (node == nullptr || index_ >= node->actions.size()) return false;
    node->actions.erase(node->actions.begin() + static_cast<std::ptrdiff_t>(index_));
    return true;
}

// ---------------------------------------------------------------------------
// Remove
// ---------------------------------------------------------------------------

RemoveActionCommand::RemoveActionCommand(ir::Scene* scene, std::string node_id, std::size_t index)
    : scene_(scene), node_id_(std::move(node_id)), index_(index) {}

std::string RemoveActionCommand::label() const {
    if (!captured_) return "删除指令";
    return std::string("删除 ") + ir::action_meta(removed_.type).label_zh;
}

bool RemoveActionCommand::execute() {
    ir::Node* node = resolve_node(scene_, node_id_);
    if (node == nullptr || index_ >= node->actions.size()) return false;
    removed_ = std::move(node->actions[index_]);
    captured_ = true;
    node->actions.erase(node->actions.begin() + static_cast<std::ptrdiff_t>(index_));
    return true;
}

bool RemoveActionCommand::undo() {
    ir::Node* node = resolve_node(scene_, node_id_);
    if (node == nullptr || index_ > node->actions.size()) return false;
    node->actions.insert(node->actions.begin() + static_cast<std::ptrdiff_t>(index_), removed_);
    return true;
}

// ---------------------------------------------------------------------------
// Move
// ---------------------------------------------------------------------------

MoveActionCommand::MoveActionCommand(ir::Scene* scene, std::string node_id, std::size_t from,
                                     std::size_t to)
    : scene_(scene), node_id_(std::move(node_id)), from_(from), to_(to) {}

std::string MoveActionCommand::label() const {
    return "移动指令";
}

// 把 from 位置的元素搬到 to 位置；undo 再搬回去。
// 抽成静态函数避免 execute/undo 两份重复的搬运代码。
namespace {

bool move_within(ir::Scene* scene, const std::string& node_id, std::size_t from, std::size_t to) {
    ir::Node* node = resolve_node(scene, node_id);
    if (node == nullptr) return false;
    const std::size_t count = node->actions.size();
    if (from >= count || to >= count) return false;
    if (from == to) return true;

    ir::Action moved = std::move(node->actions[from]);
    node->actions.erase(node->actions.begin() + static_cast<std::ptrdiff_t>(from));
    node->actions.insert(node->actions.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
    return true;
}

} // namespace

bool MoveActionCommand::execute() {
    return move_within(scene_, node_id_, from_, to_);
}

bool MoveActionCommand::undo() {
    return move_within(scene_, node_id_, to_, from_);
}

// ---------------------------------------------------------------------------
// Set field
// ---------------------------------------------------------------------------

SetActionFieldCommand::SetActionFieldCommand(ir::Scene* scene, std::string node_id,
                                             std::size_t action_index, ActionField field,
                                             std::string value)
    : scene_(scene), node_id_(std::move(node_id)), index_(action_index), field_(field),
      value_(std::move(value)) {}

std::string SetActionFieldCommand::label() const {
    return std::string("修改") + action_field_label(field_);
}

bool SetActionFieldCommand::execute() {
    ir::Action* action = resolve_action(scene_, node_id_, index_);
    if (action == nullptr) return false;
    if (!captured_) {
        old_value_ = action_field_get(*action, field_);
        captured_ = true;
    }
    action_field_set(*action, field_, value_);
    return true;
}

bool SetActionFieldCommand::undo() {
    ir::Action* action = resolve_action(scene_, node_id_, index_);
    if (action == nullptr) return false;
    action_field_set(*action, field_, old_value_);
    return true;
}

bool SetActionFieldCommand::merge_with(const Command& next) {
    const auto* other = dynamic_cast<const SetActionFieldCommand*>(&next);
    if (other == nullptr) return false;
    if (other->scene_ != scene_ || other->node_id_ != node_id_ || other->index_ != index_
        || other->field_ != field_) {
        return false;
    }
    // 只吸收最终值；old_value_ 保留本组第一条命令的原始值，撤销才能回到编辑前。
    value_ = other->value_;
    return true;
}

std::string SetActionFieldCommand::merge_key() const {
    return "action_field:" + node_id_ + ":" + std::to_string(index_) + ":"
        + std::to_string(static_cast<int>(field_));
}

// ---------------------------------------------------------------------------
// Set number
// ---------------------------------------------------------------------------

SetActionNumberCommand::SetActionNumberCommand(ir::Scene* scene, std::string node_id,
                                               std::size_t action_index, NumberField field,
                                               double value)
    : scene_(scene), node_id_(std::move(node_id)), index_(action_index), field_(field),
      value_(value) {}

std::string SetActionNumberCommand::label() const {
    return std::string("修改") + number_field_label(field_);
}

bool SetActionNumberCommand::execute() {
    ir::Action* action = resolve_action(scene_, node_id_, index_);
    if (action == nullptr) return false;
    if (!captured_) {
        old_value_ = number_field_get(*action, field_);
        captured_ = true;
    }
    number_field_set(*action, field_, value_);
    return true;
}

bool SetActionNumberCommand::undo() {
    ir::Action* action = resolve_action(scene_, node_id_, index_);
    if (action == nullptr) return false;
    number_field_set(*action, field_, old_value_);
    return true;
}

bool SetActionNumberCommand::merge_with(const Command& next) {
    const auto* other = dynamic_cast<const SetActionNumberCommand*>(&next);
    if (other == nullptr) return false;
    if (other->scene_ != scene_ || other->node_id_ != node_id_ || other->index_ != index_
        || other->field_ != field_) {
        return false;
    }
    value_ = other->value_;
    return true;
}

std::string SetActionNumberCommand::merge_key() const {
    // 与 SetActionFieldCommand 同一风格：节点 + 指令下标 + 字段，保证不同字段不会互相合并。
    return "set_action_num:" + node_id_ + "/" + std::to_string(index_) + "/"
        + std::to_string(static_cast<int>(field_));
}

// ---------------------------------------------------------------------------
// Set choice field
// ---------------------------------------------------------------------------

SetChoiceFieldCommand::SetChoiceFieldCommand(ir::Scene* scene, std::string node_id,
                                             std::size_t action_index, std::size_t choice_index,
                                             ChoiceField field, std::string value)
    : scene_(scene), node_id_(std::move(node_id)), action_index_(action_index),
      choice_index_(choice_index), field_(field), value_(std::move(value)) {}

std::string SetChoiceFieldCommand::label() const {
    return std::string("修改") + choice_field_label(field_);
}

bool SetChoiceFieldCommand::execute() {
    ir::Action* action = resolve_action(scene_, node_id_, action_index_);
    if (action == nullptr || choice_index_ >= action->choices.size()) return false;
    ir::Choice& choice = action->choices[choice_index_];
    if (!captured_) {
        old_value_ = choice_field_get(choice, field_);
        captured_ = true;
    }
    choice_field_set(choice, field_, value_);
    return true;
}

bool SetChoiceFieldCommand::undo() {
    ir::Action* action = resolve_action(scene_, node_id_, action_index_);
    if (action == nullptr || choice_index_ >= action->choices.size()) return false;
    choice_field_set(action->choices[choice_index_], field_, old_value_);
    return true;
}

bool SetChoiceFieldCommand::merge_with(const Command& next) {
    const auto* other = dynamic_cast<const SetChoiceFieldCommand*>(&next);
    if (other == nullptr) return false;
    if (other->scene_ != scene_ || other->node_id_ != node_id_
        || other->action_index_ != action_index_ || other->choice_index_ != choice_index_
        || other->field_ != field_) {
        return false;
    }
    value_ = other->value_;
    return true;
}

std::string SetChoiceFieldCommand::merge_key() const {
    return "set_choice_field:" + node_id_ + "/" + std::to_string(action_index_) + "/"
        + std::to_string(choice_index_) + "/" + std::to_string(static_cast<int>(field_));
}

// ---------------------------------------------------------------------------
// Add / remove choice
// ---------------------------------------------------------------------------

AddChoiceCommand::AddChoiceCommand(ir::Scene* scene, std::string node_id, std::size_t action_index)
    : scene_(scene), node_id_(std::move(node_id)), action_index_(action_index) {}

std::string AddChoiceCommand::label() const {
    return "添加选项";
}

bool AddChoiceCommand::execute() {
    ir::Action* action = resolve_action(scene_, node_id_, action_index_);
    if (action == nullptr) return false;
    // 首次执行追加到末尾；redo 沿用首次记录的下标（LIFO 保证该位置仍然有效）。
    if (!captured_) {
        index_ = action->choices.size();
        captured_ = true;
    }
    if (index_ > action->choices.size()) index_ = action->choices.size();
    action->choices.insert(action->choices.begin() + static_cast<std::ptrdiff_t>(index_), choice_);
    return true;
}

bool AddChoiceCommand::undo() {
    ir::Action* action = resolve_action(scene_, node_id_, action_index_);
    if (action == nullptr || index_ >= action->choices.size()) return false;
    action->choices.erase(action->choices.begin() + static_cast<std::ptrdiff_t>(index_));
    return true;
}

RemoveChoiceCommand::RemoveChoiceCommand(ir::Scene* scene, std::string node_id,
                                         std::size_t action_index, std::size_t choice_index)
    : scene_(scene), node_id_(std::move(node_id)), action_index_(action_index),
      choice_index_(choice_index) {}

std::string RemoveChoiceCommand::label() const {
    return "删除选项";
}

bool RemoveChoiceCommand::execute() {
    ir::Action* action = resolve_action(scene_, node_id_, action_index_);
    if (action == nullptr || choice_index_ >= action->choices.size()) return false;
    // 与 RemoveActionCommand 同款：先留一份副本，undo 才能原样插回文本 + 目标。
    removed_ = std::move(action->choices[choice_index_]);
    captured_ = true;
    action->choices.erase(action->choices.begin() + static_cast<std::ptrdiff_t>(choice_index_));
    return true;
}

bool RemoveChoiceCommand::undo() {
    ir::Action* action = resolve_action(scene_, node_id_, action_index_);
    if (action == nullptr || choice_index_ > action->choices.size()) return false;
    action->choices.insert(action->choices.begin() + static_cast<std::ptrdiff_t>(choice_index_),
                           removed_);
    return true;
}

// ---------------------------------------------------------------------------
// Set node title
// ---------------------------------------------------------------------------

SetNodeTitleCommand::SetNodeTitleCommand(ir::Scene* scene, std::string node_id,
                                         std::string new_title)
    : scene_(scene), node_id_(std::move(node_id)), title_(std::move(new_title)) {}

std::string SetNodeTitleCommand::label() const {
    return "修改节点标题";
}

bool SetNodeTitleCommand::execute() {
    ir::Node* node = resolve_node(scene_, node_id_);
    if (node == nullptr) return false;
    if (!captured_) {
        old_title_ = node->title;
        captured_ = true;
    }
    node->title = title_;
    return true;
}

bool SetNodeTitleCommand::undo() {
    ir::Node* node = resolve_node(scene_, node_id_);
    if (node == nullptr) return false;
    node->title = old_title_;
    return true;
}

// ---------------------------------------------------------------------------
// Set scene entry node
// ---------------------------------------------------------------------------

SetSceneEntryCommand::SetSceneEntryCommand(ir::Scene* scene, std::string node_id)
    : scene_(scene), node_id_(std::move(node_id)) {}

std::string SetSceneEntryCommand::label() const {
    return "设为场景入口";
}

bool SetSceneEntryCommand::execute() {
    if (scene_ == nullptr) return false;
    // 新入口必须真实存在，否则写进 entry_node 后运行时会找不到起点。
    if (scene_->find_node(node_id_) == nullptr) return false;
    if (!captured_) {
        old_entry_ = scene_->entry_node;
        captured_ = true;
    }
    scene_->entry_node = node_id_;
    return true;
}

bool SetSceneEntryCommand::undo() {
    if (scene_ == nullptr) return false;
    scene_->entry_node = old_entry_;
    return true;
}

// ---------------------------------------------------------------------------
// Set scene title
// ---------------------------------------------------------------------------

SetSceneTitleCommand::SetSceneTitleCommand(ir::Scene* scene, std::string new_title)
    : scene_(scene), title_(std::move(new_title)) {}

std::string SetSceneTitleCommand::label() const {
    return "重命名场景";
}

bool SetSceneTitleCommand::execute() {
    if (scene_ == nullptr) return false;
    if (!captured_) {
        old_title_ = scene_->title;
        captured_ = true;
    }
    scene_->title = title_;
    return true;
}

bool SetSceneTitleCommand::undo() {
    if (scene_ == nullptr) return false;
    scene_->title = old_title_;
    return true;
}

// ---------------------------------------------------------------------------
// Set entry scene (project-level)
// ---------------------------------------------------------------------------

SetEntrySceneCommand::SetEntrySceneCommand(ir::Project* project, std::string scene_id)
    : project_(project), scene_id_(std::move(scene_id)) {}

std::string SetEntrySceneCommand::label() const {
    return "设为入口场景";
}

bool SetEntrySceneCommand::execute() {
    if (project_ == nullptr) return false;
    // 新入口场景必须真实存在，否则运行时找不到起点。
    if (project_->find_scene(scene_id_) == nullptr) return false;
    if (!captured_) {
        old_scene_ = project_->entry_scene;
        captured_ = true;
    }
    project_->entry_scene = scene_id_;
    return true;
}

bool SetEntrySceneCommand::undo() {
    if (project_ == nullptr) return false;
    project_->entry_scene = old_scene_;
    return true;
}

} // namespace gal::editor::core
