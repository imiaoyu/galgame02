#pragma once

// ---------------------------------------------------------------------------
// 游戏侧 UI 组件基座（标题 / 菜单 / 存档 / 回看 / 设置共用）。
//
// 为什么单独抽一层：这些窗口此前各写各的，圆角、留白、按钮高度、分组标题
// 全都不一致，玩家看到的是"五个不同的人做的界面"。这里只统一"长什么样"，
// 不碰窗口管理与业务状态。
//
// 两类 API：
//   - 纯绘制版（*_visual / draw_panel / draw_window_header）：只往 ImDrawList
//     写图元，不创建 ImGui 控件。编辑器设计器直接拿它画预览。
//   - 交互版（draw_menu_*）：InvisibleButton + 上面的纯绘制版，运行库用。
//   两者共用同一套绘制体，杜绝"预览和实机两套外观"。
// ---------------------------------------------------------------------------

#include "gal/ui/theme.h"
#include "gal/ui/ui_layout.h"

#include "imgui.h"

namespace gal::game::ui_kit {

// UiStyle 的四个颜色通道。resolve_color 负责 token/显式色 + alpha/opacity。
enum class UiStyleRole { Fill, Border, Text, Hover };

// 取对应通道颜色，返回 ImU32(0xAABBGGRR)。
// Hover 通道未配置（token<0 且 rgba==0）时退化到 Fill，Fill 也为空时退化到
// 主题的 BgHover —— 保证"悬停一定有可见反馈"。
ImU32 style_color(const gal::ui::Theme& theme, const gal::ui::UiStyle& style,
                  UiStyleRole role);

// 按元素 rect/anchor 摆好下一个 ImGui 窗口。resolve_window_rect 已经把 anchor
// 折算成左上角，这里直接把解算出的 x/y 作为窗口原点，不再重复施加 pivot。
void place_window(const gal::ui::UiElement& element, float view_w, float view_h);

// 窗口底板：柔和投影 + 垂直渐变（顶浅底深）+ 圆角双线边框 + 顶部短缎带/角装饰。
// pmin/pmax 为屏幕坐标。所有颜色从 style_color 或 Theme token 派生。
void draw_panel(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                const gal::ui::Theme& theme, const gal::ui::UiElement& element);

// 面板顶部标题区：左侧强调竖条 + 小圆点/缎带装饰 + 标题文字 + 下方细分隔线。
void draw_window_header(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                        const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                        const char* title);

// 标题栏高度与内容起点的唯一公式。运行时窗口、存档网格、设计器预览共用，
// 避免"标题栏改了、内容起点还按旧公式算"导致内容压在标题上。
float window_header_height(const gal::ui::UiElement& element, float panel_h);
ImVec2 window_content_origin(const gal::ui::UiElement& element, const ImVec2& pmin,
                             const ImVec2& pmax);

// 指定 drawlist 的压暗层：全屏覆盖层必须画在自己的窗口 drawlist 里，
// 否则会被游戏舞台（窗口 drawlist）盖住。dl 为空时退回背景 drawlist。
void dim_backdrop(ImDrawList* dl, const gal::ui::Theme& theme, float alpha = 0.62f);

// 纯绘制版本：设计器拿它画预览，不创建任何 ImGui 控件。
// pmin/pmax 为屏幕坐标；未知/空 label 只画底纹，不写越界内存。
void draw_menu_button_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                             const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                             const char* label, const char* hint, bool hovered, bool enabled);
void draw_slider_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                        const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                        const char* label, float value, float min_value, float max_value,
                        bool hovered, bool enabled);
void draw_toggle_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                        const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                        const char* label, bool value, bool hovered, bool enabled);

// 交互版本：InvisibleButton + 上面的 *_visual，返回本帧是否被操作。
// slider 支持按下拖动；空指针/空标签/非法区间安全返回 false，不写 NaN。
bool draw_menu_button(const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                      const char* label, const char* hint, bool enabled, const ImVec2& size);
bool draw_menu_slider(const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                      const char* label, float* value, float min_value, float max_value,
                      bool enabled, const ImVec2& size);
bool draw_menu_toggle(const gal::ui::Theme& theme, const gal::ui::UiElement& element,
                      const char* label, bool* value, bool enabled, const ImVec2& size);

// ---------------------------------------------------------------------------
// 以下为既有 API，签名与行为保持不变，其他模块仍在使用。
// ---------------------------------------------------------------------------

// 统一的窗口外观：圆角、内边距、边框色。进出必须成对。
void push_window_style(const gal::ui::Theme& theme, float rounding = 14.0f);
void pop_window_style();

// 全屏压暗层（覆盖层用）。返回值仅表示"这一层是否被点击"，调用方可忽略。
void dim_backdrop(const gal::ui::Theme& theme, float alpha = 0.62f);

// 分组标题：左侧强调竖条 + 次级文字。用于设置分组、存档分组等。
void section_title(const gal::ui::Theme& theme, const char* text);

// 标题画面 / Esc 菜单用的大按钮：整行宽、hover 时底色与左侧强调条同时出现。
// hint 非空时在右侧显示灰色说明（例如「上次存档：11-26 00:12」）。
bool menu_button(const gal::ui::Theme& theme, const char* label, const char* hint = nullptr,
                 float height = 46.0f);

// 窗口底栏用的小按钮。primary=true 时用强调色填充（用于「保存」「确定」）。
bool action_button(const gal::ui::Theme& theme, const char* label, bool primary = false,
                   ImVec2 size = ImVec2(0.0f, 0.0f));

// 次要说明文字（灰、自动换行）。
void notice_text(const gal::ui::Theme& theme, const char* text);

} // namespace gal::game::ui_kit
