#pragma once

#include "imgui.h"

#include <string>

namespace gal::ui_imgui {

// 为 ImGui 加载带 CJK 字形的字体。
// 构造时不访问文件系统；真正的探测与加载发生在 load()。
class FontManager {
public:
    FontManager() = default;

    // 探测候选字体路径，加载第一个存在的文件并设为默认字体。
    // 返回 false 时 io.Fonts 未被改动，loaded_path() 为空。
    bool load(ImGuiIO& io, float font_size);

    bool loaded() const { return loaded_; }
    const std::string& loaded_path() const { return loaded_path_; }

private:
    bool loaded_ = false;
    std::string loaded_path_;
};

} // namespace gal::ui_imgui
