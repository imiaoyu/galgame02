#include "gal/game/title_screen.h"

#include "gal/game/game_draw.h"
#include "gal/game/game_page.h"

#include "gal/ui/ui_layout.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace gal::game {
namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;
using gal::ui::UiAction;
using gal::ui::UiLayout;
using gal::ui::UiScreen;
using gal::ui::UiScreenItem;

// 没有外部布局时用共享的静态默认，避免每帧构造 UiLayout（里面有多个 vector）。
const UiLayout& layout_or_default(const UiLayout* layout) {
    return layout != nullptr ? *layout : gal::ui::default_layout_ref();
}

const char* nonempty_or(const std::string& text, const char* fallback) {
    return text.empty() ? fallback : text.c_str();
}

TitleAction title_action_of(UiAction action) {
    switch (action) {
        case UiAction::NewGame: return TitleAction::NewGame;
        case UiAction::Continue: return TitleAction::Continue;
        case UiAction::Gallery: return TitleAction::Gallery;
        case UiAction::Settings: return TitleAction::Settings;
        case UiAction::Quit: return TitleAction::Quit;
        default: return TitleAction::None;
    }
}

GameMenuAction menu_action_of(UiAction action) {
    switch (action) {
        case UiAction::Resume: return GameMenuAction::Resume;
        case UiAction::Save: return GameMenuAction::Save;
        case UiAction::Load: return GameMenuAction::Load;
        case UiAction::Gallery: return GameMenuAction::Gallery;
        case UiAction::Settings: return GameMenuAction::Settings;
        case UiAction::BackToTitle: return GameMenuAction::BackToTitle;
        case UiAction::Quit: return GameMenuAction::Quit;
        default: return GameMenuAction::None;
    }
}

const char* fallback_label(TitleAction action) {
    switch (action) {
        case TitleAction::NewGame: return "开始新游戏";
        case TitleAction::Continue: return "继续游戏";
        case TitleAction::Gallery: return "画廊";
        case TitleAction::Settings: return "选项设置";
        case TitleAction::Quit: return "退出游戏";
        default: return "";
    }
}

const char* fallback_label(GameMenuAction action) {
    switch (action) {
        case GameMenuAction::Resume: return "返回游戏";
        case GameMenuAction::Save: return "存档";
        case GameMenuAction::Load: return "读档";
        case GameMenuAction::Gallery: return "画廊";
        case GameMenuAction::Settings: return "选项设置";
        case GameMenuAction::BackToTitle: return "返回标题";
        case GameMenuAction::Quit: return "退出游戏";
        default: return "";
    }
}

struct TitleEntry {
    TitleAction action = TitleAction::None;
    const char* label = "";
    const char* hint = nullptr;
    bool enabled = true;
};

struct MenuEntry {
    GameMenuAction action = GameMenuAction::None;
    const char* label = "";
    const char* hint = nullptr;
    bool enabled = true;
};

// 居中一列页面菜单项的几何：条目宽度/高度/间距只有一个来源，
// 标题画面与暂停菜单共用（此前两者各自按面板 padding 推导，观感不一致）。
struct EntryLayout {
    float w = 0.0f;
    float h = 0.0f;
    float gap = 0.0f;
    float top = 0.0f;
};

EntryLayout entry_layout(const ImVec2& view, float count, float center_y) {
    EntryLayout e;
    e.w = std::clamp(view.x * 0.30f, 260.0f, 460.0f);
    e.h = std::clamp(view.y * 0.062f, 40.0f, 56.0f);
    e.gap = std::clamp(view.y * 0.014f, 8.0f, 18.0f);
    const float total = count * e.h + std::max(0.0f, count - 1.0f) * e.gap;
    e.top = center_y - total * 0.5f;
    return e;
}

} // namespace

// ---------------------------------------------------------------------------
// 标题画面：整页走 begin_page(Blank) —— 深蓝底 + 水纹 + 高光与存档/记录/设置
// 是同一份实现；标题、菜单、落款在页面上居中排版。菜单条目用 page_menu_entry，
// 与暂停菜单是同一颗控件（此前是 ui_kit 胶囊面板，观感与"页面"脱节）。
// 说明：没有找到官方标题画面的实机截图（手里的 title.png 是 Steam 库页头图），
// 所以构图按已量好的页面语言推断，不是 1:1 量测。
// ---------------------------------------------------------------------------
TitleAction draw_title_screen(const TitleScreenInfo& info, const Theme& theme,
                              const UiLayout* layout) {
    TitleAction action = TitleAction::None;
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return TitleAction::None;
    const UiLayout& L = layout_or_default(layout);
    const UiScreen& screen = L.screen_or_default(gal::ui::screen_ids::kTitle);

    const PageMetrics m = page_metrics(view.x, view.y);
    if (!begin_page("##title_screen", nullptr, nullptr, theme, m, PageHeaderStyle::Blank)) {
        return TitleAction::None;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const float base_size = ImGui::GetFontSize();

    // 条目来自 title 屏幕；未知 action 跳过。继续项的 hint 与 enabled 由
    // 宿主传入的存档状态决定，其余条目取数据本身。
    std::vector<TitleEntry> entries;
    entries.reserve(4);
    for (const UiScreenItem& item : screen.items) {
        const TitleAction a = title_action_of(gal::ui::ui_action_from_name(item.action));
        if (a == TitleAction::None) continue;
        const char* hint = item.hint.empty() ? nullptr : item.hint.c_str();
        bool enabled = item.enabled;
        if (a == TitleAction::Continue) {
            hint = info.has_continue
                       ? (info.continue_hint.empty() ? nullptr : info.continue_hint.c_str())
                       : "没有可用存档";
            enabled = info.has_continue;
        }
        entries.push_back({a, nonempty_or(item.label, fallback_label(a)), hint, enabled});
    }

    // ---- 作品名 + 副标题：居中偏上，字距参考页面大标题的排版。 ----
    const float title_size = std::clamp(view.y * 0.105f, 30.0f, 96.0f);
    const char* title = info.game_title.empty() ? "Galgame" : info.game_title.c_str();
    // 用逐字测量而不是 strlen*间距：中文一个字 3 字节，按字节加间距会算宽、标题跑偏。
    const float title_w =
        draw::measure_spaced_text(font, title_size, title, title_size * 0.14f);
    const float title_x = (view.x - title_w) * 0.5f;
    const float title_y = view.y * 0.20f;
    draw::draw_spaced_text(dl, font, title_size, ImVec2(title_x, title_y),
                           IM_COL32(255, 255, 255, 255), title, title_size * 0.14f);

    float below_y = title_y + title_size * 1.3f;
    if (!info.subtitle.empty()) {
        const float sub_size = base_size * 0.95f;
        const float sub_w = draw::text_width(font, sub_size, info.subtitle);
        draw::add_text(dl, font, sub_size, ImVec2((view.x - sub_w) * 0.5f, below_y),
                       IM_COL32(255, 255, 255, 168), info.subtitle.c_str());
        below_y += sub_size * 1.5f;
    }
    // 标题下的短分隔线 + 两侧蝴蝶（与页面语言里"点线 + 蝴蝶"同一笔触）。
    const float line_w = std::clamp(view.x * 0.10f, 90.0f, 220.0f);
    const float line_y = below_y + base_size * 0.4f;
    dl->AddRectFilled(ImVec2((view.x - line_w) * 0.5f, line_y),
                      ImVec2((view.x + line_w) * 0.5f, line_y + 2.0f),
                      IM_COL32(255, 255, 255, 150), 1.0f);
    draw::butterfly(dl, ImVec2((view.x - line_w) * 0.5f - base_size * 0.8f, line_y + 1.0f),
                    base_size * 1.1f, IM_COL32(255, 255, 255, 150), false);
    draw::butterfly(dl, ImVec2((view.x + line_w) * 0.5f + base_size * 0.8f, line_y + 1.0f),
                    base_size * 1.1f, IM_COL32(255, 255, 255, 150), true);

    // ---- 菜单：居中一列页面条目。 ----
    const EntryLayout e = entry_layout(view, static_cast<float>(entries.size()),
                                       view.y * 0.62f);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const TitleEntry& entry = entries[i];
        char id[24];
        std::snprintf(id, sizeof(id), "##title_entry_%zu", i);
        const float y = e.top + (e.h + e.gap) * static_cast<float>(i);
        if (page_menu_entry_button(id, ImVec2((view.x - e.w) * 0.5f, y),
                                   ImVec2((view.x + e.w) * 0.5f, y + e.h), entry.label,
                                   entry.hint, entry.enabled)) {
            action = entry.action;
        }
    }

    // ---- 版本号落款：右下角，弱化显示。 ----
    if (!info.version.empty()) {
        char version_text[64];
        std::snprintf(version_text, sizeof(version_text), "v%s", info.version.c_str());
        const float version_size = base_size * 0.85f;
        const float vw = draw::text_width(font, version_size, version_text);
        // 落款贴底易被裁：底边留 max(视口 3.5%, 一个半字号) 的安全边距，
        // 720p 及更矮窗口下也不会压到边框；右缘同样按比例收进。
        const float bottom_margin = std::max(view.y * 0.035f, version_size * 1.5f);
        const float right_margin = std::max(view.x * 0.02f, version_size * 0.6f);
        draw::add_text(dl, font, version_size,
                       ImVec2(view.x - vw - right_margin, view.y - bottom_margin - version_size),
                       IM_COL32(255, 255, 255, 120), version_text);
    }

    end_page();
    return action;
}

// ---------------------------------------------------------------------------
// Esc 暂停菜单：begin_page(Overlay) 的半透明深蓝透出游戏画面，条目仍是
// page_menu_entry——与标题画面同一颗控件，玩家在两处看到的菜单是同一种东西。
// ---------------------------------------------------------------------------
GameMenuAction draw_game_menu(const Theme& theme, bool can_save, bool can_back_to_title,
                              const UiLayout* layout) {
    GameMenuAction action = GameMenuAction::None;
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return GameMenuAction::None;
    const UiLayout& L = layout_or_default(layout);
    const UiScreen& screen = L.screen_or_default(gal::ui::screen_ids::kPause);

    std::vector<MenuEntry> entries;
    entries.reserve(screen.items.size());
    for (const UiScreenItem& item : screen.items) {
        const GameMenuAction a = menu_action_of(gal::ui::ui_action_from_name(item.action));
        if (a == GameMenuAction::None) continue;
        bool enabled = item.enabled;
        // 不可存档 / 不在游戏中时只禁用，不隐藏：按钮位置保持稳定。
        if (a == GameMenuAction::Save) enabled = enabled && can_save;
        if (a == GameMenuAction::BackToTitle) enabled = enabled && can_back_to_title;
        const char* hint = item.hint.empty() ? nullptr : item.hint.c_str();
        entries.push_back({a, nonempty_or(item.label, fallback_label(a)), hint, enabled});
    }

    const PageMetrics m = page_metrics(view.x, view.y);
    if (!begin_page("##game_menu", nullptr, nullptr, theme, m, PageHeaderStyle::Overlay)) {
        return GameMenuAction::None;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    // 页面小标题（居中，白字弱化）：Overlay 没有标题带，信息只能压在条目上方。
    const char* label = nonempty_or(screen.title, "菜单");
    const float label_size = std::clamp(view.y * 0.036f, 14.0f, 26.0f);
    const float label_w =
        draw::measure_spaced_text(font, label_size, label, label_size * 0.22f);
    const float label_y = view.y * 0.10f;
    draw::draw_spaced_text(dl, font, label_size, ImVec2((view.x - label_w) * 0.5f, label_y),
                           IM_COL32(255, 255, 255, 190), label, label_size * 0.22f);

    const EntryLayout e = entry_layout(view, static_cast<float>(entries.size()),
                                       view.y * 0.56f);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const MenuEntry& entry = entries[i];
        char id[24];
        std::snprintf(id, sizeof(id), "##menu_entry_%zu", i);
        const float y = e.top + (e.h + e.gap) * static_cast<float>(i);
        if (page_menu_entry_button(id, ImVec2((view.x - e.w) * 0.5f, y),
                                   ImVec2((view.x + e.w) * 0.5f, y + e.h), entry.label,
                                   entry.hint, entry.enabled)) {
            action = entry.action;
        }
    }

    end_page();
    return action;
}

} // namespace gal::game
