#pragma once

// ---------------------------------------------------------------------------
// 资源（Project::resources）级编辑命令 + 导入所需的纯函数。
//
// 背景：作者创作第一步是"把背景图/立绘/BGM 从磁盘导进来"，但此前资源表只能靠
// 手改 project.gal.json 增加——创作流程的头号断点。这里把"新增一条资源"命令化，
// 走 CommandBus 可撤销；并把 id 生成 / 类型判定 / 重名处理拆成纯函数，便于单测。
//
// 纯数据层约束：本文件不依赖 ImGui / SDL3，与 node_commands / action_commands 同级。
// 文件对话框（SDL3）与磁盘复制属于 UI 层，见 asset_browser_panel.cpp。
// ---------------------------------------------------------------------------

#include "gal/editor/core/command_bus.h"
#include "gal/ir/ir_document.h"

#include <string>

namespace gal::editor::core {

// 按扩展名判定资源类型（大小写不敏感）：
//   .png / .jpg / .jpeg        -> "image"
//   .mp3 / .ogg / .wav         -> "audio"
//   其它 / 无扩展名             -> ""（空串表示不支持，调用方应跳过该文件）
std::string resource_type_from_extension(const std::string& file_name);

// 从完整路径或文件名中取"最后一段"（去掉目录分隔符）。兼容 '/' 与 '\\'。
std::string asset_base_name(const std::string& path);

// 由文件名推导资源 id：去目录、去扩展名，把空格/标点等非法字符替换为 '_'，
// 保留中文（工程本身支持 UTF-8 中文资源 id 与路径）。结果保证非空（退化时给 "asset"）。
// 注意：本函数不保证唯一，唯一性由 make_unique_resource_id 负责。
std::string sanitize_resource_id(const std::string& file_name);

// 在 sanitize_resource_id 基础上保证全工程唯一：若与现有资源 id 冲突，追加 "_2"、"_3"…
// project 传当前工程（读取其 resources 表查重）。
std::string make_unique_resource_id(const std::string& file_name,
                                    const gal::ir::Project& project);

// 向工程资源表追加一条资源；undo 时按下标移除（**不删除已复制到 assets/ 的文件**，
// 因为同一批资源可能已被其它节点引用，删文件会造成悬空引用，且撤销只是想回到
// "没导入这条记录"的状态，磁盘上的素材留着对作者无害）。
class AddResourceCommand : public Command {
public:
    AddResourceCommand(gal::ir::Project* project, gal::ir::Resource resource);

    std::string label() const override;
    bool execute() override;
    bool undo() override;

private:
    gal::ir::Project* project_ = nullptr;
    gal::ir::Resource resource_;
    // execute 时记录的实际插入下标，undo 按它移除；命令栈 LIFO 保证 redo 时下标仍有效。
    std::size_t index_ = 0;
    bool captured_ = false;
};

} // namespace gal::editor::core