#include "gal/game/record_page.h"

#include "gal/game/game_draw.h"
#include "gal/ui/ui_layout.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace gal::game {

namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;

// 参考图（1268×714）实测 -> 比例。行高 29、行距 46、可见 11 行、双列。
constexpr float kListPadFrac = 87.0f / 1268.0f;   // 左右边距 87
constexpr float kColGapFrac = 36.0f / 1268.0f;    // 列距 36
constexpr float kRowHFrac = 29.0f / 714.0f;       // 行高 29
constexpr float kRowPitchFrac = 46.0f / 714.0f;   // 行距（含间隔）46
constexpr float kFirstRowFrac = 132.0f / 714.0f;  // 首行顶 132
constexpr float kBadgeWFrac = 90.0f / 1268.0f;    // NO 徽标宽 90
constexpr float kListBottomFrac = 616.0f / 714.0f; // 末行下缘

// 文件级滚动位置：单线程 UI，一个进程同时只开一个记录页。
// 与 save_overlay 的分页状态同一处理方式（不用函数内 static，避免多实例串位）。
int g_scroll = 0;

// 徽标里的奖章：圆环 + 两条绶带。行高只有 29px，再复杂就糊成一团。
void draw_medal(ImDrawList* dl, ImVec2 c, float size, ImU32 color, float thickness) {
    const float r = size * 0.30f;
    dl->AddCircle(ImVec2(c.x, c.y - size * 0.10f), r, color, 16, thickness);
    dl->AddLine(ImVec2(c.x - r * 0.55f, c.y + r * 0.55f),
                ImVec2(c.x - r * 0.95f, c.y + size * 0.48f), color, thickness);
    dl->AddLine(ImVec2(c.x + r * 0.55f, c.y + r * 0.55f),
                ImVec2(c.x + r * 0.95f, c.y + size * 0.48f), color, thickness);
}

} // namespace

void set_record_scroll(int first_row) { g_scroll = std::max(0, first_row); }
int record_scroll() { return g_scroll; }

void draw_record_page(bool* visible, const std::vector<RecordRow>& rows, int completion_percent,
                      const Theme& theme, const gal::ui::UiLayout* layout,
                      const PageMenuHandler& menu) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return;

    const gal::ui::UiLayout& L =
        layout != nullptr ? *layout : gal::ui::default_layout_ref();
    // 记录页没有面板元素（全屏页面），默认屏幕表里也没有它；作者若在工程里
    // 加了 id=record 的屏幕，就用它的标题，否则用内置文案。
    const gal::ui::UiScreen* screen = L.find_screen(gal::ui::screen_ids::kRecord);
    const char* title =
        (screen != nullptr && !screen->title.empty()) ? screen->title.c_str() : "记录";

    const PageMetrics m = page_metrics(view.x, view.y);
    float title_end_x = 0.0f;
    if (!begin_page("##record_page", visible, title, theme, m, PageHeaderStyle::Solid,
                    &title_end_x)) {
        return;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    page_header_butterflies(theme, m, title_end_x, 5);

    // ---- 右上角: Completion 067 % ----
    {
        const float size = std::clamp(m.header_h * 0.30f, 11.0f, 24.0f);
        const float big = size * 1.85f;
        const int pct = std::clamp(completion_percent, 0, 100);
        char num[8];
        std::snprintf(num, sizeof(num), "%03d", pct);

        const float right = m.w - m.pad_x;
        const float cy = m.header_h * 0.5f;
        const float pct_w = draw::text_width(font, big, "%");
        const float num_w = draw::text_width(font, big, num);
        const float label_w = draw::text_width(font, size, "Completion");
        const float gap = size * 0.55f;

        float x = right - pct_w;
        draw::add_text(dl, font, big, ImVec2(x, cy - big * 0.55f),
                       IM_COL32(255, 255, 255, 255), "%");
        x -= num_w + gap;
        // 数字外面那圈细框：参考图用一个方括号感的框把百分比框住。
        dl->AddRect(ImVec2(x - size * 0.28f, cy - big * 0.60f),
                    ImVec2(x + num_w + size * 0.28f, cy + big * 0.52f),
                    IM_COL32(255, 255, 255, 130), 2.0f, 0, 1.0f);
        draw::add_text(dl, font, big, ImVec2(x, cy - big * 0.55f),
                       IM_COL32(255, 255, 255, 255), num);
        x -= label_w + gap;
        draw::add_text(dl, font, size, ImVec2(x, cy - size * 0.55f),
                       IM_COL32(255, 255, 255, 210), "Completion");
    }

    // ---- 列表几何 ----
    const float list_pad = view.x * kListPadFrac;
    const float col_gap = view.x * kColGapFrac;
    const float col_w = (view.x - list_pad * 2.0f - col_gap) * 0.5f;
    const float row_h = std::max(12.0f, view.y * kRowHFrac);
    const float pitch = std::max(row_h + 2.0f, view.y * kRowPitchFrac);
    const float first_y = view.y * kFirstRowFrac;
    const float list_bottom = std::min(m.menu_y, view.y * kListBottomFrac);
    const int rows_per_col =
        std::max(1, static_cast<int>(std::floor((list_bottom - first_y) / pitch)));
    const int total_rows = rows_per_col * 2;
    const int max_scroll = std::max(0, static_cast<int>(rows.size()) - total_rows);
    g_scroll = std::clamp(g_scroll, 0, max_scroll);

    // 滚轮翻行：只有当指针在页面内时才响应，避免和游戏内滚轮（回看）抢事件。
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::GetIO().MouseWheel != 0.0f) {
        g_scroll = std::clamp(g_scroll - static_cast<int>(ImGui::GetIO().MouseWheel * 2.0f), 0,
                              max_scroll);
    }

        // 徽标宽度下限要同时容下：奖章 + 编号文字 + 箭头缺口。只保缺口会在窄窗
    // 把 "NO 001" 挤成省略号甚至空串（记录页就没有编号可读了）。
    const float badge_min = row_h * 0.46f + row_h * 0.45f +
                            draw::text_width(font, 12.0f, "NO 000") + row_h * 0.3f;
    const float badge_w = std::max(view.x * kBadgeWFrac, badge_min);
    const float text_size = std::clamp(row_h * 0.52f, 10.0f, 22.0f);
    const float badge_size = std::clamp(row_h * 0.46f, 9.0f, 20.0f);

    for (int i = 0; i < total_rows; ++i) {
        const int index = g_scroll + i;
        if (index >= static_cast<int>(rows.size())) break;
        const RecordRow& row = rows[static_cast<std::size_t>(index)];

        const int col = i % 2;
        const int line = i / 2;
        const float x = list_pad + static_cast<float>(col) * (col_w + col_gap);
        const float y = first_y + static_cast<float>(line) * pitch;

        const ImU32 alpha_scale = row.unlocked ? 255u : 150u;
        const ImU32 row_bg = IM_COL32(255, 255, 255, row.unlocked ? 250u : 200u);
        const ImU32 text_col = IM_COL32(24, 66, 88, alpha_scale);
        const ImU32 detail_col = IM_COL32(78, 110, 122, alpha_scale);

        // 白条 + 1px 冷色描边（参考图白条边缘有一道淡青）。
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + col_w, y + row_h), row_bg, 1.5f);
        dl->AddRect(ImVec2(x, y), ImVec2(x + col_w, y + row_h), IM_COL32(178, 230, 235, 200),
                    1.5f, 0, 1.0f);

        // 左端青色绶带：右缘是箭头形，和参考图一致。
        const float notch = row_h * 0.45f;
        const ImVec2 badge[5] = {
            ImVec2(x, y),
            ImVec2(x + badge_w - notch, y),
            ImVec2(x + badge_w, y + row_h * 0.5f),
            ImVec2(x + badge_w - notch, y + row_h),
            ImVec2(x, y + row_h),
        };
        dl->AddConvexPolyFilled(badge, 5, draw::brand_cyan(row.unlocked ? 255u : 170u));

        // 徽标内容：奖章 + NO 173
        const float icon_x = x + row_h * 0.55f;
        draw_medal(dl, ImVec2(icon_x, y + row_h * 0.5f), row_h * 0.54f,
                   IM_COL32(255, 255, 255, row.unlocked ? 240u : 150u),
                   std::max(1.0f, row_h * 0.045f));
        char no[16];
        std::snprintf(no, sizeof(no), "NO %03d", row.no);
        const float num_x = icon_x + row_h * 0.46f;
        const float num_max = x + badge_w - notch - num_x - row_h * 0.18f;
        const std::string num = draw::ellipsize(font, badge_size, no, num_max);
        draw::add_text(dl, font, badge_size, ImVec2(num_x, y + row_h * 0.5f - badge_size * 0.55f),
                       IM_COL32(255, 255, 255, row.unlocked ? 255u : 160u), num);

        // 正文 + 右侧状态（状态右对齐，长标题按剩余宽度省略）。
        const float text_x = x + badge_w + row_h * 0.34f;
        float text_right = x + col_w - row_h * 0.34f;
        if (!row.detail.empty()) {
            // 状态文字也参与省略：否则长状态会把正文挤成空串，还会压到列距里。
            const float detail_max = std::max(0.0f, (text_right - text_x) * 0.45f);
            const std::string detail =
                draw::ellipsize(font, text_size * 0.92f, row.detail, detail_max);
            const float detail_w = draw::text_width(font, text_size * 0.92f, detail);
            draw::add_text(dl, font, text_size * 0.92f,
                           ImVec2(text_right - detail_w, y + row_h * 0.5f - text_size * 0.51f),
                           detail_col, detail);
            text_right -= detail_w + row_h * 0.32f;
        }
        const std::string text =
            draw::ellipsize(font, text_size, row.title, std::max(0.0f, text_right - text_x));
        draw::add_text(dl, font, text_size, ImVec2(text_x, y + row_h * 0.5f - text_size * 0.55f),
                       text_col, text);
    }

    if (rows.empty()) {
        const float size = std::clamp(view.y * 0.026f, 11.0f, 22.0f);
        const char* empty = "暂无记录";
        const float tw = draw::text_width(font, size, empty);
        draw::add_text(dl, font, size,
                       ImVec2((view.x - tw) * 0.5f, (m.body_top + m.body_bottom) * 0.5f),
                       IM_COL32(255, 255, 255, 170), empty);
    }

    // ---- 右侧滚动条：轨道常驻，滑块按可见比例伸缩（参考图只有一条细线 + 圆头） ----
    if (max_scroll > 0) {
        // 右侧留够安全留白：此前 track_x = view.x - pad_x*0.55 贴边（≈16px）几乎不可见。
        // 改为「视口比例 + 固定下限」兜底，与页面其它边距一致，让轨道清晰可辨。
        const float track_margin = std::max(view.x * 0.025f, m.pad_x * 1.2f);
        const float track_x = view.x - track_margin;
        const float track_top = first_y;
        // 轨道高度按"单列可见行"算：total_rows 是双列总数，拿它算会得到两倍长度，
        // 滑块在 t=1 时会掉到菜单条下面。
        const float track_h =
            std::max(20.0f, static_cast<float>(rows_per_col - 1) * pitch + row_h);
        dl->AddLine(ImVec2(track_x, track_top), ImVec2(track_x, track_top + track_h),
                    IM_COL32(255, 255, 255, 60), 2.0f);
        const float frac = static_cast<float>(total_rows) / static_cast<float>(rows.size());
        const float handle_h = std::max(row_h * 0.9f, track_h * frac);
        const float t = max_scroll > 0 ? static_cast<float>(g_scroll) / static_cast<float>(max_scroll)
                                       : 0.0f;
        const float handle_y = track_top + (track_h - handle_h) * t;
        dl->AddLine(ImVec2(track_x, handle_y), ImVec2(track_x, handle_y + handle_h),
                    IM_COL32(255, 255, 255, 220), 3.0f);
        dl->AddCircleFilled(ImVec2(track_x, handle_y + handle_h * 0.5f), 3.0f,
                            IM_COL32(255, 255, 255, 240), 12);
    }

    // ---- 底栏 ----
    PageMenuState state;
    state.enabled[static_cast<int>(PageMenu::Save)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Load)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Config)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Record)] = true;
    state.enabled[static_cast<int>(PageMenu::Title)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Quit)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Back)] = true;
    state.active[static_cast<int>(PageMenu::Record)] = true;

    const PageMenu hit = page_menu_bar(theme, m, state);
    switch (hit) {
        case PageMenu::None:
        case PageMenu::Record: // 已经在记录页，保持不动
            break;
        case PageMenu::Back:
            if (visible != nullptr) *visible = false;
            break;
        default:
            if (menu) menu(hit);
            break;
    }

    end_page();
}

} // namespace gal::game
