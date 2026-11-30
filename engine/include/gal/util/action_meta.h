#pragma once

// ---------------------------------------------------------------------------
// ActionType 的单一真相源。
// 类型名（JSON 序列化名）、中文标签、编辑器节点色以前散落在 ir_document.cpp
// 与 dialogue_editor_panel.cpp 两处 switch / 数组里，现已合并到下面这张表。
//
// 注意：action_type_name / action_type_from_name 的声明在 ir_document.h，
// 实现仍放在 ir_document.cpp（仅改为查表），以免两个头文件定义同名 inline 函数
// 造成重定义冲突。本头文件只提供表和 action_meta() 查询。
// ---------------------------------------------------------------------------

#include "gal/ir/ir_document.h"

#include <cstddef>

namespace gal::ir {

struct ActionMetaEntry {
    ActionType type;
    const char* name;      // JSON / 表达式中使用的稳定英文标识
    const char* label_zh;  // UI 中文标签
    int color_hex;         // 0xRRGGBB，编辑器类型圆点用色
};

inline constexpr ActionMetaEntry kActionMeta[] = {
    {ActionType::Say,         "say",          "对白", 0x60A5FA},
    {ActionType::Choice,      "choice",       "选项", 0xA78BFA},
    {ActionType::Jump,        "jump",         "跳转", 0x94A3B8},
    {ActionType::SetVariable, "set_variable", "变量", 0xFACC15},
    {ActionType::Condition,   "condition",    "条件", 0x4ADE80},
    {ActionType::Background,  "background",   "背景", 0x38BDF8},
    {ActionType::Sprite,      "sprite",       "立绘", 0xF472B6},
    {ActionType::Audio,       "audio",        "音频", 0xFB923C},
    {ActionType::Wait,        "wait",         "等待", 0xA3A3A3},
    {ActionType::End,         "end",          "结束", 0xEF4444},
};

inline constexpr std::size_t kActionMetaCount =
    sizeof(kActionMeta) / sizeof(kActionMeta[0]);

// 查不到时回退到表首项（Say），与旧 switch 的 default 行为一致。
inline constexpr const ActionMetaEntry& action_meta(ActionType type) {
    for (const ActionMetaEntry& entry : kActionMeta) {
        if (entry.type == type) return entry;
    }
    return kActionMeta[0];
}

} // namespace gal::ir
