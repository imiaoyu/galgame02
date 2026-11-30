#include "gal/game/game_page.h"

#include "gal/game/game_draw.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gal::game {

namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;

// 参考图采样（1268×714）：页面底色 #00337E -> #011E62 的深蓝渐变、
// 记录页标题带 #00ADBE、状态栏 #0F9BB2、菜单条纯白。
// 这些属于"作品视觉"而不是编辑器主题（SP 主题的 BgApp 接近白，用它铺底会把
// 白卡片、白底栏全糊成一片），所以按实测值写死在这一个文件里；
// Theme 仍然决定菜单文字、悬停、强调色等交互色。
constexpr ImU32 kPageTop = IM_COL32(0, 51, 126, 246);
constexpr ImU32 kPageBottom = IM_COL32(1, 30, 98, 246);
constexpr ImU32 kBrandCyan = draw::brand_cyan(236);
constexpr ImU32 kStatusCyan = IM_COL32(15, 155, 178, 232);

constexpr float kHeaderHFrac = 63.0f / 714.0f; // 标题带 63px
constexpr float kMenuHFrac = 65.0f / 714.0f;   // 菜单条 65px
constexpr float kStatusHFrac = 48.0f / 714.0f; // 状态栏 48px（仅设置页用）
constexpr float kPadXFrac = 29.0f / 1268.0f;   // 左右边距 29px

} // namespace

PageMetrics page_metrics(float w, float h) {
    PageMetrics m;
    m.w = w;
    m.h = h;
    m.pad_x = w * kPadXFrac;
    m.header_h = h * kHeaderHFrac;
    m.menu_h = h * kMenuHFrac;
    m.menu_y = h - m.menu_h;
    m.status_h = h * kStatusHFrac;
    m.status_y = m.menu_y - m.status_h;
    m.body_top = m.header_h;
    m.body_bottom = m.menu_y;
    return m;
}

bool begin_page(const char* window_id, bool* visible, const char* title, const Theme& theme,
                const PageMetrics& m, PageHeaderStyle style, float* title_end_x) {
    const ImVec2 view(m.w, m.h);
    if (view.x < 8.0f || view.y < 8.0f) return false;

    // 铺满视口：不居中、不浮动、不跟随 imgui.ini 的旧尺寸。
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(view, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
        | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar
        | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::Begin(window_id, visible, flags)) {
        // Begin 折叠时必须自己配平，调用方约定不再调用 end_page()。
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(5);
        return false;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    if (style == PageHeaderStyle::Bare || style == PageHeaderStyle::Overlay) {
        // 回看页要能看见背后的立绘/背景：只压一层深青色，不铺实底。
        // 244 而不是更低：舞台的对白与功能栏仍在下面绘制，压得太浅会透出来变鬼影；
        // 244 时立绘只剩极淡的轮廓，既保留"覆盖在画面上"的感觉又不干扰阅读。
        // 暂停菜单（Overlay）比回看浅一档：玩家需要认出"我停在哪句台词上"。
        const int alpha = style == PageHeaderStyle::Bare ? 244 : 218;
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), view, IM_COL32(6, 42, 58, alpha));
        if (title_end_x != nullptr) *title_end_x = 0.0f;
        return true;
    }

    // 全屏底色：深蓝竖向渐变 + 水纹 + 极淡高光。遮住游戏画面（参考图是实底页），
    // 但保留一点明暗层次，避免变成一块纯色板。标题画面（Blank）用同一份底，
    // 只是标题排版由画面自己决定。
    dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), view, kPageTop, kPageTop, kPageBottom,
                                kPageBottom);
    draw::draw_waves(dl, view, m.header_h, m.pad_x, IM_COL32(255, 255, 255, 10));
    dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), view, IM_COL32(255, 255, 255, 14),
                                IM_COL32(255, 255, 255, 5), IM_COL32(255, 255, 255, 0),
                                IM_COL32(255, 255, 255, 5));

    const bool solid = style == PageHeaderStyle::Solid;
    if (solid) {
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(view.x, m.header_h), kBrandCyan);
    }

    if (style == PageHeaderStyle::Blank) {
        // 标题画面：底色已经就位，标题/菜单/落款全部由画面排版。
        if (title_end_x != nullptr) *title_end_x = 0.0f;
        return true;
    }

    // 大标题：参考图是超高斜体衬线。ImGui 默认字体没有可靠斜体，
    // 用"大字号 + 宽字距"近似；淡色带版本补一条下划线当年表线。
    const float title_size = std::clamp(view.y * 0.078f, 22.0f, 96.0f);
    const ImVec2 title_pos(view.x * 0.012f, view.y * 0.014f);
    const char* label = (title != nullptr && title[0] != '\0') ? title : "";
    // 深蓝底上必须反白：主题的 TextPrimary 是深青，压在深蓝上完全读不出来。
    const ImU32 title_color = IM_COL32(255, 255, 255, 255);
    const float title_w =
        draw::draw_spaced_text(dl, font, title_size, title_pos, title_color, label,
                               title_size * 0.12f);
    if (!solid) {
        dl->AddRectFilled(
            ImVec2(title_pos.x, title_pos.y + title_size * 0.96f),
            ImVec2(title_pos.x + title_w, title_pos.y + title_size * 0.96f + 2.0f),
            IM_COL32(255, 255, 255, 150));
    }
    if (title_end_x != nullptr) *title_end_x = title_pos.x + title_w;
    return true;
}

void end_page() {
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(5);
}

void page_status_base(const Theme& theme, const PageMetrics& m) {
    (void)theme; // 状态栏用参考图采样的青色，不随主题漂移（主题只影响文字/悬停）
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(m.pad_x, m.status_y), ImVec2(m.w - m.pad_x, m.status_y + m.status_h),
        kStatusCyan, 3.0f);
}

PageMenu page_menu_bar(const Theme& theme, const PageMetrics& m, const PageMenuState& state) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    const ImU32 bar_bg = draw::theme_col(theme, ThemeColor::BgRaised, 252);
    const ImU32 bar_line = draw::theme_col(theme, ThemeColor::BorderStrong, 150);
    const ImU32 normal_text = draw::theme_col(theme, ThemeColor::TextPrimary);
    const ImU32 active_text = draw::theme_col(theme, ThemeColor::AccentPrimary);
    const ImU32 divider = draw::theme_col(theme, ThemeColor::BorderDefault, 110);

    dl->AddRectFilled(ImVec2(0.0f, m.menu_y), ImVec2(m.w, m.h), bar_bg);
    dl->AddLine(ImVec2(0.0f, m.menu_y), ImVec2(m.w, m.menu_y), bar_line, 1.2f);

    static const char* const kLabels[kPageMenuItemCount] = {"SAVE",  "LOAD", "CONFIG", "RECORD",
                                                            "TITLE", "QUIT", "BACK"};
    const float cell_w = m.w / static_cast<float>(kPageMenuItemCount);
    const float icon_size = m.menu_h * 0.34f;
    const float label_size = std::clamp(m.menu_h * 0.30f, 10.0f, 26.0f);
    const float gap = m.menu_h * 0.10f;

    PageMenu hit = PageMenu::None;
    for (int i = 0; i < kPageMenuItemCount; ++i) {
        const ImVec2 cell(m.w * static_cast<float>(i) / static_cast<float>(kPageMenuItemCount),
                          m.menu_y);
        const bool enabled = state.enabled[i];
        const bool active = state.active[i];
        const ImU32 text_col =
            enabled ? (active ? active_text : normal_text) : draw::fade(normal_text, 0.45f);

        bool clicked = false;
        bool hovered = false;
        if (enabled) {
            ImGui::PushID(3000 + i);
            ImGui::SetCursorScreenPos(cell);
            clicked = ImGui::InvisibleButton("##menu", ImVec2(cell_w, m.menu_h));
            hovered = ImGui::IsItemHovered();
            ImGui::PopID();
        }

        if (hovered) {
            dl->AddRectFilled(ImVec2(cell.x + 2.0f, cell.y + 2.0f),
                              ImVec2(cell.x + cell_w - 2.0f, cell.y + m.menu_h - 2.0f),
                              draw::theme_col(theme, ThemeColor::BgHover, 110), 4.0f);
        }
        if (active) {
            // 参考图用"文字变蓝 + 底部短横线"标记当前页，不用整块底色。
            dl->AddRectFilled(ImVec2(cell.x + cell_w * 0.18f, cell.y + m.menu_h - 3.0f),
                              ImVec2(cell.x + cell_w * 0.82f, cell.y + m.menu_h - 1.0f),
                              active_text);
        }

        const char* label = kLabels[i];
        const float tw = draw::text_width(font, label_size, label);
        const float content_w = icon_size + gap + tw;
        const float x0 = cell.x + (cell_w - content_w) * 0.5f;
        const float cy = cell.y + m.menu_h * 0.5f;
        draw::page_icon(dl, i, ImVec2(x0 + icon_size * 0.5f, cy), icon_size, text_col,
                        std::max(1.0f, icon_size * 0.075f));
        draw::add_text(dl, font, label_size,
                       ImVec2(x0 + icon_size + gap, cy - label_size * 0.55f), text_col, label);

        if (i > 0) {
            dl->AddLine(ImVec2(cell.x, cell.y + m.menu_h * 0.25f),
                        ImVec2(cell.x, cell.y + m.menu_h * 0.75f), divider, 1.0f);
        }

        if (clicked) hit = static_cast<PageMenu>(i);
    }
    return hit;
}

void page_header_butterflies(const Theme& theme, const PageMetrics& m, float title_end_x,
                             int count) {
    if (count <= 0) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float start = std::max(title_end_x + m.w * 0.02f, m.w * 0.18f);
    const float end = m.w * 0.66f;
    if (end <= start) return;
    const float step = (end - start) / static_cast<float>(count);
    const float size = m.header_h * 0.42f;
    for (int i = 0; i < count; ++i) {
        const float x = start + step * (static_cast<float>(i) + 0.5f);
        // 上下交错 + 轻微旋转感（flip 只改触角方向），避免排成一条直线。
        const float y = m.header_h * (0.5f + ((i % 2) == 0 ? -0.10f : 0.10f));
        draw::butterfly(dl, ImVec2(x, y), size,
                        draw::theme_col(theme, ThemeColor::TextOnAccent, 205), i % 2 == 0);
    }
}

// ---------------------------------------------------------------------------
// 页面菜单项：标题画面与 Esc 暂停菜单共用的条目控件。
// ---------------------------------------------------------------------------

void page_menu_entry_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                            const char* label, const char* hint, bool hovered, bool enabled) {
    const float h = pmax.y - pmin.y;
    const float dim = enabled ? 1.0f : 0.45f;
    const float round = std::clamp(h * 0.16f, 3.0f, 10.0f);
    ImFont* font = ImGui::GetFont();
    const float fs = std::clamp(h * 0.40f, 13.0f, 30.0f);

    // 底条：白色半透明（页面白卡的同一观感），悬停提亮一档。
    const int bg_alpha = static_cast<int>((hovered && enabled ? 66 : 38) * dim);
    const int border_alpha = static_cast<int>((hovered && enabled ? 165 : 92) * dim);
    dl->AddRectFilled(pmin, pmax, IM_COL32(255, 255, 255, bg_alpha), round);
    dl->AddRect(pmin, pmax, IM_COL32(255, 255, 255, border_alpha), round, 0, 1.2f);

    // 悬停时左侧亮起青色强调条（与底栏高亮、记录页徽标同一个青）。
    if (hovered && enabled) {
        const float bar_w = std::clamp(h * 0.10f, 3.0f, 6.0f);
        const float inset = std::clamp(h * 0.24f, 4.0f, 12.0f);
        dl->AddRectFilled(ImVec2(pmin.x + inset, pmin.y + inset),
                          ImVec2(pmin.x + inset + bar_w, pmax.y - inset),
                          draw::brand_cyan(255), bar_w * 0.5f);
    }

    // 文字居中；hint 右侧弱化。禁用/悬停的透明度与底条保持一致。
    if (label != nullptr && label[0] != '\0') {
        const float tw = draw::text_width(font, fs, label);
        const int text_alpha = static_cast<int>(232 * dim);
        draw::add_text(dl, font, fs,
                       ImVec2((pmin.x + pmax.x - tw) * 0.5f,
                              pmin.y + (h - fs) * 0.5f),
                       IM_COL32(255, 255, 255, text_alpha), label);
    }
    if (hint != nullptr && hint[0] != '\0') {
        const float hs = fs * 0.74f;
        const float hw = draw::text_width(font, hs, hint);
        const int hint_alpha = static_cast<int>(150 * dim);
        draw::add_text(dl, font, hs,
                       ImVec2(pmax.x - hw - h * 0.30f, pmin.y + (h - hs) * 0.5f),
                       IM_COL32(255, 255, 255, hint_alpha), hint);
    }
}

bool page_menu_entry_button(const char* id, const ImVec2& pmin, const ImVec2& pmax,
                            const char* label, const char* hint, bool enabled) {
    if (id == nullptr || id[0] == '\0') return false;
    const ImVec2 size(std::max(1.0f, pmax.x - pmin.x), std::max(1.0f, pmax.y - pmin.y));
    ImGui::SetCursorScreenPos(pmin);
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered() && enabled;
    page_menu_entry_visual(ImGui::GetWindowDrawList(), pmin, pmax, label, hint, hovered,
                           enabled);
    // 禁用项 InvisibleButton 仍会返回 true，这里替调用方拦掉。
    return clicked && enabled;
}

} // namespace gal::game
