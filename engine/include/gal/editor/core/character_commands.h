#pragma once

// ---------------------------------------------------------------------------
// 角色级编辑命令：新增 / 删除 / 改字段。
//
// 角色（ir::Character）存在 Project::characters 里，是工程级数据。此前角色只
// 硬编码在 demo 头文件里，加角色要改源码重编译。本组命令把角色的增删改纳入
// CommandBus，让角色面板的所有编辑都可撤销。
//
// 定位方式：Project* + characters 下标。Project 对象在 EditorApp 里是按值成员、
// 整体重载示例工程时是原地赋值（project_ = make_sample_project()），对象地址
// 不变，因此 Project* 不会像 Scene* 那样在重载后悬空。下标语义与 action 命令
// 一致：以执行时刻的 characters 为准，命令栈 LIFO 保证 undo 时下标重新有效。
// ---------------------------------------------------------------------------

#include "gal/editor/core/command_bus.h"
#include "gal/ir/ir_document.h"

#include <cstddef>
#include <string>

namespace gal::editor::core {

// 可被命令化修改的角色字符串字段。
// 枚举值只用于进程内 merge_key，不落盘，追加成员不影响老工程。
enum class CharacterField {
    Id,
    Name,
    Color,
    Sprite,
    Description,
};

const char* character_field_label(CharacterField field);
std::string character_field_get(const ir::Character& character, CharacterField field);
void character_field_set(ir::Character& character, CharacterField field, std::string value);

// 在末尾追加一个角色。undo 按下标删除已插入的那一项。
class AddCharacterCommand : public Command {
public:
    AddCharacterCommand(ir::Project* project, ir::Character character);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    ir::Project* project_ = nullptr;
    ir::Character character_;
    std::size_t index_ = 0; // 实际插入位置，首次 execute 时确定为当时列表末尾
    bool captured_ = false;
};

// 删除一个角色；保存被删项，undo 原样插回原下标。
class RemoveCharacterCommand : public Command {
public:
    RemoveCharacterCommand(ir::Project* project, std::size_t index);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

    // 删除前统计"有多少处对白引用此角色"，供面板弹出确认提示。返回 -1 表示下标越界。
    static int count_references_at(const ir::Project& project, std::size_t index);

private:
    ir::Project* project_ = nullptr;
    std::size_t index_ = 0;
    ir::Character removed_;
    bool captured_ = false;
};

// 改单个角色字段。连续输入通过 merge_key 合并成一条撤销记录。
class SetCharacterFieldCommand : public Command {
public:
    SetCharacterFieldCommand(ir::Project* project, std::size_t index,
                             CharacterField field, std::string value);

    std::string label() const override;
    bool execute() override;
    bool undo() override;
    bool merge_with(const Command& next) override;
    std::string merge_key() const override;

private:
    ir::Project* project_ = nullptr;
    std::size_t index_ = 0;
    CharacterField field_ = CharacterField::Name;
    std::string value_;
    std::string old_value_;
    bool captured_ = false;
};

} // namespace gal::editor::core
