#pragma once

#include "gal/ui/theme.h"

#include "imgui.h"

#include <cstdint>

namespace gal::ui_imgui {

// 把语义 token 映射到 ImGuiStyle。
// 约定：ImGui 原生调用只允许出现在本文件与 widgets.h 中，业务面板一律走包装层。
class ThemeManager {
public:
    void set_theme(const gal::ui::Theme& theme) {
        theme_ = theme;
        dirty_ = true;
    }

    const gal::ui::Theme& theme() const { return theme_; }

    // dpi_scale 用于缩放间距、圆角与字号；字体需要在 ImGui 适配层另行按 DPI 重建 atlas
    void apply(float dpi_scale = 1.0f);

    bool dirty() const { return dirty_; }
    void clear_dirty() { dirty_ = false; }

    // ImGui 需要 ABGR 顺序的分量浮点
    static ImVec4 to_vec4(std::uint32_t rgba);

private:
    gal::ui::Theme theme_ = gal::ui::Theme::builtin_dark();
    bool dirty_ = true;
};

} // namespace gal::ui_imgui
