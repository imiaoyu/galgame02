#pragma once

#include "gal/ui/theme.h"

#include "imgui.h"

#include <string>

namespace gal::editor::ui_imgui {

// 控件包装层：把 ImGui 原生调用收拢到一处，保证"业务代码不直接碰 ImGuiCol_*"。
// 所有间距、圆角、颜色都来自 gal::ui::Theme 的 token。
class Ui {
public:
    explicit Ui(const gal::ui::Theme& theme) : theme_(theme) {}

    void section(const std::string& title) const;
    void separator() const;
    void text_primary(const std::string& text) const;
    void text_secondary(const std::string& text) const;
    void text_disabled(const std::string& text) const;

    bool button(const std::string& label, const std::vector<std::string>& args = {});
    bool checkbox(const std::string& label, bool* value);
    bool input_text(const std::string& label, std::string* value);
    bool input_int(const std::string& label, int* value, int min_value, int max_value);
    bool input_float(const std::string& label, float* value, float min_value, float max_value);
    bool combo(const std::string& label, int* current, const std::vector<std::string>& items);

    // 属性网格：左列标签右列控件，返回值表示本帧是否有改动
    bool property_label(const std::string& label, bool enabled = true);

    const gal::ui::Theme& theme() const { return theme_; }

private:
    const gal::ui::Theme& theme_;
};

} // namespace gal::editor::ui_imgui
