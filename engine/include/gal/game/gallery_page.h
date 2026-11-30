#pragma once

// ---------------------------------------------------------------------------
// GALLERY(画廊:CG 鉴赏 + 结局表)全屏页。
//
// 外壳完全复用 game_page 的页面语言(begin_page / end_page / page_metrics /
// page_menu_bar / page_header_butterflies / page_menu_entry_button),
// 配色与文字走 game_draw(theme_col / add_text / ellipsize),
// 缩略图与存档页同一套 TextureManager + ResourceManager(见 save_overlay.cpp)。
//
// 页面只负责"画",数据来源:
//   - 工程里所有 type == "image" 的资源 = 潜在 CG(按资源表顺序展示)
//   - 工程里所有含 ActionType::End 的节点 = 结局节点
//   - 解锁状态由 GalleryStore 提供(纯数据层,可无头单测)
//
// 两个页签共用一个整页窗口,用 page_scope 记住当前页(0=CG,1=结局),
// 由宿主保存;传 nullptr 时使用文件级内置状态。
// ---------------------------------------------------------------------------

#include "gal/game/game_page.h"

namespace gal::ui {
struct Theme;
struct UiLayout;
} // namespace gal::ui

namespace gal::ir {
struct Project;
} // namespace gal::ir

namespace gal::game {

class GalleryStore;
class ResourceManager;
class TextureManager;

enum class GalleryTab { Cg = 0, Ending = 1 };

struct GalleryPageParams {
    bool* visible = nullptr;                     // 非空时 BACK 会把它置 false
    GalleryTab* tab = nullptr;                   // 当前页签;空则用内置状态
    const gal::ui::UiLayout* layout = nullptr;   // 空则用 default_layout_ref()
    const ResourceManager* resources = nullptr;  // 空:缩略图画占位块 + 资源名
    TextureManager* textures = nullptr;          // 空:同上(绝不硬接 GL)
    PageMenuHandler menu;                        // 底栏 CONFIG/RECORD/TITLE/QUIT 路由
};

// 画整页(含外壳与底栏)。返回时已配平 end_page()。
void draw_gallery_page(const gal::ui::Theme& theme, const gal::ir::Project& project,
                       const GalleryStore& gallery, GalleryPageParams params = {});

// 页签内滚动位置(按行计)。宿主打开页面时可复位,避免上次翻到一半的位置残留。
void set_gallery_scroll(GalleryTab tab, int first_row);
int gallery_scroll(GalleryTab tab);

} // namespace gal::game