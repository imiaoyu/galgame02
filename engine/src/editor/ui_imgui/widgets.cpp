#include "gal/editor/ui_imgui/widgets.h"

#include "gal/util/color_util.h"

#include "imgui_stdlib.h"

#include <algorithm>

namespace gal::editor::ui_imgui {
namespace {

ImVec4 color_of(const gal::ui::Theme& theme, gal::ui::ThemeColor token) {
    return gal::util::theme_to_imvec4(theme.color(token));
}

} // namespace

void Ui::section(const std::string& title) const {
    ImGui::PushStyleColor(ImGuiCol_Text, color_of(theme_, gal::ui::ThemeColor::TextSecondary));
    ImGui::TextUnformatted(title.c_str());
    ImGui::PopStyleColor();
    ImGui::Separator();
}

void Ui::separator() const {
    ImGui::Separator();
}

void Ui::text_primary(const std::string& text) const {
    ImGui::TextUnformatted(text.c_str());
}

void Ui::text_secondary(const std::string& text) const {
    ImGui::PushStyleColor(ImGuiCol_Text, color_of(theme_, gal::ui::ThemeColor::TextSecondary));
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
}

void Ui::text_disabled(const std::string& text) const {
    ImGui::PushStyleColor(ImGuiCol_Text, color_of(theme_, gal::ui::ThemeColor::TextDisabled));
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
}

bool Ui::button(const std::string& label, const std::vector<std::string>& args) {
    std::string full = label;
    for (const auto& arg : args) {
        full += "###";
        full += arg;
    }
    return ImGui::Button(full.c_str(), ImVec2(0.0f, 0.0f));
}

bool Ui::checkbox(const std::string& label, bool* value) {
    return ImGui::Checkbox(label.c_str(), value);
}

bool Ui::input_text(const std::string& label, std::string* value) {
    return ImGui::InputText(label.c_str(), value);
}

bool Ui::input_int(const std::string& label, int* value, int min_value, int max_value) {
    const bool edited = ImGui::InputInt(label.c_str(), value, 1, 10);
    // ImGui::InputInt 没有带 min/max 的重载，原先 min_value/max_value 被直接忽略。
    // 这里在编辑后显式 clamp 回写，确保调用方约定的范围真正生效。
    if (edited && value != nullptr && min_value <= max_value) {
        *value = std::clamp(*value, min_value, max_value);
    }
    return edited;
}

bool Ui::input_float(const std::string& label, float* value, float min_value, float max_value) {
    const bool edited = ImGui::InputFloat(label.c_str(), value, 0.0f, 0.0f, "%.3f");
    // 同上：InputFloat 也不支持范围参数，编辑后显式 clamp 回写。
    if (edited && value != nullptr && min_value <= max_value) {
        *value = std::clamp(*value, min_value, max_value);
    }
    return edited;
}

bool Ui::combo(const std::string& label, int* current, const std::vector<std::string>& items) {
    std::vector<const char*> pointers;
    pointers.reserve(items.size());
    for (const auto& item : items) pointers.push_back(item.c_str());
    return ImGui::Combo(label.c_str(), current, pointers.data(), static_cast<int>(pointers.size()));
}

bool Ui::property_label(const std::string& label, bool enabled) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.c_str());
    ImGui::SameLine(0.0f, theme_.space_lg);
    ImGui::SetNextItemWidth(-1.0f);
    return enabled;
}

} // namespace gal::editor::ui_imgui
