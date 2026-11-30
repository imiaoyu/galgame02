#pragma once

// ---------------------------------------------------------------------------
// 标题画面与游戏内菜单（Esc 菜单）。
//
// 商业 galgame 的基本盘：进游戏先看到标题（新游戏/继续/设置/退出），
// 游戏里按 Esc 弹出菜单（继续/存档/读档/设置/返回标题/退出）。
// 本文件只负责"画出来并报告玩家点了哪一项"，状态机与存档读档由宿主负责。
//
// 文案 / 动作 / 几何 / 配色来自 gal::ui::UiLayout 的 screens 与 panel 元素，
// 视觉基座统一走 gal::game::ui_kit（圆角、留白、分组标题、按钮样式），
// 避免标题画面与对话框像两个不同的产品。layout 传 nullptr 时使用内置默认布局。
// ---------------------------------------------------------------------------

#include "gal/ui/theme.h"

#include <string>

namespace gal::ui {
struct UiLayout; // 只需要指针，完整定义在 .cpp 里包含
}

namespace gal::game {

enum class TitleAction {
    None,
    NewGame,
    Continue,
    Gallery,
    Settings,
    Quit,
};

enum class GameMenuAction {
    None,
    Resume,
    Save,
    Load,
    Gallery,
    Settings,
    BackToTitle,
    Quit,
};

struct TitleScreenInfo {
    std::string game_title;   // 作品名
    std::string subtitle;     // 副标题（一行小字，可空）
    std::string version;      // 右下角版本号（可空）
    bool has_continue = false;// 是否存在可继续的存档
    std::string continue_hint;// 继续项右侧说明，例如「11-26 00:12 · 第 3 话」
};

// 全屏标题画面。返回玩家选中的动作（None 表示没选）。
// layout 为 nullptr 时回退到 UiLayout::default_layout() 的静态默认。
TitleAction draw_title_screen(const TitleScreenInfo& info, const gal::ui::Theme& theme,
                              const gal::ui::UiLayout* layout = nullptr);

// 游戏内 Esc 菜单（覆盖在画面上的半透明面板）。返回玩家选中的动作。
// can_save / can_back_to_title 只影响对应条目的 enabled，不隐藏条目（位置稳定）。
GameMenuAction draw_game_menu(const gal::ui::Theme& theme, bool can_save,
                              bool can_back_to_title, const gal::ui::UiLayout* layout = nullptr);

} // namespace gal::game
