#include "gal/editor/core/character_commands.h"

#include "gal/ir/ir_document.h"

#include <utility>

namespace gal::editor::core {

namespace {

// 统一的角色解析入口：下标越界时返回 nullptr，命令据此安全失败而不是写野内存。
ir::Character* resolve_character(ir::Project* project, std::size_t index) {
    if (project == nullptr || index >= project->characters.size()) return nullptr;
    return &project->characters[index];
}

} // namespace

const char* character_field_label(CharacterField field) {
    switch (field) {
    case CharacterField::Id: return "角色 id";
    case CharacterField::Name: return "显示名";
    case CharacterField::Color: return "颜色";
    case CharacterField::Sprite: return "立绘";
    case CharacterField::Description: return "描述";
    }
    return "字段";
}

std::string character_field_get(const ir::Character& character, CharacterField field) {
    switch (field) {
    case CharacterField::Id: return character.id;
    case CharacterField::Name: return character.name;
    case CharacterField::Color: return character.color;
    case CharacterField::Sprite: return character.sprite;
    case CharacterField::Description: return character.description;
    }
    return {};
}

void character_field_set(ir::Character& character, CharacterField field, std::string value) {
    switch (field) {
    case CharacterField::Id: character.id = std::move(value); break;
    case CharacterField::Name: character.name = std::move(value); break;
    case CharacterField::Color: character.color = std::move(value); break;
    case CharacterField::Sprite: character.sprite = std::move(value); break;
    case CharacterField::Description: character.description = std::move(value); break;
    }
}

// ---------------------------------------------------------------------------
// Add
// ---------------------------------------------------------------------------

AddCharacterCommand::AddCharacterCommand(ir::Project* project, ir::Character character)
    : project_(project), character_(std::move(character)) {}

std::string AddCharacterCommand::label() const {
    return "新增角色";
}

bool AddCharacterCommand::execute() {
    if (project_ == nullptr) return false;
    // 首次执行追加到末尾；redo 沿用首次记录的下标（LIFO 保证该位置仍然有效）。
    if (!captured_) {
        index_ = project_->characters.size();
        captured_ = true;
    }
    if (index_ > project_->characters.size()) index_ = project_->characters.size();
    project_->characters.insert(
        project_->characters.begin() + static_cast<std::ptrdiff_t>(index_), character_);
    return true;
}

bool AddCharacterCommand::undo() {
    if (project_ == nullptr || index_ >= project_->characters.size()) return false;
    project_->characters.erase(
        project_->characters.begin() + static_cast<std::ptrdiff_t>(index_));
    return true;
}

// ---------------------------------------------------------------------------
// Remove
// ---------------------------------------------------------------------------

RemoveCharacterCommand::RemoveCharacterCommand(ir::Project* project, std::size_t index)
    : project_(project), index_(index) {}

std::string RemoveCharacterCommand::label() const {
    if (!captured_) return "删除角色";
    return "删除角色 " + removed_.name;
}

int RemoveCharacterCommand::count_references_at(const ir::Project& project, std::size_t index) {
    if (index >= project.characters.size()) return -1;
    return ir::count_speaker_references(project, project.characters[index].name);
}

bool RemoveCharacterCommand::execute() {
    ir::Character* character = resolve_character(project_, index_);
    if (character == nullptr) return false;
    // 与 RemoveActionCommand 同款：先留一份副本，undo 才能原样插回整个角色。
    removed_ = std::move(*character);
    captured_ = true;
    project_->characters.erase(
        project_->characters.begin() + static_cast<std::ptrdiff_t>(index_));
    return true;
}

bool RemoveCharacterCommand::undo() {
    if (project_ == nullptr || index_ > project_->characters.size()) return false;
    project_->characters.insert(
        project_->characters.begin() + static_cast<std::ptrdiff_t>(index_), removed_);
    return true;
}

// ---------------------------------------------------------------------------
// Set field
// ---------------------------------------------------------------------------

SetCharacterFieldCommand::SetCharacterFieldCommand(ir::Project* project, std::size_t index,
                                                   CharacterField field, std::string value)
    : project_(project), index_(index), field_(field), value_(std::move(value)) {}

std::string SetCharacterFieldCommand::label() const {
    return std::string("修改") + character_field_label(field_);
}

bool SetCharacterFieldCommand::execute() {
    ir::Character* character = resolve_character(project_, index_);
    if (character == nullptr) return false;
    if (!captured_) {
        old_value_ = character_field_get(*character, field_);
        captured_ = true;
    }
    character_field_set(*character, field_, value_);
    return true;
}

bool SetCharacterFieldCommand::undo() {
    ir::Character* character = resolve_character(project_, index_);
    if (character == nullptr) return false;
    character_field_set(*character, field_, old_value_);
    return true;
}

bool SetCharacterFieldCommand::merge_with(const Command& next) {
    const auto* other = dynamic_cast<const SetCharacterFieldCommand*>(&next);
    if (other == nullptr) return false;
    if (other->project_ != project_ || other->index_ != index_ || other->field_ != field_) {
        return false;
    }
    // 只吸收最终值；old_value_ 保留本组第一条命令的原始值，撤销才能回到编辑前。
    value_ = other->value_;
    return true;
}

std::string SetCharacterFieldCommand::merge_key() const {
    // 与 SetActionFieldCommand 同一风格：角色下标 + 字段，保证不同字段不会互相合并。
    return "character_field:" + std::to_string(index_) + ":"
        + std::to_string(static_cast<int>(field_));
}

} // namespace gal::editor::core
