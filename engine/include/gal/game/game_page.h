#pragma once

// ---------------------------------------------------------------------------
// 全屏页面外壳（存档 / 读档 / 记录 / 设置 / 回看共用）。
//
// 参考图（1268×714）的构图：
//   y=  0..63   顶部标题带（大号标题 + 右侧页码/完成度）
//   y= 64..648  内容区
//   y=649..713  白色菜单条：SAVE LOAD CONFIG RECORD TITLE QUIT BACK
//
// 存档页此前把这些画在 save_overlay.cpp 里；记录/设置/回看如果再各写一份，
// 改一处忘三处只是时间问题。这里只负责"页面外壳与底栏"，
// 内容与状态仍归各页面自己。
// ---------------------------------------------------------------------------

#include "gal/ui/theme.h"

#include "imgui.h"

#include <functional>

namespace gal::game {

struct PageMetrics {
    float w = 0.0f;
    float h = 0.0f;
    float pad_x = 0.0f;
    float header_h = 0.0f;
    float body_top = 0.0f;    // 标题带下缘
    float body_bottom = 0.0f; // 菜单条上缘
    float status_y = 0.0f;    // 可选状态栏（设置页用），记录页不使用
    float status_h = 0.0f;
    float menu_y = 0.0f;
    float menu_h = 0.0f;
};

// 参考图实测：标题带 63px、菜单条 65px、左右边距 29px（1268 基准）。
PageMetrics page_metrics(float w, float h);

enum class PageMenu {
    None = -1,
    Save = 0,
    Load = 1,
    Config = 2,
    Record = 3,
    Title = 4,
    Quit = 5,
    Back = 6,
};
inline constexpr int kPageMenuItemCount = 7;

// 底栏动作回调：页面自己不处理的项（CONFIG/RECORD/TITLE/QUIT）交给宿主路由。
using PageMenuHandler = std::function<void(PageMenu)>;

struct PageMenuState {
    bool enabled[kPageMenuItemCount] = {false, false, false, false, false, false, true};
    bool active[kPageMenuItemCount] = {false, false, false, false, false, false, false};
};

enum class PageHeaderStyle {
    Subtle,  // 存档页：深蓝底 + 白色大标题，无独立色带
    Solid,   // 记录页：参考图里是整条亮青色带，标题反白
    Bare,    // 回看：只有半透明压暗，没有标题带与标题（参考图就没有）
    Blank,   // 标题画面：与 Subtle 同一份底色，但标题/下划线由画面自己排版
    Overlay, // Esc 暂停：半透明深蓝（透出游戏画面）+ 无标题带，条目自排版
};

// 开一个铺满视口的页面窗口并画背景/标题带。返回 true 时必须调用 end_page()。
// title_end_x 非空时回填标题右缘（供页码控件定位）。
bool begin_page(const char* window_id, bool* visible, const char* title,
                const gal::ui::Theme& theme, const PageMetrics& m, PageHeaderStyle style,
                float* title_end_x = nullptr);
void end_page();

// 状态栏底板（存档页的"自动档 + 页码"、设置页的提示条）。
void page_status_base(const gal::ui::Theme& theme, const PageMetrics& m);

// 画底部菜单条并返回本帧被点中的项。未命中返回 PageMenu::None。
PageMenu page_menu_bar(const gal::ui::Theme& theme, const PageMetrics& m,
                       const PageMenuState& state);

// 标题带上散落的蝴蝶装饰（记录页参考图沿色带排了一列）。
void page_header_butterflies(const gal::ui::Theme& theme, const PageMetrics& m,
                             float title_end_x, int count);

// 页面语言的菜单项：白色半透明圆角条 + 白字，悬停提亮并亮起青色强调条，
// 禁用 45% 变暗。标题画面与 Esc 暂停菜单共用——此前标题用 ui_kit 胶囊按钮、
// 暂停用元素样式面板，两者与"页面"观感是脱节的。
// 纯绘制版供设计器/无交互场景使用；交互版内部做 InvisibleButton 命中。
void page_menu_entry_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                            const char* label, const char* hint, bool hovered, bool enabled);
bool page_menu_entry_button(const char* id, const ImVec2& pmin, const ImVec2& pmax,
                            const char* label, const char* hint, bool enabled);

} // namespace gal::game
