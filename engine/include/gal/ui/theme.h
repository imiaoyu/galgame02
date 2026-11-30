#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace gal::ui {

// 语义色 token。命名规则：类别.角色.状态（见 docs/UI框架架构.md）。
enum class ThemeColor : int {
    BgApp,
    BgPanel,
    BgSurface,
    BgRaised,
    BgInput,
    BgHover,
    BgActive,
    BgSelected,
    BgDisabled,
    TextPrimary,
    TextSecondary,
    TextTertiary,
    TextDisabled,
    TextOnAccent,
    BorderDefault,
    BorderStrong,
    BorderFocus,
    AccentPrimary,
    AccentHover,
    AccentActive,
    AccentSubtle,
    SuccessFg,
    SuccessSubtle,
    WarningFg,
    WarningSubtle,
    DangerFg,
    DangerSubtle,
    InfoFg,
    InfoSubtle,
    NodeBg,
    NodeBorder,
    NodeSelected,
    LinkDefault,
    LinkActive,
    GridLine,
    Count
};

inline constexpr std::size_t kThemeColorCount = static_cast<std::size_t>(ThemeColor::Count);

// token 名字 -> 枚举，便于日志、主题编辑面板与 JSON 互转
const char* token_name(ThemeColor color);
ThemeColor token_from_name(const std::string& name);

struct ContrastIssue {
    ThemeColor foreground = ThemeColor::TextPrimary;
    ThemeColor background = ThemeColor::BgPanel;
    double ratio = 0.0;
};

// 主题：颜色 token + 排版/间距/图标/动效参数。
// 颜色按 RGBA（0xRRGGBBAA）存储；ImGui 的 ABGR 转换放在 UI 适配层完成。
struct Theme {
    int version = 1;
    std::string name = "dark";

    std::array<std::uint32_t, kThemeColorCount> colors{};

    // 间距（100% DPI 基准）
    int space_xs = 4;
    int space_sm = 8;
    int space_md = 12;
    int space_lg = 16;
    int space_xl = 24;
    int space_xxl = 32;

    // 圆角
    int radius_none = 0;
    int radius_sm = 4;
    int radius_md = 8;
    int radius_lg = 12;
    int radius_pill = 999;

    // 字体
    std::string font_family_ui = "Noto Sans CJK SC";
    std::string font_family_mono = "JetBrains Mono";
    int font_size_xs = 11;
    int font_size_sm = 12;
    int font_size_md = 13;
    int font_size_lg = 15;
    int font_size_xl = 18;
    int font_weight_regular = 400;
    int font_weight_medium = 500;
    float font_line_height = 1.6f;

    // 图标
    int icon_size_sm = 14;
    int icon_size_md = 16;
    int icon_size_lg = 20;

    // 动效（毫秒）
    int motion_fast_ms = 120;
    int motion_normal_ms = 200;
    int motion_slow_ms = 320;

    static Theme builtin_dark();
    static Theme builtin_light();
    // 柔和樱粉/奶油预设：示例 Galgame 的标题、菜单、存档、设置、回看默认外观。
    // 仍走同一套语义 token，所以作者换色/换肤不需要改控件代码。
    static Theme builtin_sweet();
    // Summer Pockets 风预设：浅底清爽海蓝，对白区文字走布局里的显式白色，
    // 编辑器/菜单仍用深青文字保证对比度达标。
    static Theme builtin_summerpockets();

    std::uint32_t color(ThemeColor c) const;
    void set_color(ThemeColor c, std::uint32_t rgba);

    // 序列化：颜色与全部非颜色参数都进 JSON，避免"只有颜色能存"的缺口
    bool load_json(const std::string& text, std::string* error);
    std::string to_json() const;

    static std::uint32_t parse_color(const std::string& text, bool* ok = nullptr);
    static std::string color_to_hex(std::uint32_t rgba);

    static double relative_luminance(std::uint32_t rgba);
    static double contrast_ratio(std::uint32_t a, std::uint32_t b);

    // 检查所有前景/背景配对的对比度，返回不达标的组合
    std::vector<ContrastIssue> contrast_failures(double min_ratio = 4.5) const;
};

} // namespace gal::ui
