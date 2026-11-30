#pragma once

// ---------------------------------------------------------------------------
// 真实图片 -> OpenGL 纹理管理（仅依赖 GL + stb_image，不引用 ImGui / SDL3）。
//   - 背景 JPG / 立绘 PNG 解码为 RGBA 纹理，供运行时渲染。
//   - 按路径缓存；同路径重复 load 返回同一份缓存，map 节点稳定。
// ---------------------------------------------------------------------------

#include <cstddef>
#include <map>
#include <string>

namespace gal::game {

struct TextureInfo {
    unsigned int gl_texture = 0;  // OpenGL 纹理 ID
    int width = 0;
    int height = 0;
    bool has_alpha = false;       // 源图是否带 alpha 通道（如 PNG 透明立绘）
    bool valid() const { return gl_texture != 0; }
};

class TextureManager {
public:
    ~TextureManager();  // 删除所有 GL 纹理

    // 加载图片文件为纹理；失败返回 valid()==false 的无效项。同路径重复调用返回缓存。
    const TextureInfo* load(const std::string& file_path);

    // 查缓存；未加载过返回 nullptr。
    const TextureInfo* find(const std::string& file_path) const;

    // 删除所有纹理并清空缓存。
    void clear();

    std::size_t cache_size() const;

private:
    std::map<std::string, TextureInfo> cache_;
};

} // namespace gal::game
