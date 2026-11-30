#include "gal/game/gallery_page.h"

#include "gal/game/gallery_store.h"
#include "gal/game/game_draw.h"
#include "gal/game/resource_manager.h"
#include "gal/game/texture_manager.h"
#include "gal/ir/ir_document.h"
#include "gal/ui/ui_layout.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace gal::game {

namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;

// 文件级滚动位置:单线程 UI,一个进程同时只开一个画廊页
// (与 record_page.cpp 的 g_scroll 同一处理方式,不用函数内 static 以免多实例串位)。
int g_cg_scroll = 0;
int g_ending_scroll = 0;
GalleryTab g_tab = GalleryTab::Cg;

// CG 放大预览:当前放大的 CG 在 collect_cgs 顺序里的下标,-1 = 未放大。
// 与滚动一样用文件级状态(单进程同时只开一个画廊页),宿主无需额外接线。
int g_cg_zoom_index = -1;

// 一个结局节点:场景 + 节点 + 展示用标题。
struct EndingEntry {
    std::string scene_id;
    std::string node_id;
    std::string title;
    std::string scene_title;
};

// 工程里所有 type=="image" 的资源都是潜在 CG(资源表顺序即展示顺序)。
std::vector<const ir::Resource*> collect_cgs(const ir::Project& project) {
    std::vector<const ir::Resource*> out;
    for (const ir::Resource& resource : project.resources) {
        if (resource.type == "image") out.push_back(&resource);
    }
    return out;
}

// 结局节点 = 任意 action 类型为 End 的节点。遍历 IR 的方式与校验器/引用扫描一致。
std::vector<EndingEntry> collect_endings(const ir::Project& project) {
    std::vector<EndingEntry> out;
    for (const ir::Scene& scene : project.scenes) {
        for (const ir::Node& node : scene.nodes) {
            bool has_end = false;
            for (const ir::Action& action : node.actions) {
                if (action.type == ir::ActionType::End) {
                    has_end = true;
                    break;
                }
            }
            if (!has_end) continue;
            EndingEntry entry;
            entry.scene_id = scene.id;
            entry.node_id = node.id;
            // 标题只是展示文案,作者没填时退回节点 id,保证条目始终可读。
            entry.title = node.title.empty() ? node.id : node.title;
            entry.scene_title = scene.title;
            out.push_back(std::move(entry));
        }
    }
    return out;
}

// 缩略图占位:未解锁画 "?";已解锁但拿不到纹理时画资源 id。
// 与 save_overlay.cpp 的"没有画面"占位保持同一种克制笔触(纯 ImDrawList,不碰 GL)。
void draw_thumbnail_placeholder(ImDrawList* dl, ImFont* font, const Theme& theme,
                                const ImVec2& pmin, const ImVec2& pmax, bool unlocked,
                                const std::string& label) {
    const ImU32 bg = unlocked ? draw::theme_col(theme, ThemeColor::BgSurface, 240)
                              : draw::theme_col(theme, ThemeColor::BgDisabled, 235);
    dl->AddRectFilled(pmin, pmax, bg, 4.0f);
    dl->AddRect(pmin, pmax, draw::theme_col(theme, ThemeColor::BorderDefault, 160), 4.0f, 0,
                1.0f);

    const ImVec2 center((pmin.x + pmax.x) * 0.5f, (pmin.y + pmax.y) * 0.5f);
    if (!unlocked) {
        const float size = std::min(pmax.x - pmin.x, pmax.y - pmin.y) * 0.34f;
        const char* mark = "?";
        const float tw = draw::text_width(font, size, mark);
        draw::add_text(dl, font, size, ImVec2(center.x - tw * 0.5f, center.y - size * 0.55f),
                       draw::theme_col(theme, ThemeColor::TextTertiary, 200), mark);
        return;
    }
    if (label.empty()) return;
    const float size = std::clamp((pmax.y - pmin.y) * 0.13f, 8.0f, 16.0f);
    const std::string text =
        draw::ellipsize(font, size, label, std::max(0.0f, (pmax.x - pmin.x) - 8.0f));
    const float tw = draw::text_width(font, size, text);
    draw::add_text(dl, font, size, ImVec2(center.x - tw * 0.5f, center.y - size * 0.55f),
                   draw::theme_col(theme, ThemeColor::TextSecondary, 210), text);
}

// 页头右上角完成度:label + "已达成 / 总数"(与记录页 Completion 同一排版位置)。
void draw_completion(ImDrawList* dl, ImFont* font, const PageMetrics& m, const char* label,
                     std::size_t done, std::size_t total) {
    const float size = std::clamp(m.header_h * 0.30f, 11.0f, 24.0f);
    const float big = size * 1.85f;
    char num[64];
    std::snprintf(num, sizeof(num), "%zu / %zu", done, total);

    const float right = m.w - m.pad_x;
    const float cy = m.header_h * 0.5f;
    const float num_w = draw::text_width(font, big, num);
    const float label_w = draw::text_width(font, size, label);
    const float gap = size * 0.55f;

    float x = right - num_w;
    draw::add_text(dl, font, big, ImVec2(x, cy - big * 0.55f), IM_COL32(255, 255, 255, 255),
                   num);
    x -= label_w + gap;
    draw::add_text(dl, font, size, ImVec2(x, cy - size * 0.55f), IM_COL32(255, 255, 255, 210),
                   label);
}

// 页签条。返回内容区顶边。active 页签用一条强调下划线标记(不另造按钮外观)。
float draw_tab_bar(const Theme& theme, const PageMetrics& m, GalleryTab* tab) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    const float bar_h = std::clamp(m.header_h * 0.54f, 22.0f, 46.0f);
    const float y = m.body_top + m.header_h * 0.16f;
    const float chip_w = std::clamp(m.w * 0.12f, 88.0f, 190.0f);
    const float gap = std::max(6.0f, chip_w * 0.10f);
    static const char* const kLabels[2] = {"CG 鉴赏", "结局"};

    for (int i = 0; i < 2; ++i) {
        const ImVec2 pmin(m.pad_x + static_cast<float>(i) * (chip_w + gap), y);
        const ImVec2 pmax(pmin.x + chip_w, pmin.y + bar_h);
        const bool active = static_cast<int>(*tab) == i;
        ImGui::PushID(4100 + i);
        const bool clicked =
            page_menu_entry_button("##gallery_tab", pmin, pmax, kLabels[i], nullptr, true);
        ImGui::PopID();
        if (clicked) *tab = static_cast<GalleryTab>(i);
        if (active) {
            dl->AddRectFilled(ImVec2(pmin.x + bar_h * 0.12f, pmax.y - 2.5f),
                              ImVec2(pmax.x - bar_h * 0.12f, pmax.y), draw::brand_cyan(255),
                              1.0f);
        }
    }
    (void)theme; // 页签底板/文字走 page_menu_entry_visual,主题已在其中处理
    return y + bar_h + m.header_h * 0.12f;
}

// 滚轮翻页:只在页面内响应,避免和游戏内滚轮抢事件(与记录页同一写法)。
void handle_wheel(int* scroll, int max_scroll) {
    if (max_scroll <= 0) {
        *scroll = 0;
        return;
    }
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::GetIO().MouseWheel != 0.0f) {
        *scroll = std::clamp(*scroll - static_cast<int>(ImGui::GetIO().MouseWheel * 2.0f), 0,
                             max_scroll);
    }
    *scroll = std::clamp(*scroll, 0, max_scroll);
}

void draw_cg_tab(const Theme& theme, const PageMetrics& m, const ir::Project& project,
                 const GalleryStore& gallery, const GalleryPageParams& params,
                 float content_top) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    const std::vector<const ir::Resource*> cgs = collect_cgs(project);
    std::size_t unlocked_total = 0;
    for (const ir::Resource* resource : cgs) {
        if (gallery.cg_unlocked(resource->id)) ++unlocked_total;
    }
    draw_completion(dl, font, m, "CG", unlocked_total, cgs.size());

    const float content_bottom = m.body_bottom - m.header_h * 0.05f;
    const float pad = m.pad_x;
    const float gap = std::clamp(m.w * 0.014f, 6.0f, 28.0f);
    const int columns = std::clamp(static_cast<int>(m.w / 260.0f), 2, 6);
    const float card_w =
        (m.w - pad * 2.0f - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    const float thumb_h = card_w * 9.0f / 16.0f;
    const float label_h = std::clamp(card_w * 0.13f, 14.0f, 30.0f);
    const float card_h = thumb_h + label_h;
    const float pitch = card_h + gap;

    const int rows_visible =
        std::max(1, static_cast<int>(std::floor((content_bottom - content_top + gap) / pitch)));
    const int total_rows =
        (static_cast<int>(cgs.size()) + columns - 1) / std::max(1, columns);
    const int max_scroll = std::max(0, total_rows - rows_visible);
    handle_wheel(&g_cg_scroll, max_scroll);

    for (int row = 0; row < rows_visible; ++row) {
        for (int col = 0; col < columns; ++col) {
            const int index = (g_cg_scroll + row) * columns + col;
            if (index >= static_cast<int>(cgs.size())) break;

            const ir::Resource& resource = *cgs[static_cast<std::size_t>(index)];
            const ImVec2 pmin(pad + static_cast<float>(col) * (card_w + gap),
                              content_top + static_cast<float>(row) * pitch);
            const ImVec2 pmax(pmin.x + card_w, pmin.y + card_h);
            if (pmax.y > content_bottom + 0.5f) continue; // 末行不越界进底栏

            const bool unlocked = gallery.cg_unlocked(resource.id);
            const ImVec2 tmin(pmin.x, pmin.y);
            const ImVec2 tmax(pmax.x, pmin.y + thumb_h);

            unsigned int texture = 0;
            if (unlocked && params.resources != nullptr && params.textures != nullptr) {
                // 与 save_overlay.cpp 缩略图完全同一条链路:id -> resolve -> TextureManager。
                const std::string path = params.resources->resolve(resource.id);
                if (!path.empty()) {
                    const TextureInfo* info = params.textures->load(path);
                    if (info != nullptr && info->valid()) texture = info->gl_texture;
                }
            }

            if (texture != 0) {
                dl->AddImage(static_cast<ImTextureID>(texture), tmin, tmax);
            } else {
                draw_thumbnail_placeholder(dl, font, theme, tmin, tmax, unlocked,
                                           unlocked ? resource.id : std::string());
            }

            // 资源名:已解锁用正文色,未解锁灰显(名字本身不剧透,但保持层级)。
            const float label_size = std::clamp(label_h * 0.62f, 9.0f, 18.0f);
            const std::string label =
                draw::ellipsize(font, label_size, resource.id, std::max(0.0f, card_w - 4.0f));
            const ImU32 label_col = unlocked ? draw::theme_col(theme, ThemeColor::TextPrimary)
                                             : draw::theme_col(theme, ThemeColor::TextTertiary);
            const float label_w = draw::text_width(font, label_size, label);
            draw::add_text(dl, font, label_size,
                           ImVec2(pmin.x + (card_w - label_w) * 0.5f,
                                  pmin.y + thumb_h + (label_h - label_size) * 0.5f),
                           label_col, label);

            // 已解锁:叠一块不可见按钮覆盖整张卡(缩略图 + 名字),点击进入放大预览;
            // 悬停亮起青色描边,给"可点"的反馈。
            // 未解锁:不叠按钮,点击无响应,保持灰显不可点。
            if (unlocked) {
                ImGui::PushID(resource.id.c_str());
                ImGui::SetCursorScreenPos(pmin);
                if (ImGui::InvisibleButton("##cg_thumb", ImVec2(card_w, card_h))) {
                    g_cg_zoom_index = index;
                }
                if (ImGui::IsItemHovered()) {
                    dl->AddRect(pmin, pmax, draw::brand_cyan(210), 4.0f, 0, 2.0f);
                }
                ImGui::PopID();
            }
        }
    }

    if (cgs.empty()) {
        const float size = std::clamp(m.h * 0.026f, 11.0f, 22.0f);
        const char* empty = "工程里还没有图片资源";
        const float tw = draw::text_width(font, size, empty);
        draw::add_text(dl, font, size,
                       ImVec2((m.w - tw) * 0.5f, (content_top + content_bottom) * 0.5f),
                       IM_COL32(255, 255, 255, 170), empty);
    }
}

// CG 放大预览:盖在整页之上的一层半透明压暗 + 居中大图(保持 16:9)。
// 关闭路径:Esc(在 draw_gallery_page 统一处理)/ 点击图片外区域 / 右上角"关闭"按钮。
// 点击落在图片上不会关闭(玩家可能想凑近看),落在图片以外才关闭。
void draw_cg_zoom_overlay(const Theme& theme, const PageMetrics& m, const ir::Project& project,
                          const GalleryStore& gallery, const GalleryPageParams& params,
                          int* zoom_index) {
    if (*zoom_index < 0) return;
    const std::vector<const ir::Resource*> cgs = collect_cgs(project);
    if (*zoom_index >= static_cast<int>(cgs.size())) {
        *zoom_index = -1; // 资源表变了:越界就退出放大,不崩
        return;
    }
    const ir::Resource& resource = *cgs[static_cast<std::size_t>(*zoom_index)];
    if (!gallery.cg_unlocked(resource.id)) {
        *zoom_index = -1; // 兜底:未解锁绝不放大
        return;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const ImVec2 view(m.w, m.h);

    // 整页压暗(画在页头/页签/网格之上;底栏与页签在下方已提交,视觉被这层盖住)
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), view,
                      draw::theme_col(theme, ThemeColor::BgApp, 230));

    // 点击"图片以外"= 关闭:先垫一块铺满全屏的透明按钮,并把允许重叠打开,
    // 这样随后提交的图片区/关闭按钮仍能拿到悬停,落不到这块背景上的点击才会关掉它。
    ImGui::SetNextItemAllowOverlap();
    ImGui::SetCursorScreenPos(ImVec2(0.0f, 0.0f));
    if (ImGui::InvisibleButton("##cg_zoom_backdrop", view)) {
        *zoom_index = -1;
        return;
    }

    // 16:9 居中,尽量占满可用区,底部留一条提示空间
    const float margin = std::clamp(view.y * 0.05f, 20.0f, 56.0f);
    const float hint_h = std::clamp(view.y * 0.05f, 24.0f, 44.0f);
    const float avail_w = std::max(80.0f, view.x - margin * 2.0f);
    const float avail_h = std::max(60.0f, view.y - margin * 2.0f - hint_h);
    float img_w = avail_w;
    float img_h = img_w * 9.0f / 16.0f;
    if (img_h > avail_h) {
        img_h = avail_h;
        img_w = img_h * 16.0f / 9.0f;
    }
    const ImVec2 imin((view.x - img_w) * 0.5f, (view.y - img_h) * 0.5f);
    const ImVec2 imax(imin.x + img_w, imin.y + img_h);

    // 加载纹理:与缩略图完全同一条 id -> resolve -> TextureManager 链路
    unsigned int texture = 0;
    if (params.resources != nullptr && params.textures != nullptr) {
        const std::string path = params.resources->resolve(resource.id);
        if (!path.empty()) {
            const TextureInfo* info = params.textures->load(path);
            if (info != nullptr && info->valid()) texture = info->gl_texture;
        }
    }
    if (texture != 0) {
        dl->AddImage(static_cast<ImTextureID>(texture), imin, imax);
    } else {
        // 拿不到纹理也给出已解锁的占位(资源 id),而不是黑块
        draw_thumbnail_placeholder(dl, font, theme, imin, imax, true, resource.id);
    }
    // 强调描边:亮青色,一眼看出这是被选中的预览
    dl->AddRect(imin, imax, draw::brand_cyan(230), 2.0f, 0, 2.0f);

    // 图片区再垫一块透明按钮:吃掉落在图片上的点击,避免穿透到下面的网格/关闭
    ImGui::SetNextItemAllowOverlap();
    ImGui::SetCursorScreenPos(imin);
    ImGui::InvisibleButton("##cg_zoom_image", ImVec2(img_w, img_h));

    // 顶部居中的资源名(告诉玩家正在预览哪张) + 一条与图片同宽的弱底带
    const float title_size = std::clamp(view.y * 0.024f, 13.0f, 22.0f);
    const std::string title = draw::ellipsize(font, title_size, resource.id, std::max(0.0f, img_w));
    const float title_w = draw::text_width(font, title_size, title);
    const float band_h = title_size * 1.7f;
    dl->AddRectFilled(ImVec2(imin.x, imin.y - band_h), ImVec2(imax.x, imin.y),
                      draw::theme_col(theme, ThemeColor::BgApp, 165), 3.0f);
    draw::add_text(dl, font, title_size,
                   ImVec2((view.x - title_w) * 0.5f, imin.y - band_h + (band_h - title_size) * 0.5f
                                                    - title_size * 0.55f),
                   draw::theme_col(theme, ThemeColor::TextPrimary, 245), title);

    // 右上角"关闭"按钮(走页面菜单项观感:白色半透明圆角条 + 白字,主题已在其内处理)。
    // 固定锚在视口右上角,避免短视口下相对图片定位跑到屏幕外。
    const float btn_w = std::clamp(view.x * 0.11f, 96.0f, 160.0f);
    const float btn_h = std::clamp(view.y * 0.046f, 28.0f, 44.0f);
    const float corner_pad = std::clamp(view.y * 0.02f, 12.0f, 28.0f);
    const ImVec2 bmax(view.x - corner_pad, corner_pad + btn_h);
    const ImVec2 bmin(bmax.x - btn_w, corner_pad);
    ImGui::PushID("cg_zoom_close");
    if (page_menu_entry_button("##cg_zoom_close_btn", bmin, bmax, "关闭", "Esc", true)) {
        *zoom_index = -1;
    }
    ImGui::PopID();

    // 底部居中提示:告诉玩家怎么退出预览
    const float hint_size = std::clamp(view.y * 0.020f, 11.0f, 17.0f);
    const char* hint = "点击图片外区域 / Esc 关闭预览";
    const float hint_w = draw::text_width(font, hint_size, hint);
    draw::add_text(dl, font, hint_size,
                   ImVec2((view.x - hint_w) * 0.5f, imax.y + (hint_h - hint_size) * 0.5f),
                   draw::theme_col(theme, ThemeColor::TextSecondary, 200), hint);
}

void draw_ending_tab(const Theme& theme, const PageMetrics& m, const ir::Project& project,
                     const GalleryStore& gallery, float content_top) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    const std::vector<EndingEntry> endings = collect_endings(project);
    std::size_t reached_total = 0;
    for (const EndingEntry& entry : endings) {
        if (gallery.ending_reached(entry.scene_id, entry.node_id)) ++reached_total;
    }
    draw_completion(dl, font, m, "结局", reached_total, endings.size());

    const float content_bottom = m.body_bottom - m.header_h * 0.05f;
    const float list_pad = m.pad_x;
    const float col_gap = std::max(10.0f, m.w * 0.02f);
    const float col_w = (m.w - list_pad * 2.0f - col_gap) * 0.5f;
    const float row_h = std::clamp(m.h * 0.052f, 22.0f, 44.0f);
    const float pitch = row_h + std::clamp(m.h * 0.012f, 4.0f, 12.0f);

    const int rows_per_col =
        std::max(1, static_cast<int>(std::floor((content_bottom - content_top + pitch) / pitch)));
    const int capacity = rows_per_col * 2;
    const int max_scroll = std::max(0, static_cast<int>(endings.size()) - capacity);
    handle_wheel(&g_ending_scroll, max_scroll);

    const float badge_w = row_h * 1.25f;
    const float text_size = std::clamp(row_h * 0.46f, 10.0f, 20.0f);

    for (int i = 0; i < capacity; ++i) {
        const int index = g_ending_scroll + i;
        if (index >= static_cast<int>(endings.size())) break;
        const EndingEntry& entry = endings[static_cast<std::size_t>(index)];

        const int col = i % 2;
        const int line = i / 2;
        const float x = list_pad + static_cast<float>(col) * (col_w + col_gap);
        const float y = content_top + static_cast<float>(line) * pitch;
        if (y + row_h > content_bottom + 0.5f) break;

        const bool reached = gallery.ending_reached(entry.scene_id, entry.node_id);
        const int alpha = reached ? 255 : 150;

        // 白条 + 淡青描边:与记录页同一种条目外观,玩家一眼知道是清单。
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + col_w, y + row_h),
                          IM_COL32(255, 255, 255, reached ? 248u : 196u), 1.5f);
        dl->AddRect(ImVec2(x, y), ImVec2(x + col_w, y + row_h),
                    IM_COL32(178, 230, 235, 200), 1.5f, 0, 1.0f);

        // 左侧状态徽标:达成画对勾,未达成画空心圆。
        const ImVec2 badge_center(x + badge_w * 0.5f, y + row_h * 0.5f);
        const float radius = row_h * 0.22f;
        const ImU32 badge_col =
            reached ? draw::theme_col(theme, ThemeColor::SuccessFg)
                    : draw::theme_col(theme, ThemeColor::TextTertiary, 170);
        dl->AddCircle(badge_center, radius, badge_col, 20, std::max(1.0f, row_h * 0.055f));
        if (reached) {
            dl->AddLine(ImVec2(badge_center.x - radius * 0.45f, badge_center.y + radius * 0.02f),
                        ImVec2(badge_center.x - radius * 0.08f, badge_center.y + radius * 0.38f),
                        badge_col, std::max(1.0f, row_h * 0.06f));
            dl->AddLine(ImVec2(badge_center.x - radius * 0.08f, badge_center.y + radius * 0.38f),
                        ImVec2(badge_center.x + radius * 0.50f, badge_center.y - radius * 0.38f),
                        badge_col, std::max(1.0f, row_h * 0.06f));
        }

        const float text_x = x + badge_w;
        float text_right = x + col_w - row_h * 0.30f;

        // 右侧场景名(弱化,右对齐),正文用剩余宽度省略。
        if (!entry.scene_title.empty()) {
            const float detail_size = text_size * 0.86f;
            const std::string detail = draw::ellipsize(
                font, detail_size, entry.scene_title, std::max(0.0f, (text_right - text_x) * 0.4f));
            const float detail_w = draw::text_width(font, detail_size, detail);
            draw::add_text(dl, font, detail_size,
                           ImVec2(text_right - detail_w, y + row_h * 0.5f - detail_size * 0.53f),
                           IM_COL32(78, 110, 122, static_cast<int>(alpha)),
                           detail);
            text_right -= detail_w + row_h * 0.28f;
        }

        const std::string title = draw::ellipsize(
            font, text_size, entry.title, std::max(0.0f, text_right - text_x));
        draw::add_text(dl, font, text_size,
                       ImVec2(text_x, y + row_h * 0.5f - text_size * 0.55f),
                       IM_COL32(24, 66, 88, alpha), title);
    }

    if (endings.empty()) {
        const float size = std::clamp(m.h * 0.026f, 11.0f, 22.0f);
        const char* empty = "工程里还没有结局节点(End 指令)";
        const float tw = draw::text_width(font, size, empty);
        draw::add_text(dl, font, size,
                       ImVec2((m.w - tw) * 0.5f, (content_top + content_bottom) * 0.5f),
                       IM_COL32(255, 255, 255, 170), empty);
    }
}

} // namespace

void set_gallery_scroll(GalleryTab tab, int first_row) {
    const int value = std::max(0, first_row);
    switch (tab) {
        case GalleryTab::Cg:
            g_cg_scroll = value;
            break;
        case GalleryTab::Ending:
            g_ending_scroll = value;
            break;
    }
}

int gallery_scroll(GalleryTab tab) {
    return tab == GalleryTab::Ending ? g_ending_scroll : g_cg_scroll;
}

void draw_gallery_page(const Theme& theme, const ir::Project& project,
                       const GalleryStore& gallery, GalleryPageParams params) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return;

    const gal::ui::UiLayout& layout =
        params.layout != nullptr ? *params.layout : gal::ui::default_layout_ref();
    // 画廊与记录页一样是全屏页面,默认屏幕表里没有它;作者若在工程里加了
    // id=gallery 的屏幕,就用它的标题,否则用内置文案。
    const gal::ui::UiScreen* screen = layout.find_screen("gallery");
    const char* title =
        (screen != nullptr && !screen->title.empty()) ? screen->title.c_str() : "画廊";

    const PageMetrics m = page_metrics(view.x, view.y);
    float title_end_x = 0.0f;
    if (!begin_page("##gallery_page", params.visible, title, theme, m, PageHeaderStyle::Solid,
                    &title_end_x)) {
        return;
    }

    page_header_butterflies(theme, m, title_end_x, 5);

    GalleryTab* tab = params.tab != nullptr ? params.tab : &g_tab;

    // Esc:放大态先退回网格,否则关整页。宿主把画廊打开时的 Esc 关闭交回本页处理
    // (见 player_app.cpp 的 Esc 分支),这里统一收口,避免一套键两处打架。
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (g_cg_zoom_index >= 0 && *tab == GalleryTab::Cg) g_cg_zoom_index = -1;
        else if (params.visible != nullptr) *params.visible = false;
    }

    const float content_top = draw_tab_bar(theme, m, tab);

    switch (*tab) {
        case GalleryTab::Cg:
            draw_cg_tab(theme, m, project, gallery, params, content_top);
            break;
        case GalleryTab::Ending:
            draw_ending_tab(theme, m, project, gallery, content_top);
            break;
    }

    // ---- 底栏:沿用 7 项白色菜单条,画廊没有自己的图标,故不高亮任何项 ----
    PageMenuState state;
    state.enabled[static_cast<int>(PageMenu::Save)] = params.menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Load)] = params.menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Config)] = params.menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Record)] = true;
    state.enabled[static_cast<int>(PageMenu::Title)] = params.menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Quit)] = params.menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Back)] = true;

    const PageMenu hit = page_menu_bar(theme, m, state);
    switch (hit) {
        case PageMenu::None:
            break;
        case PageMenu::Back:
            if (params.visible != nullptr) *params.visible = false;
            break;
        default:
            if (params.menu) params.menu(hit);
            break;
    }

    // 放大预览最后画:盖在页头/页签/网格/底栏之上,压住整页。
    // 它内部先垫一块全屏透明按钮,底栏等先提交的控件点击会被它挡住,不会误触。
    draw_cg_zoom_overlay(theme, m, project, gallery, params, &g_cg_zoom_index);

    end_page();
}

} // namespace gal::game