#pragma once

// ---------------------------------------------------------------------------
// 资源引用字段控件（asset_ref）：Inspector / 剧情编辑 / 角色面板共用的一个控件，
// 在手填资源 id 的基础上补齐三件事，消除「凭记忆敲 id、填错无提示」的痛点：
//   1. 拖拽赋值 —— 从资源浏览器拖一个资源项放到本字段上，自动填入该资源 id
//      （ImGui DragDrop，payload 类型 kResourceDragPayload，内容是资源 id 字符串）。
//   2. 缩略图预览 —— 图片资源显示 TextureManager 解码的 GL 纹理缩略图；
//      音频资源显示音符占位；查不到纹理时回退占位色块，绝不报错。
//   3. 缺失提示 —— id 不在工程资源表（Project::resources）里时，输入框描边/文字
//      变红并提示「资源不存在」，让作者一眼看出填错了。
//
// 依赖倒置：控件只认识 gal::ir::Project（查资源表）与一个缩略图查询回调，不直接
// 持有 TextureManager / ResourceManager。宿主（editor_app）把
// 「resource_id -> 解析路径 -> 解码纹理」的管线封成一个回调注入进来，与
// ui_designer_panel 的 set_texture_lookup 同一套模式。这样控件可脱离 GL 单独编译。
// ---------------------------------------------------------------------------

#include "gal/ir/ir_document.h"

#include <functional>
#include <string>

namespace gal::editor::ui_imgui {

// 拖放 payload 的稳定类型标识：资源浏览器(source) 与资源字段(target) 必须一致。
constexpr const char* kResourceDragPayload = "GAL_RESOURCE_ID";

// 缩略图查询结果。gl_texture == 0 表示没有可用纹理（调用方回退占位色块）。
struct AssetThumbnail {
    unsigned int gl_texture = 0; // OpenGL 纹理 ID（0 = 无）
    int width = 0;
    int height = 0;

    bool valid() const { return gl_texture != 0; }
};

// 缩略图查询回调：给定资源 id，返回解码后的纹理（查不到 / 解码失败返回无效项）。
// 宿主实现通常是「resources_.resolve(id) -> textures_.load(path)」，与预览/实机同源。
using AssetThumbnailLookup = std::function<AssetThumbnail(const std::string& resource_id)>;

// 在工程资源表里按 id 查资源。查不到返回 nullptr（即「资源不存在」）。纯查询、无副作用，
// 不碰 ImGui，便于单测（test_asset_drawer_*）。定义为 inline：测试目标只链接 gal_core、
// 不含 widgets_asset.cpp，inline 可让它直接从头文件取到定义而无需链接。
inline const gal::ir::Resource* find_resource(const gal::ir::Project& project,
                                              const std::string& resource_id) {
    if (resource_id.empty()) return nullptr;
    for (const gal::ir::Resource& r : project.resources) {
        if (r.id == resource_id) return &r;
    }
    return nullptr;
}

// 资源引用字段控件（标签在左，值 + 缩略图在右/下）。
//
//   label        字段标签（如「背景资源 id」）。
//   resource_id  资源 id（就地编辑；拖拽赋值也写回这里）。
//   project      工程数据，用于判断 id 是否存在于资源表 + 取资源类型（图片/音频）。
//   thumbnail    缩略图查询回调（可为空：为空时只显示占位色块）。
//   id           控件 id 后缀（同一面板多个字段要唯一，如 "##value" / "##sprite"）。
//
// 返回 true 表示 resource_id 在本帧发生了变化（手动编辑失焦提交，或拖拽赋值成功），
// 调用方据此派发可撤销命令。变化是「一次性」的：拖拽赋值只在一帧返回 true，
// 因此调用方按 before/after 直接提交即可，不需要像文本输入那样做 pending 缓冲。
bool asset_ref_field(const char* label, std::string* resource_id,
                     const gal::ir::Project& project,
                     const AssetThumbnailLookup& thumbnail, const char* id);

} // namespace gal::editor::ui_imgui
