#include "gal/game/save_overlay.h"

#include "gal/game/game_draw.h"
#include "gal/game/game_page.h"

#include "gal/game/resource_manager.h"
#include "gal/game/save_system.h"
#include "gal/game/texture_manager.h"
#include "gal/game/ui_kit.h"
#include "gal/ui/theme.h"
#include "gal/ui/ui_layout.h"
#include "gal/util/color_util.h"
#include "gal/util/string_util.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gal::game {

namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;
using gal::ui::UiAction;
using gal::ui::UiLayout;
using gal::ui::UiScreen;
using gal::ui::UiScreenItem;

// ---------------------------------------------------------------------------
// 参考图（1268×714）实测：标题带 63、菜单条 65、状态栏 48、左右边距 29。
// 页面外壳（标题/底栏/背景）由 game_page 统一提供，这里只保留卡片网格自己的
// 度量：列距 10px、行距 7px，卡内分区比例来自 234×265 的卡。
// ---------------------------------------------------------------------------
constexpr float kColGapFrac = 10.0f / 1268.0f;   // 列距 10px
constexpr float kRowGapFrac = 7.0f / 714.0f;     // 行距 7px

// 卡片内部比例：卡头 37px、缩略图 234×132（16:9）、章节行 22px、
// 两行对白 28px、备注行 19px，剩下约 28px 给三个图标按钮。
constexpr float kCardHeaderFrac = 37.0f / 265.0f;
constexpr float kCardChapterFrac = 22.0f / 265.0f;
constexpr float kCardPreviewFrac = 28.0f / 265.0f;
constexpr float kCardNoteFrac = 19.0f / 265.0f;

// 文件级分页状态：单线程 UI，一个进程同时最多开一个存档页。
// 不用函数内 static，是因为播放器/编辑器各自持有一个 overlay 布尔值，
// 函数内 static 会让两个实例共用同一个页码（串页）。
int g_page = 0;
int g_page_count = 1;
bool g_has_save = false;
bool g_has_load = false;
bool g_load_mode = false; // false=保存模式，true=读取模式（只影响高亮/主按钮）
std::function<void()> g_on_close;
// 页头页码控件的起始 x（相对宽度）。begin_save_window 按标题实际宽度更新，
// 让"存档"这种短标题和"存档 / 读档"这种长标题都不会被页码压住。
float g_pager_start_frac = 0.30f;

// 跨工程覆盖确认（见 draw_save_grid 的保存按钮拦截）。
// 保存点击命中"属于其它工程"的槽位时不直接写档，先记下目标槽与那个工程的
// 名字，弹应用内确认框；确认后由下一帧的回调真正 on_save。用文件级状态而不是
// 函数内 static，理由同 g_page：播放器/编辑器各自有存档页实例，不能串台。
int g_pending_overwrite_slot = -1;
std::string g_pending_overwrite_project;
constexpr char kOverwritePopupId[] = "##save_overwrite_confirm";

// 槽位是否被「别的工程」的存档占着：槽位存在、且归属判定明确说它不属于当前工程。
// 空槽、以及没记工程名的旧档（save_slot_belongs_to 视为通用档）都不算。
bool slot_held_by_other_project(const SaveSlot* slot, const std::string& current_project) {
    return slot != nullptr && !save_slot_belongs_to(*slot, current_project);
}

// ---------------------------------------------------------------------------
// 损坏槽位隔离（A-06）。
//
// 文件存在但读不出来（JSON 坏 / 迁移失败 / 元数据校验不过）的槽位不能装作不存在：
// 玩家会看到"这槽明明有档却读不了"却无从下手。这里把这类槽位单独收集，网格上画成
// 「损坏/不可用」卡（标红 + 原因 + 只留删除键），与正常档、空槽三分清楚。
// ---------------------------------------------------------------------------
std::map<int, std::string> corrupt_reasons_for(SaveSystem& saves,
                                                std::vector<SaveSlot>* all_valid) {
    std::map<int, std::string> corrupt;
    std::vector<SaveSlot> valid;
    std::vector<CorruptSlot> bad;
    saves.list_detailed(&valid, &bad);
    if (all_valid != nullptr) *all_valid = valid;
    for (const CorruptSlot& c : bad) corrupt.emplace(c.slot, c.reason);
    return corrupt;
}

struct Metrics {
    float w = 0.0f;
    float h = 0.0f;
    float pad_x = 0.0f;
    float header_h = 0.0f;
    float grid_top = 0.0f;
    float grid_bottom = 0.0f;
    float status_y = 0.0f;
    float status_h = 0.0f;
    float menu_y = 0.0f;
    float menu_h = 0.0f;
    float col_gap = 0.0f;
    float row_gap = 0.0f;
    float card_w = 0.0f;
    float card_h = 0.0f;
    int columns = 5;
};

Metrics metrics_for(float w, float h, int columns) {
    // 外壳尺寸只有一份来源：page_metrics。这里再抄一遍 63/65/29 迟早会漂。
    const PageMetrics page = page_metrics(w, h);
    Metrics m;
    m.w = page.w;
    m.h = page.h;
    m.pad_x = page.pad_x;
    m.header_h = page.header_h;
    m.status_y = page.status_y;
    m.status_h = page.status_h;
    m.menu_y = page.menu_y;
    m.menu_h = page.menu_h;
    m.columns = std::max(1, columns);
    m.grid_top = page.body_top;
    m.grid_bottom = page.status_y;
    m.col_gap = w * kColGapFrac;
    m.row_gap = h * kRowGapFrac;
    const float usable = w - m.pad_x * 2.0f - m.col_gap * (m.columns - 1);
    m.card_w = std::max(1.0f, usable / static_cast<float>(m.columns));
    // 参考图第二行被状态栏裁掉约 14px；这里宁可把两张卡压到刚好放下，
    // 也不让第二行底部的「删除」按钮掉出可点区（旧代码踩过的坑）。
    m.card_h = std::max(1.0f, (m.grid_bottom - m.grid_top - m.row_gap) * 0.5f);
    return m;
}

struct CardBands {
    float header = 0.0f;
    float thumb = 0.0f;
    float chapter = 0.0f;
    float preview = 0.0f;
    float note = 0.0f;
    float buttons = 0.0f;
};

CardBands card_bands(float card_w, float card_h) {
    CardBands b;
    b.header = card_h * kCardHeaderFrac;
    b.chapter = card_h * kCardChapterFrac;
    b.preview = card_h * kCardPreviewFrac;
    b.note = card_h * kCardNoteFrac;
    b.thumb = card_w * 9.0f / 16.0f;
    // 按钮至少保留 10.5% 卡高；不够时压扁缩略图而不是压缩按钮。
    const float remaining = card_h - b.header - b.chapter - b.preview - b.note;
    const float min_buttons = card_h * 0.105f;
    if (b.thumb > remaining - min_buttons) {
        b.thumb = std::max(card_h * 0.15f, remaining - min_buttons);
    }
    b.thumb = std::max(1.0f, b.thumb);
    b.buttons = std::max(1.0f, card_h - b.header - b.thumb - b.chapter - b.preview - b.note);
    return b;
}

// 文本测量/截断、颜色派生、菜单图标、波浪纹理、蝴蝶都收到 game_draw，
// 这里只做名字引入（调用点保持原样，避免一次改动几十处）。
using draw::add_text;
using draw::ellipsize;
using draw::fade;
using draw::split_two_lines;
using draw::text_width;
using draw::theme_col;

int resolve_columns(const UiScreen& screen) {
    // 列数完全由数据决定（SP 套装默认 5，经典套装 4）；这里只做区间兜底。
    return std::clamp(screen.columns > 0 ? screen.columns : 5, 1, 8);
}

const UiLayout& layout_or_default(const UiLayout* layout) {
    return layout != nullptr ? *layout : gal::ui::default_layout_ref();
}

const UiScreen& save_screen(const UiLayout& layout) {
    return layout.screen_or_default(gal::ui::screen_ids::kSave);
}

const UiScreenItem* find_item(const UiScreen& screen, UiAction action) {
    for (const UiScreenItem& item : screen.items) {
        if (gal::ui::ui_action_from_name(item.action) == action) return &item;
    }
    return nullptr;
}

const char* label_or(const UiScreenItem* item, const char* fallback) {
    return (item != nullptr && !item->label.empty()) ? item->label.c_str() : fallback;
}

// 页码控件：↑ ↓ + 1 2 … N。当前页白底高亮（与参考图一致）。
void draw_page_controls(ImDrawList* dl, const Theme& theme, const Metrics& m, int total_pages) {
    if (total_pages <= 0) total_pages = 1;
    int page = std::clamp(g_page, 0, total_pages - 1);

    ImFont* font = ImGui::GetFont();
    const float font_size = std::clamp(m.header_h * 0.30f, 11.0f, 22.0f);
    const float cell_h = font_size * 1.55f;
    const float cy = m.header_h * 0.5f;

    const ImU32 text_col = theme_col(theme, ThemeColor::TextPrimary);
    const ImU32 dim_col = theme_col(theme, ThemeColor::TextTertiary, 150);
    const ImU32 hover_col = theme_col(theme, ThemeColor::BgHover, 150);
    const ImU32 active_bg = theme_col(theme, ThemeColor::BgRaised, 245);
    const ImU32 active_text = theme_col(theme, ThemeColor::AccentPrimary);

    // ↑ ↓
    const float arrow_x = m.w * std::clamp(g_pager_start_frac, 0.28f, 0.56f);
    for (int i = 0; i < 2; ++i) {
        const bool up = i == 0;
        const ImVec2 p(arrow_x + static_cast<float>(i) * (cell_h + 4.0f), cy - cell_h * 0.5f);
        const bool enabled = up ? page > 0 : page + 1 < total_pages;
        ImGui::PushID(1000 + i);
        ImGui::SetCursorScreenPos(p);
        const bool clicked = ImGui::InvisibleButton("##arrow", ImVec2(cell_h, cell_h));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImU32 c = enabled ? (hovered ? active_text : text_col) : dim_col;
        const float cx = p.x + cell_h * 0.5f;
        if (up) {
            dl->AddTriangleFilled(ImVec2(cx, p.y + cell_h * 0.32f),
                                  ImVec2(cx - cell_h * 0.22f, p.y + cell_h * 0.64f),
                                  ImVec2(cx + cell_h * 0.22f, p.y + cell_h * 0.64f), c);
        } else {
            dl->AddTriangleFilled(ImVec2(cx, p.y + cell_h * 0.68f),
                                  ImVec2(cx - cell_h * 0.22f, p.y + cell_h * 0.36f),
                                  ImVec2(cx + cell_h * 0.22f, p.y + cell_h * 0.36f), c);
        }
        if (clicked && enabled) page += up ? -1 : 1;
    }

    // 页码列表：页数少时全画；太多时保留首尾与当前页前后各 3 页。
    std::vector<int> pages;
    if (total_pages <= 12) {
        for (int i = 0; i < total_pages; ++i) pages.push_back(i);
    } else {
        pages.push_back(0);
        if (page - 3 > 1) pages.push_back(-1);
        for (int i = std::max(1, page - 3); i <= std::min(total_pages - 2, page + 3); ++i) {
            pages.push_back(i);
        }
        if (page + 3 < total_pages - 2) pages.push_back(-1);
        pages.push_back(total_pages - 1);
    }

    const float start_x = arrow_x + (cell_h + 4.0f) * 2.0f + 12.0f;
    const float avail = m.w * 0.93f - start_x;
    const float step = pages.empty() ? 0.0f : std::min(38.0f, avail / static_cast<float>(pages.size()));
    const float cell_w = std::max(cell_h, step - 3.0f);
    float x = start_x;
    for (const int p : pages) {
        if (p < 0) {
            add_text(dl, font, font_size, ImVec2(x + cell_w * 0.3f, cy - font_size * 0.55f),
                     dim_col, "…");
            x += step;
            continue;
        }
        ImGui::PushID(2000 + p);
        ImGui::SetCursorScreenPos(ImVec2(x, cy - cell_h * 0.5f));
        const bool clicked = ImGui::InvisibleButton("##page", ImVec2(cell_w, cell_h));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool current = p == page;
        if (current || hovered) {
            dl->AddRectFilled(ImVec2(x + 1.0f, cy - cell_h * 0.5f + 1.0f),
                              ImVec2(x + cell_w - 1.0f, cy + cell_h * 0.5f - 1.0f),
                              current ? active_bg : hover_col, 3.0f);
        }
        char label[16];
        std::snprintf(label, sizeof(label), "%d", p + 1);
        const float tw = text_width(font, font_size, label);
        add_text(dl, font, font_size,
                 ImVec2(x + (cell_w - tw) * 0.5f, cy - font_size * 0.55f),
                 current ? active_text : text_col, label);
        if (clicked) page = p;
        x += step;
    }

    page = std::clamp(page, 0, total_pages - 1);
    g_page = page;
}

// 状态栏左侧：自动存档 + Page 文本。自动档固定在这里，不会被卡片网格裁掉。
// corrupt_reasons 用来识别"自动档损坏"：损坏槽不在 existing（读不出、被隔离），
// 若只查 existing 会把它误报成"暂无"，与网格上的红「损坏卡」自相矛盾。
void draw_status_left(ImDrawList* dl, const Theme& theme, const Metrics& m,
                      const UiScreen& screen, SaveSystem& saves,
                      const std::vector<SaveSlot>& existing,
                      const std::map<int, std::string>& corrupt_reasons,
                      const SaveGridCallbacks& callbacks, int page, int total_pages) {
    ImFont* font = ImGui::GetFont();
    const float cy = m.status_y + m.status_h * 0.5f;
    const float font_size = std::clamp(m.status_h * 0.29f, 10.0f, 17.0f);
    const float small_size = std::clamp(m.status_h * 0.25f, 9.0f, 14.0f);
    const ImU32 on_accent = theme_col(theme, ThemeColor::TextOnAccent);
    const ImU32 on_accent_dim = fade(on_accent, 0.55f);
    const ImU32 danger = theme_col(theme, ThemeColor::DangerFg);

    const SaveSlot* auto_slot = nullptr;
    for (const SaveSlot& slot : existing) {
        if (slot.slot == kAutoSaveSlot) {
            auto_slot = &slot;
            break;
        }
    }
    // 自动档损坏：文件在但读不出（corrupt_reasons 里有槽 0 的失败原因）。
    const std::string* auto_corrupt = nullptr;
    {
        const auto it = corrupt_reasons.find(kAutoSaveSlot);
        if (it != corrupt_reasons.end()) auto_corrupt = &it->second;
    }
    // 有档（可读或损坏但存在）时才画操作按钮；真正的"暂无"两者皆无。
    const bool has_auto = auto_slot != nullptr || auto_corrupt != nullptr;
    const bool auto_broken = auto_corrupt != nullptr;

    const char* auto_load_label = label_or(find_item(screen, UiAction::AutoLoad), "读取自动档");
    const char* delete_label = label_or(find_item(screen, UiAction::Delete), "删除");

    const float block_x = m.pad_x + 6.0f;
    const float block_right = m.pad_x + m.w * 0.285f;

    float read_w = 0.0f;
    float del_w = 0.0f;
    float del_x = block_right;
    float read_x = block_right;
    if (has_auto) {
        read_w = std::max(44.0f, text_width(font, small_size, auto_load_label) + 12.0f);
        del_w = std::max(38.0f, text_width(font, small_size, delete_label) + 12.0f);
        del_x = block_right - del_w;
        read_x = del_x - 5.0f - read_w;
    }

    const float text_w = std::max(0.0f, (has_auto ? read_x : block_right) - block_x - 6.0f);
    if (auto_broken) {
        // 自动档损坏：诚实说明"有档但坏了"，与网格上的红「损坏卡」口径一致。
        // 不画"读取自动档"（读不出内容），但保留删除键，让玩家能清掉坏档。
        std::string msg = "自动存档：已损坏，无法读取";
        if (auto_corrupt != nullptr && !auto_corrupt->empty()) {
            msg += "（" + *auto_corrupt + "）";
        }
        const std::string clipped = ellipsize(font, small_size, msg, text_w);
        add_text(dl, font, small_size, ImVec2(block_x, cy - small_size * 0.55f),
                 fade(danger, 0.92f), clipped);
    } else if (auto_slot == nullptr) {
        const std::string msg =
            ellipsize(font, small_size, "自动存档：暂无（进入新节点后自动生成）", text_w);
        add_text(dl, font, small_size, ImVec2(block_x, cy - small_size * 0.55f),
                 on_accent_dim, msg);
    } else {
        std::string preview = "自动档 " + auto_slot->saved_at;
        if (!auto_slot->preview_text.empty()) preview += "  " + auto_slot->preview_text;
        const std::string clipped = ellipsize(font, small_size, preview, text_w);
        add_text(dl, font, small_size, ImVec2(block_x, cy - small_size * 0.55f), on_accent,
                 clipped);
    }

    // 自动档操作按钮：读取 / 删除。点击区与绘制区完全同尺寸。
    // 损坏档读不出内容，"读取自动档"不画（点了也没用，读不了）；删除键照画，
    // 让玩家能清掉坏档。真正的"暂无"（has_auto=false）两个键都不出现。
    if (has_auto) {
        const bool show_read = has_auto && !auto_broken;
        const ImVec2 read_p(read_x, cy - m.status_h * 0.28f);
        const ImVec2 del_p(del_x, cy - m.status_h * 0.28f);
        const ImVec2 btn_size(read_w, m.status_h * 0.56f);
        const ImVec2 del_size(del_w, m.status_h * 0.56f);

        const bool read_enabled = callbacks.on_load != nullptr;
        if (show_read) {
            ImGui::PushID("auto_read");
            ImGui::SetCursorScreenPos(read_p);
            const bool read_clicked =
                read_enabled && ImGui::InvisibleButton("##auto_read", btn_size);
            const bool read_hover = read_enabled && ImGui::IsItemHovered();
            ImGui::PopID();
            dl->AddRectFilled(read_p, ImVec2(read_p.x + btn_size.x, read_p.y + btn_size.y),
                              fade(on_accent, read_hover ? 0.30f : 0.14f), 3.0f);
            const float rtw = text_width(font, small_size, auto_load_label);
            add_text(dl, font, small_size,
                     ImVec2(read_p.x + (btn_size.x - rtw) * 0.5f, cy - small_size * 0.55f),
                     read_enabled ? on_accent : fade(on_accent, 0.45f), auto_load_label);
            if (read_clicked) callbacks.on_load(kAutoSaveSlot);
        }

        ImGui::PushID("auto_delete");
        ImGui::SetCursorScreenPos(del_p);
        const bool del_clicked = ImGui::InvisibleButton("##auto_delete", del_size);
        const bool del_hover = ImGui::IsItemHovered();
        ImGui::PopID();
        dl->AddRectFilled(del_p, ImVec2(del_p.x + del_size.x, del_p.y + del_size.y),
                          fade(on_accent, del_hover ? 0.30f : 0.14f), 3.0f);
        const float dtw = text_width(font, small_size, delete_label);
        add_text(dl, font, small_size,
                 ImVec2(del_p.x + (del_size.x - dtw) * 0.5f, cy - small_size * 0.55f),
                 on_accent, delete_label);
        if (del_clicked) {
            if (callbacks.on_delete) {
                callbacks.on_delete(kAutoSaveSlot);
            } else {
                std::string remove_error;
                saves.remove(kAutoSaveSlot, &remove_error);
            }
        }
    }

    // 分隔线 + Page 文本。
    const float sep_x = m.pad_x + m.w * 0.298f;
    dl->AddLine(ImVec2(sep_x, m.status_y + m.status_h * 0.18f),
                ImVec2(sep_x, m.status_y + m.status_h * 0.82f), fade(on_accent, 0.30f),
                1.0f);

    char page_text[160];
    std::snprintf(page_text, sizeof(page_text),
                  "Page %03d/%03d  Normal save data: Can be used freely as desired",
                  page + 1, total_pages);
    // 从 0.40W 起：自动档块（时间 + 预览 + 两个按钮）在窄窗口下会占到 0.30W 以上，
    // 之前从 0.298W 起会和"读取自动档/删除"压在一起。
    const float page_x = std::max(sep_x + 10.0f, m.pad_x + m.w * 0.40f);
    const float page_avail = std::max(0.0f, (m.w - m.pad_x - m.w * 0.20f) - page_x);
    add_text(dl, font, font_size, ImVec2(page_x, cy - font_size * 0.55f), on_accent,
             ellipsize(font, font_size, page_text, page_avail));
}

// 状态栏右侧：排序开关 + 提示 + ?。排序是唯一还留在顶栏的旧功能，
// 放这里不会挤占卡片网格。
void draw_status_right(ImDrawList* dl, const Theme& theme, const Metrics& m,
                       const UiScreen& screen, const char* hint, SaveSortMode* sort_mode) {
    ImFont* font = ImGui::GetFont();
    const float cy = m.status_y + m.status_h * 0.5f;
    const float font_size = std::clamp(m.status_h * 0.26f, 9.0f, 15.0f);
    const ImU32 on_accent = theme_col(theme, ThemeColor::TextOnAccent);
    const ImU32 on_accent_dim = fade(on_accent, 0.62f);

    const float right = m.w - m.pad_x - 4.0f;
    const float q_r = m.status_h * 0.20f;
    const float q_cx = right - q_r;
    dl->AddCircle(ImVec2(q_cx, cy), q_r, fade(on_accent, 0.75f), 20, 1.2f);
    const char* qmark = "?";
    const float qw = text_width(font, font_size, qmark);
    add_text(dl, font, font_size, ImVec2(q_cx - qw * 0.5f, cy - font_size * 0.55f),
             on_accent, qmark);

    float hint_limit = q_cx - q_r - 10.0f;
    if (sort_mode != nullptr) {
        const float btn_w = std::max(46.0f, text_width(font, font_size, "按槽号") + 14.0f);
        const float recent_x = q_cx - q_r - 10.0f - btn_w;
        const float slot_x = recent_x - 6.0f - btn_w;
        hint_limit = slot_x - 8.0f;

        const char* slot_label = label_or(find_item(screen, UiAction::SortBySlot), "按槽号");
        const char* recent_label =
            label_or(find_item(screen, UiAction::SortByRecent), "按时间");

        const auto sort_button = [&](const char* id, const char* label, float x, bool active) {
            ImGui::PushID(id);
            ImGui::SetCursorScreenPos(ImVec2(x, cy - m.status_h * 0.32f));
            const bool clicked =
                ImGui::InvisibleButton("##sort", ImVec2(btn_w, m.status_h * 0.64f));
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hovered) {
                dl->AddRectFilled(ImVec2(x, cy - m.status_h * 0.32f),
                                  ImVec2(x + btn_w, cy + m.status_h * 0.32f),
                                  fade(on_accent, 0.16f), 3.0f);
            }
            const std::string clipped = ellipsize(font, font_size, label, btn_w - 6.0f);
            const float tw = text_width(font, font_size, clipped);
            add_text(dl, font, font_size,
                     ImVec2(x + (btn_w - tw) * 0.5f, cy - font_size * 0.55f),
                     active ? on_accent : on_accent_dim, clipped);
            if (active) {
                dl->AddLine(ImVec2(x + 6.0f, cy + m.status_h * 0.25f),
                            ImVec2(x + btn_w - 6.0f, cy + m.status_h * 0.25f), on_accent,
                            2.0f);
            }
            return clicked;
        };

        if (sort_button("sort_slot", slot_label, slot_x,
                        *sort_mode == SaveSortMode::BySlot)) {
            // 切排序模式时回到第 1 页：旧页号在新排序下可能超出范围（会 clamp 不越界），
            // 但会把玩家"跳页"。仅当模式真的变了才重置，点当前项不跳。
            if (*sort_mode != SaveSortMode::BySlot) g_page = 0;
            *sort_mode = SaveSortMode::BySlot;
        }
        if (sort_button("sort_recent", recent_label, recent_x,
                        *sort_mode == SaveSortMode::ByRecent)) {
            if (*sort_mode != SaveSortMode::ByRecent) g_page = 0;
            *sort_mode = SaveSortMode::ByRecent;
        }
    }

    if (hint != nullptr && hint[0] != '\0') {
        // 提示必须排在 Page 文本之后，否则 1280 宽下会直接压字。
        // Page 文本的排版参数与 draw_status_left 保持一致（同一组常量）。
        char page_text[160];
        std::snprintf(page_text, sizeof(page_text),
                      "Page %03d/%03d  Normal save data: Can be used freely as desired",
                      g_page + 1, g_page_count);
        const float page_font = std::clamp(m.status_h * 0.29f, 10.0f, 17.0f);
        const float page_x = std::max(m.pad_x + m.w * 0.40f, m.pad_x);
        const float page_limit = std::max(0.0f, (m.w - m.pad_x - m.w * 0.20f) - page_x);
        const float page_w =
            text_width(font, page_font, ellipsize(font, page_font, page_text, page_limit));

        const float hint_x = page_x + page_w + 16.0f;
        const float avail = std::max(0.0f, hint_limit - hint_x);
        if (avail > 40.0f) {
            const std::string clipped = ellipsize(font, font_size, hint, avail);
            add_text(dl, font, font_size, ImVec2(hint_x, cy - font_size * 0.55f),
                     fade(on_accent, 0.78f), clipped);
        }
    }
}

// 把损坏占位槽并入排序结果，让它们在任何排序模式下都占一个真实卡位。
//
// order_slots 只认 existing（可读档）：损坏档读不出、没有 saved_at，按时间排序时
// 会被判成"空槽"沉底、并挤到分页切不进来的位置，玩家就看不到"这槽坏了"。这里把
// 损坏槽号并进排序列表：
//   - 按槽号：损坏槽按槽号插回原位（升序里就是它本来的位置），顺序稳定。
//   - 按时间：损坏槽排在所有正常档之后（等价"最旧"权重），彼此按槽号稳定排列；
//     它们仍在总页数覆盖范围内，翻页可到，绝不会"消失"。
// 槽号去重：损坏槽不会同时出现在 existing（读不出），但防御性跳过重复，避免画两张。
std::vector<int> order_slots_for_grid(std::vector<SaveSlot> existing,
                                      const std::vector<SaveSlot>& corrupt_placeholders,
                                      int slot_count, SaveSortMode mode) {
    for (const SaveSlot& c : corrupt_placeholders) {
        existing.push_back(c); // 占位只带槽号，saved_at 为空 -> order_slots 视为"最旧"
    }
    std::vector<int> order = order_slots(existing, slot_count, mode);
    std::vector<int> merged;
    merged.reserve(order.size() + corrupt_placeholders.size());
    for (int id : order) {
        merged.push_back(id);
    }
    for (const SaveSlot& c : corrupt_placeholders) {
        if (std::find(merged.begin(), merged.end(), c.slot) == merged.end()) {
            merged.push_back(c.slot); // 兜底：即便 order_slots 漏掉也保证可见
        }
    }
    return merged;
}

} // namespace

// ---------------------------------------------------------------------------
// 分页辅助接口（见 save_overlay.h 的说明）。
// ---------------------------------------------------------------------------
void set_save_load_mode(bool load_mode) { g_load_mode = load_mode; }
void set_save_page(int page) { g_page = std::max(0, page); }
int save_page() { return g_page; }
int save_page_count() { return g_page_count; }

bool begin_save_window(bool* visible, const char* title, const Theme& theme,
                       const UiLayout* layout) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return false;

    const UiLayout& L = layout_or_default(layout);
    const UiScreen& screen = save_screen(L);
    const char* window_title =
        (title != nullptr && title[0] != '\0')
            ? title
            : (screen.title.empty() ? "存档 / 读档" : screen.title.c_str());
    const PageMetrics page = page_metrics(view.x, view.y);

    // 背景、标题带、大标题、样式栈全部由 game_page 负责；
    // 存档页只在它上面补"页码控件起点 + 状态栏底板"。
    float title_end_x = 0.0f;
    if (!begin_page("##save_page", visible, window_title, theme, page, PageHeaderStyle::Subtle,
                    &title_end_x)) {
        return false;
    }

    // 页码控件跟在标题后面（参考图里 LOAD 结束约 x=240，↑↓ 从 x=295 开始）。
    g_pager_start_frac =
        std::clamp((title_end_x + view.x * 0.035f) / view.x, 0.28f, 0.50f);

    // 状态栏底板在这里画，内容由 draw_save_grid / end_save_window 补上。
    page_status_base(theme, page);

    return true;
}

void end_save_window(bool* visible, const char* hint, SaveSortMode* sort_mode,
                     const Theme& theme, const UiLayout* layout,
                     const PageMenuHandler& menu) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    const UiLayout& L = layout_or_default(layout);
    const UiScreen& screen = save_screen(L);
    const int columns = resolve_columns(screen);
    const Metrics m = metrics_for(std::max(view.x, 8.0f), std::max(view.y, 8.0f), columns);

    draw_status_right(ImGui::GetWindowDrawList(), theme, m, screen, hint, sort_mode);

    // 底栏：SAVE/LOAD 由本页自己处理（切换存/读模式），
    // CONFIG/RECORD/TITLE/QUIT 只有宿主给了回调才可点，否则 45% 禁用——
    // 参考图里这些按钮是真的，底栏代码却不该假装它能用。
    PageMenuState state;
    state.enabled[static_cast<int>(PageMenu::Save)] = g_has_save;
    state.enabled[static_cast<int>(PageMenu::Load)] = g_has_load;
    state.enabled[static_cast<int>(PageMenu::Config)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Record)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Title)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Quit)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Back)] = true;
    state.active[static_cast<int>(PageMenu::Save)] = !g_load_mode;
    state.active[static_cast<int>(PageMenu::Load)] = g_load_mode;

    const PageMenu hit = page_menu_bar(theme, page_metrics(m.w, m.h), state);
    switch (hit) {
        case PageMenu::None:
            break;
        case PageMenu::Save:
            g_load_mode = false;
            break;
        case PageMenu::Load:
            g_load_mode = true;
            break;
        case PageMenu::Back:
            // 跨工程覆盖确认框还开着时不关页：否则弹窗会挂在已关闭的父页上，
            // 作者反而失去"取消/覆盖"的选择，只能重启才能脱身。
            if (g_pending_overwrite_slot >= 0) break;
            if (g_on_close) g_on_close();
            if (visible != nullptr) *visible = false;
            break;
        default:
            if (menu) menu(hit);
            break;
    }

    end_page();
}

void draw_save_grid(SaveSystem& saves, ResourceManager& resources, TextureManager& textures,
                    const SaveGridCallbacks& callbacks, int slot_count, SaveSortMode* sort_mode,
                    const Theme& theme, const UiLayout* layout,
                    const std::string& current_project) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return;

    const UiLayout& L = layout_or_default(layout);
    const UiScreen& screen = save_screen(L);
    const int columns = resolve_columns(screen);
    const Metrics m = metrics_for(view.x, view.y, columns);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    const char* save_label = label_or(find_item(screen, UiAction::Save), "保存");
    const char* load_label = label_or(find_item(screen, UiAction::Load), "读取");
    const char* delete_label = label_or(find_item(screen, UiAction::Delete), "删除");

    g_has_save = callbacks.on_save != nullptr;
    g_has_load = callbacks.on_load != nullptr;
    g_on_close = callbacks.on_close;
    if (!g_has_save) g_load_mode = true;
    if (!g_has_load) g_load_mode = false;

    // 按工程过滤：跨工程的槽位（含自动档）不进"可读档"集合，避免被画成正常可存/可读卡。
    // 过滤口径与 load_runner_from_slot 的读档校验一致（见 save_slot_belongs_to）。
    // list_detailed 同时给出损坏槽位，用于网格上标「损坏/不可用」（见 corrupt_reasons_for）。
    std::vector<SaveSlot> listed;
    const std::map<int, std::string> corrupt_reasons = corrupt_reasons_for(saves, &listed);
    const std::vector<SaveSlot> existing = filter_slots_by_project(listed, current_project);
    // 另留一份未过滤的「槽号 -> 槽位」索引：网格按真实槽号渲染，卡片与按钮需要
    // 知道这个槽号底下压着的是不是别的工程的档（画徽标、保存前拦截）。只在传了
    // 工程名时才需要第二次 list；没传时 current_project 为空，不存在"别人的档"。
    // 注意：list() 按值返回，必须把 vector 留到本函数结束再存指针；
    // 直接对 range-for 的临时 vector 取地址会在循环结束时悬空（UAF）。
    std::vector<SaveSlot> all_slots;
    std::map<int, const SaveSlot*> all_by_slot;
    if (!current_project.empty()) {
        all_slots = listed;
        for (const SaveSlot& slot : all_slots) {
            all_by_slot.emplace(slot.slot, &slot);
        }
    }
    // 损坏槽位（文件在但读不出）也要在网格上占一个卡位：否则玩家看到的是"空槽"，
    // 一保存就把坏档覆盖掉，丢失了"这槽有问题"的线索。用占位 SaveSlot 参与排序，
    // 只带槽号，渲染时由 corrupt_reasons 判定走"损坏卡"分支。
    std::vector<SaveSlot> corrupt_placeholders;
    for (const auto& kv : corrupt_reasons) {
        SaveSlot placeholder;
        placeholder.slot = kv.first;
        corrupt_placeholders.push_back(placeholder);
    }
    const auto find_corrupt = [&](int id) -> const std::string* {
        const auto it = corrupt_reasons.find(id);
        return it != corrupt_reasons.end() ? &it->second : nullptr;
    };
    const auto find_slot = [&](int id) -> const SaveSlot* {
        for (const SaveSlot& slot : existing) {
            if (slot.slot == id) return &slot;
        }
        // 损坏槽位不在 existing（它读不出、也没法按工程过滤），但要在网格上显示。
        for (const SaveSlot& slot : corrupt_placeholders) {
            if (slot.slot == id) return &slot;
        }
        return nullptr;
    };

    const int per_page = std::max(1, columns * 2);

    // 页头控件先画：点击会当场改 g_page，卡片循环再用夹取后的页号。
    // 注意顺序：先算出"含损坏槽"的排布，再据其总数定总页数——否则损坏槽落在
    // slot_count 之外（或挤到末尾）时会被切到不存在的页，网格上看不到。
    const std::vector<int> order = order_slots_for_grid(
        existing, corrupt_placeholders, slot_count,
        sort_mode != nullptr ? *sort_mode : SaveSortMode::BySlot);
    const int total_pages =
        std::max(1, (static_cast<int>(order.size()) + per_page - 1) / per_page);
    g_page_count = total_pages;

    draw_page_controls(dl, theme, m, total_pages);
    const int page = std::clamp(g_page, 0, total_pages - 1);
    g_page = page;

    draw_status_left(dl, theme, m, screen, saves, existing, corrupt_reasons, callbacks, page,
                     total_pages);

    const ImU32 card_bg = theme_col(theme, ThemeColor::BgRaised, 248);
    // 空槽也是白卡（参考图所有槽位同色），只靠文案区分"空槽位"。
    const ImU32 card_bg_empty = theme_col(theme, ThemeColor::BgRaised, 236);
    const ImU32 card_border = theme_col(theme, ThemeColor::BorderDefault, 210);
    const ImU32 card_border_empty = theme_col(theme, ThemeColor::BorderDefault, 120);
    const ImU32 section_line = theme_col(theme, ThemeColor::BorderDefault, 95);
    const ImU32 on_header = theme_col(theme, ThemeColor::TextOnAccent, 242);
    const ImU32 text_main = theme_col(theme, ThemeColor::TextPrimary);
    const ImU32 text_second = theme_col(theme, ThemeColor::TextSecondary);
    const ImU32 text_dim = theme_col(theme, ThemeColor::TextTertiary);
    const ImU32 icon_col = theme_col(theme, ThemeColor::TextSecondary);
    const ImU32 btn_bg = theme_col(theme, ThemeColor::BgSurface, 230);
    const ImU32 btn_bg_hover = theme_col(theme, ThemeColor::BgHover, 245);

    const auto thumb_texture = [&](const SaveSlot* slot) -> unsigned int {
        if (slot == nullptr || slot->background_resource.empty()) return 0;
        const std::string path = resources.resolve(slot->background_resource);
        if (path.empty()) return 0;
        const TextureInfo* info = textures.load(path);
        return (info != nullptr && info->valid()) ? info->gl_texture : 0;
    };

    const CardBands bands = card_bands(m.card_w, m.card_h);
    const float radius = std::max(2.0f, m.card_w * 0.022f);
    const float pad = std::max(4.0f, m.card_w * 0.028f);
    const float header_font = std::clamp(m.card_h * 0.045f, 8.0f, 14.0f);
    const float body_font = std::clamp(m.card_h * 0.042f, 8.0f, 13.0f);
    const float small_font = std::clamp(m.card_h * 0.038f, 7.0f, 12.0f);

    for (int i = 0; i < per_page; ++i) {
        const int order_index = page * per_page + i;
        if (order_index >= static_cast<int>(order.size())) break;

        const int slot_id = order[order_index];
        const SaveSlot* slot = find_slot(slot_id);
        const int row = i / columns;
        const int col = i % columns;
        const ImVec2 pmin(m.pad_x + static_cast<float>(col) * (m.card_w + m.col_gap),
                          m.grid_top + static_cast<float>(row) * (m.card_h + m.row_gap));
        const ImVec2 pmax(pmin.x + m.card_w, pmin.y + m.card_h);
        if (pmax.y > m.grid_bottom + 0.5f) continue; // 卡片/按钮绝不越界进状态栏

        ImGui::PushID(slot_id);

        // 该槽号底下压着的是不是别的工程的档（网格按真实槽号渲染，所以它仍会出现在
        // 当前页上）。给这张卡打徽标 + 保存前拦截，避免玩家在"看不到它"的过滤列表里
        // 误把别的工程存档当空槽覆盖掉。
        const auto found_all = all_by_slot.find(slot_id);
        const SaveSlot* any_slot = found_all != all_by_slot.end() ? found_all->second : nullptr;
        const bool foreign = slot_held_by_other_project(any_slot, current_project);

        // 损坏槽位：文件在、但读不出（JSON 坏 / 迁移失败 / 元数据校验不过）。
        // 此时 slot 是占位（只有槽号），卡片改走"损坏/不可用"观感：标红 + 原因，
        // 只留删除键，避免玩家对着读不出来的档反复点读取、或在保存时把它当空槽覆盖。
        const std::string* corrupt_reason = find_corrupt(slot_id);
        const bool corrupt = corrupt_reason != nullptr;

        // ---- 卡片底板 + 卡头深色条 ----
        // 损坏槽位整卡标红（DangerFg 描边 + 暗底），一眼区别于正常档与空槽。
        dl->AddRectFilled(pmin, pmax,
                          corrupt ? fade(theme_col(theme, ThemeColor::DangerFg), 0.16f)
                                  : (slot != nullptr ? card_bg : card_bg_empty),
                          radius);
        const ImU32 head_bg = corrupt ? theme_col(theme, ThemeColor::DangerFg, 235)
                                      : (slot != nullptr ? theme_col(theme, ThemeColor::AccentPrimary, 235)
                                                         : theme_col(theme, ThemeColor::BgDisabled, 240));
        dl->AddRectFilled(pmin, ImVec2(pmax.x, pmin.y + bands.header), head_bg, radius,
                          ImDrawFlags_RoundCornersTop);
        dl->AddRect(pmin, pmax,
                    corrupt ? theme_col(theme, ThemeColor::DangerFg, 230)
                            : (slot != nullptr ? card_border : card_border_empty),
                    radius, 0, 1.0f);
        const ImU32 header_text = corrupt ? theme_col(theme, ThemeColor::TextOnAccent, 245)
                                          : (slot != nullptr ? on_header : text_second);

        char slot_text[16];
        std::snprintf(slot_text, sizeof(slot_text), "%03d", slot_id);
        add_text(dl, font, header_font,
                 ImVec2(pmin.x + pad, pmin.y + (bands.header - header_font) * 0.5f),
                 header_text, slot_text);
        const std::string stamp =
            (slot != nullptr && slot->saved_at.size() >= 16)
                ? slot->saved_at.substr(0, 16)
                : std::string("----/--/-- --:--");
        const std::string stamp_clipped =
            ellipsize(font, header_font, stamp, m.card_w - pad * 2.0f - text_width(font, header_font, slot_text) - 10.0f);
        add_text(dl, font, header_font,
                 ImVec2(pmax.x - pad - text_width(font, header_font, stamp_clipped),
                        pmin.y + (bands.header - header_font) * 0.5f),
                 header_text, stamp_clipped);

        // ---- 缩略图（16:9）----
        const ImVec2 tmin(pmin.x, pmin.y + bands.header);
        const ImVec2 tmax(pmax.x, tmin.y + bands.thumb);
        const unsigned int texture = thumb_texture(slot);
        if (texture != 0) {
            dl->AddImage(static_cast<ImTextureID>(texture), tmin, tmax);
        } else {
            dl->AddRectFilled(tmin, tmax,
                              slot != nullptr ? theme_col(theme, ThemeColor::BgSurface, 255)
                                              : theme_col(theme, ThemeColor::BgDisabled, 220));
            // 极简"没有画面"标记：方框 + 山形折线。
            const ImVec2 c((tmin.x + tmax.x) * 0.5f, (tmin.y + tmax.y) * 0.5f);
            const float s = std::min(tmax.x - tmin.x, tmax.y - tmin.y) * 0.18f;
            dl->AddRect(ImVec2(c.x - s, c.y - s * 0.7f), ImVec2(c.x + s, c.y + s * 0.7f),
                        text_dim, 2.0f, 0, 1.0f);
            dl->AddLine(ImVec2(c.x - s * 0.7f, c.y + s * 0.35f),
                        ImVec2(c.x - s * 0.15f, c.y - s * 0.2f), text_dim, 1.2f);
            dl->AddLine(ImVec2(c.x - s * 0.15f, c.y - s * 0.2f),
                        ImVec2(c.x + s * 0.35f, c.y + s * 0.3f), text_dim, 1.2f);
            dl->AddCircleFilled(ImVec2(c.x + s * 0.45f, c.y - s * 0.35f), s * 0.13f, text_dim);
            if (slot == nullptr) {
                const char* empty_label = "空槽位";
                const float ew = text_width(font, small_font, empty_label);
                add_text(dl, font, small_font,
                         ImVec2(c.x - ew * 0.5f, tmax.y - small_font * 1.9f), text_dim,
                         empty_label);
            }
        }
        dl->AddLine(ImVec2(tmin.x, tmax.y), ImVec2(tmax.x, tmax.y), section_line, 1.0f);

        // ---- 跨工程徽标：缩略图右下角一个小 pill「其他工程」----
        // 配色走语义 token（DangerFg 文字 / 半透明 BgApp 底），不用写死的颜色。
        // 正常情况下过滤后的网格看不到这些槽；当它们因排序/分页出现（或将来收紧
        // 过滤）时，作者能一眼看出这槽不属于当前工程。
        if (foreign) {
            const char* badge_label = "其他工程";
            const float badge_font = std::clamp(m.card_h * 0.034f, 7.0f, 11.0f);
            const float badge_h = badge_font * 1.6f;
            const float badge_pad_x = badge_font * 0.7f;
            const float badge_w = text_width(font, badge_font, badge_label) + badge_pad_x * 2.0f;
            const float badge_x = tmax.x - badge_w - pad * 0.6f;
            const float badge_y = tmax.y - badge_h - pad * 0.6f;
            dl->AddRectFilled(ImVec2(badge_x, badge_y), ImVec2(badge_x + badge_w, badge_y + badge_h),
                              fade(theme_col(theme, ThemeColor::BgApp), 0.78f), 3.0f);
            dl->AddRect(ImVec2(badge_x, badge_y), ImVec2(badge_x + badge_w, badge_y + badge_h),
                        fade(theme_col(theme, ThemeColor::DangerFg), 0.85f), 3.0f, 0, 1.0f);
            add_text(dl, font, badge_font,
                     ImVec2(badge_x + badge_pad_x, badge_y + (badge_h - badge_font) * 0.5f),
                     theme_col(theme, ThemeColor::DangerFg), badge_label);
        }

        // ---- 损坏徽标：缩略图中央一个醒目的「存档损坏」---- 玩家不必点开就知道这槽读不了。
        if (corrupt) {
            const char* badge_label = "存档损坏";
            const float badge_font = std::clamp(m.card_h * 0.042f, 9.0f, 15.0f);
            const float badge_h = badge_font * 1.9f;
            const float badge_pad_x = badge_font * 0.9f;
            const float badge_w = text_width(font, badge_font, badge_label) + badge_pad_x * 2.0f;
            const float badge_x = (tmin.x + tmax.x) * 0.5f - badge_w * 0.5f;
            const float badge_y = (tmin.y + tmax.y) * 0.5f - badge_h * 0.5f;
            dl->AddRectFilled(ImVec2(badge_x, badge_y), ImVec2(badge_x + badge_w, badge_y + badge_h),
                              fade(theme_col(theme, ThemeColor::BgApp), 0.82f), 4.0f);
            dl->AddRect(ImVec2(badge_x, badge_y), ImVec2(badge_x + badge_w, badge_y + badge_h),
                        theme_col(theme, ThemeColor::DangerFg, 235), 4.0f, 0, 1.2f);
            add_text(dl, font, badge_font,
                     ImVec2(badge_x + badge_pad_x, badge_y + (badge_h - badge_font) * 0.5f),
                     theme_col(theme, ThemeColor::DangerFg), badge_label);
        }

        // ---- 章节/路线行 ----
        const float chapter_y = tmax.y;
        const float half_w = m.card_w * 0.5f - pad * 1.5f;
        const std::string chapter =
            (slot != nullptr && !slot->scene_id.empty()) ? slot->scene_id : std::string("—");
        const std::string route = (slot != nullptr && !slot->project_name.empty())
                                      ? slot->project_name
                                      : std::string();
        add_text(dl, font, body_font,
                 ImVec2(pmin.x + pad, chapter_y + (bands.chapter - body_font) * 0.5f),
                 text_second, ellipsize(font, body_font, chapter, half_w));
        if (!route.empty()) {
            const std::string rc = ellipsize(font, body_font, route, half_w);
            add_text(dl, font, body_font,
                     ImVec2(pmax.x - pad - text_width(font, body_font, rc),
                            chapter_y + (bands.chapter - body_font) * 0.5f),
                     text_dim, rc);
        }

        // ---- 两行对白预览 ----
        std::string preview;
        if (corrupt) {
            // 损坏档：不假装有对白，直接把失败原因摆出来，玩家才知道该删而不是该读。
            preview = "无法读取：" + *corrupt_reason;
        } else if (slot != nullptr && !slot->preview_text.empty()) {
            preview = slot->speaker.empty() ? slot->preview_text
                                            : slot->speaker + "：" + slot->preview_text;
        }
        std::string line1;
        std::string line2;
        split_two_lines(font, small_font, preview, m.card_w - pad * 2.0f, &line1, &line2);
        const float preview_y = chapter_y + bands.chapter + m.card_h * 0.004f;
        const float line_h = small_font * 1.18f;
        const ImU32 preview_col = corrupt ? theme_col(theme, ThemeColor::DangerFg) : text_second;
        add_text(dl, font, small_font, ImVec2(pmin.x + pad, preview_y), preview_col, line1);
        add_text(dl, font, small_font, ImVec2(pmin.x + pad, preview_y + line_h), preview_col,
                 line2);

        // ---- 备注行（纯展示，不实现输入）----
        // 本轮不做备注编辑（SaveSlot 没有备注字段，真要存就得改存档结构）。
        // 之前画成输入框 + 「请点击输入备注」却没接任何输入 handler，是"假可点"：
        // 玩家点了没反应。现在改成非交互展示——不画输入框边框、不给可点暗示，
        // 没备注时只留一行淡色说明，有备注（将来接上元数据）时显示备注文本。
        const ImVec2 nmin(pmin.x + pad, preview_y + bands.preview);
        const ImVec2 nmax(pmax.x - pad, nmin.y + bands.note - m.card_h * 0.010f);
        if (nmax.y > nmin.y + 2.0f) {
            const char* note_text = "备注：暂无";
            const std::string clipped =
                ellipsize(font, small_font, note_text, nmax.x - nmin.x);
            add_text(dl, font, small_font,
                     ImVec2(nmin.x, (nmin.y + nmax.y - small_font) * 0.5f),
                     fade(text_dim, 0.70f), clipped);
        }

        // ---- 三个图标按钮（保存 / 读取 / 删除）----
        const float btn_gap = std::max(3.0f, m.card_w * 0.018f);
        const float btn_h = std::max(12.0f, bands.buttons - m.card_h * 0.018f);
        const float btn_w =
            std::max(2.0f, (m.card_w - pad * 2.0f - btn_gap * 2.0f) / 3.0f);
        const float btn_y = pmax.y - btn_h - m.card_h * 0.010f;
        const bool can_save = callbacks.on_save != nullptr && !corrupt;
        // 损坏档不能读（读不出内容），只能删；正常档保持原判定。
        const bool can_load = slot != nullptr && callbacks.on_load != nullptr && !corrupt;
        // 删除始终可用：损坏档正是要靠它清掉，否则玩家卡在"读不了又删不掉"。
        const bool can_delete = slot != nullptr;
        const bool enabled[3] = {can_save, can_load, can_delete};
        const char* labels[3] = {save_label, load_label, delete_label};

        for (int b = 0; b < 3; ++b) {
            const ImVec2 bmin(pmin.x + pad + static_cast<float>(b) * (btn_w + btn_gap), btn_y);
            const ImVec2 bmax(bmin.x + btn_w, btn_y + btn_h);
            ImGui::PushID(400 + b);
            bool clicked = false;
            bool hovered = false;
            if (enabled[b]) {
                ImGui::SetCursorScreenPos(bmin);
                clicked = ImGui::InvisibleButton("##slot_action", ImVec2(btn_w, btn_h));
                hovered = ImGui::IsItemHovered();
                if (hovered) ImGui::SetTooltip("%s", labels[b]);
            }
            ImGui::PopID();

            dl->AddRectFilled(bmin, bmax, hovered ? btn_bg_hover : btn_bg, 3.0f);
            dl->AddRect(bmin, bmax, section_line, 3.0f);
            const ImU32 ic = enabled[b] ? (hovered ? text_main : icon_col) : fade(icon_col, 0.45f);
            const ImVec2 icenter((bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f);
            const float is = btn_h * 0.56f;
            if (b == 0) {
                draw::page_icon(dl, 0, icenter, is, ic, std::max(1.0f, is * 0.09f));
            } else if (b == 1) {
                draw::page_icon(dl, 1, icenter, is, ic, std::max(1.0f, is * 0.09f));
            } else {
                // 删除用叉号，和读取的托盘图标拉开区分度。
                dl->AddLine(ImVec2(icenter.x - is * 0.38f, icenter.y - is * 0.38f),
                            ImVec2(icenter.x + is * 0.38f, icenter.y + is * 0.38f), ic,
                            std::max(1.0f, is * 0.11f));
                dl->AddLine(ImVec2(icenter.x + is * 0.38f, icenter.y - is * 0.38f),
                            ImVec2(icenter.x - is * 0.38f, icenter.y + is * 0.38f), ic,
                            std::max(1.0f, is * 0.11f));
            }

            if (clicked) {
                if (b == 0) {
                    // 保存前先看这个槽号是不是压着别的工程的档：是的话不直接写，
                    // 记下目标槽弹应用内确认框，确认后才 on_save。空槽、本工程槽、
                    // 没记工程名的旧档（save_slot_belongs_to 视为通用档）都不拦。
                    if (foreign) {
                        g_pending_overwrite_slot = slot_id;
                        g_pending_overwrite_project = any_slot->project_name;
                        ImGui::OpenPopup(kOverwritePopupId);
                    } else {
                        callbacks.on_save(slot_id);
                    }
                } else if (b == 1) {
                    callbacks.on_load(slot_id);
                } else if (callbacks.on_delete) {
                    callbacks.on_delete(slot_id);
                } else {
                    std::string remove_error;
                    saves.remove(slot_id, &remove_error);
                }
            }
        }

        ImGui::PopID();
    }

    // ---- 跨工程覆盖确认框（应用内弹窗，非系统对话框）----
    // 复用 ui_kit 的窗口样式（圆角/内边距/边框色走主题 token）+ action_button，
    // 不用 ImGui 默认深色窗。保存点击只在命中"别的工程"的槽时才走到这里。
    if (g_pending_overwrite_slot >= 0) {
        char message[256];
        const char* owner = g_pending_overwrite_project.empty()
                                ? "（未记录工程名）"
                                : g_pending_overwrite_project.c_str();
        std::snprintf(message, sizeof(message),
                      "槽位 %03d 属于其它工程《%s》，保存将覆盖该工程的存档。\n"
                      "此操作不可撤销，确定要覆盖吗？",
                      g_pending_overwrite_slot, owner);

        const ImVec2 center(view.x * 0.5f, view.y * 0.5f);
        ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(view.x * 0.46f, 460.0f), 0.0f));
        ui_kit::push_window_style(theme, 12.0f);
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, theme_col(theme, ThemeColor::BgPanel));
        // 没有 X 关闭钮：覆盖是不可逆动作，逼作者在两个按钮里明确选一个。
        if (ImGui::BeginPopupModal(kOverwritePopupId, nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoSavedSettings)) {
            ui_kit::notice_text(theme, message);
            ImGui::Spacing();

            const float half = ImGui::GetContentRegionAvail().x * 0.5f - 5.0f;
            if (ui_kit::action_button(theme, "取消", false, ImVec2(half, 0.0f))) {
                g_pending_overwrite_slot = -1;
                g_pending_overwrite_project.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ui_kit::action_button(theme, "覆盖保存", true, ImVec2(half, 0.0f))) {
                const int confirmed_slot = g_pending_overwrite_slot;
                g_pending_overwrite_slot = -1;
                g_pending_overwrite_project.clear();
                ImGui::CloseCurrentPopup();
                if (callbacks.on_save) callbacks.on_save(confirmed_slot);
            }
            ImGui::EndPopup();
        } else {
            // 弹窗没开成（宿主在上一帧关掉了存档页等）：别让挂起状态卡住下一次点击。
            g_pending_overwrite_slot = -1;
            g_pending_overwrite_project.clear();
        }
        ImGui::PopStyleColor(1);
        ui_kit::pop_window_style();
    }
}

} // namespace gal::game
