#include "gal/ui_imgui/theme_manager.h"

#include "gal/util/color_util.h"

namespace gal::ui_imgui {

ImVec4 ThemeManager::to_vec4(std::uint32_t rgba) {
    return gal::util::theme_to_imvec4(rgba);
}

void ThemeManager::apply(float dpi_scale) {
    if (dpi_scale <= 0.0f) dpi_scale = 1.0f;

    ImGuiStyle& style = ImGui::GetStyle();
    const auto s = [&](int value) { return static_cast<float>(value) * dpi_scale; };

    style.WindowRounding = s(theme_.radius_md);
    style.ChildRounding = s(theme_.radius_sm);
    style.FrameRounding = s(theme_.radius_sm);
    style.PopupRounding = s(theme_.radius_md);
    style.GrabRounding = s(theme_.radius_sm);
    style.TabRounding = s(theme_.radius_sm);
    style.ScrollbarRounding = s(theme_.radius_pill);

    style.WindowPadding = ImVec2(s(theme_.space_sm), s(theme_.space_sm));
    style.FramePadding = ImVec2(s(theme_.space_sm), s(theme_.space_xs));
    style.CellPadding = ImVec2(s(theme_.space_sm), s(theme_.space_xs));
    style.ItemSpacing = ImVec2(s(theme_.space_sm), s(theme_.space_sm));
    style.ItemInnerSpacing = ImVec2(s(theme_.space_xs), s(theme_.space_xs));
    style.IndentSpacing = s(theme_.space_lg);
    style.ScrollbarSize = s(theme_.icon_size_lg);
    style.GrabMinSize = s(theme_.icon_size_md);
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_None;

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgPanel));
    c[ImGuiCol_ChildBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgSurface));
    c[ImGuiCol_PopupBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgRaised));
    c[ImGuiCol_Border] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderDefault));
    c[ImGuiCol_Text] = to_vec4(theme_.color(gal::ui::ThemeColor::TextPrimary));
    c[ImGuiCol_TextDisabled] = to_vec4(theme_.color(gal::ui::ThemeColor::TextTertiary));
    c[ImGuiCol_FrameBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgInput));
    c[ImGuiCol_FrameBgHovered] = to_vec4(theme_.color(gal::ui::ThemeColor::BgHover));
    c[ImGuiCol_FrameBgActive] = to_vec4(theme_.color(gal::ui::ThemeColor::BgActive));
    c[ImGuiCol_TitleBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgPanel));
    c[ImGuiCol_TitleBgActive] = to_vec4(theme_.color(gal::ui::ThemeColor::BgRaised));
    c[ImGuiCol_MenuBarBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgRaised));
    c[ImGuiCol_ScrollbarBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgPanel));
    c[ImGuiCol_ScrollbarGrab] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderStrong));
    c[ImGuiCol_ScrollbarGrabHovered] = to_vec4(theme_.color(gal::ui::ThemeColor::BgHover));
    c[ImGuiCol_ScrollbarGrabActive] = to_vec4(theme_.color(gal::ui::ThemeColor::BgActive));
    c[ImGuiCol_CheckMark] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentPrimary));
    c[ImGuiCol_SliderGrab] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentPrimary));
    c[ImGuiCol_SliderGrabActive] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentActive));
    c[ImGuiCol_Button] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentPrimary));
    c[ImGuiCol_ButtonHovered] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentHover));
    c[ImGuiCol_ButtonActive] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentActive));
    c[ImGuiCol_Header] = to_vec4(theme_.color(gal::ui::ThemeColor::BgSelected));
    c[ImGuiCol_HeaderHovered] = to_vec4(theme_.color(gal::ui::ThemeColor::BgHover));
    c[ImGuiCol_HeaderActive] = to_vec4(theme_.color(gal::ui::ThemeColor::BgActive));
    c[ImGuiCol_Separator] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderDefault));
    c[ImGuiCol_SeparatorHovered] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderStrong));
    c[ImGuiCol_SeparatorActive] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentPrimary));
    c[ImGuiCol_ResizeGrip] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderStrong));
    c[ImGuiCol_ResizeGripHovered] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentHover));
    c[ImGuiCol_ResizeGripActive] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentActive));
    c[ImGuiCol_TableHeaderBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgRaised));
    c[ImGuiCol_TableBorderStrong] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderStrong));
    c[ImGuiCol_TableRowBg] = to_vec4(theme_.color(gal::ui::ThemeColor::BgSurface));
    c[ImGuiCol_TableRowBgAlt] = to_vec4(theme_.color(gal::ui::ThemeColor::BgPanel));
    c[ImGuiCol_TextSelectedBg] = to_vec4(theme_.color(gal::ui::ThemeColor::AccentSubtle));
    c[ImGuiCol_NavHighlight] = to_vec4(theme_.color(gal::ui::ThemeColor::BorderFocus));

    dirty_ = false;
}

} // namespace gal::ui_imgui
