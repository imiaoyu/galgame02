#pragma once

// ---------------------------------------------------------------------------
// 资源注册与路径解析（纯数据层，不引用 ImGui / SDL3）。
//   - 从 IR Project.resources 建立 id -> Resource 索引
//   - 已注册 id 解析为 root + resource.path；未注册但形似路径的字符串原样透传
//   - 缺失资源由 placeholder_tint 提供稳定占位色，供渲染层降级显示
// ---------------------------------------------------------------------------

#include <map>
#include <string>

#include "gal/ir/ir_document.h"

namespace gal::game {

class ResourceManager {
public:
    // 用工程资源表重建索引（旧索引被清空）。
    void register_project(const ir::Project& project);

    // 设置资源根目录，默认 "assets/"。
    void set_root(const std::string& root_dir);

    // 已注册 id -> root + path；未注册但形似路径 -> 原串；否则空串。
    std::string resolve(const std::string& resource_id) const;

    // 资源 id（或路径样式字符串）解析后文件是否可读。
    bool exists(const std::string& resource_id) const;

    // 已注册资源返回 type（"image" / "audio"），否则空串。
    std::string type_of(const std::string& resource_id) const;

    // 缺失占位色：hash 映射到 8 色柔和调色板，返回 IM_COL32 布局的 RGBA。
    static unsigned int placeholder_tint(const std::string& resource_id);

    const std::map<std::string, ir::Resource>& index() const;

private:
    static bool looks_like_path(const std::string& text);
    static std::string join_path(const std::string& root, const std::string& path);

    std::string root_dir_ = "assets/";
    std::map<std::string, ir::Resource> index_;
};

} // namespace gal::game
