#include "gal/ui/theme.h"

#include "gal/core/json.h"

#include <cmath>
#include <cstdio>

namespace gal::ui {
namespace {

struct ColorEntry {
    ThemeColor color;
    const char* name;
    std::uint32_t dark;
    std::uint32_t light;
};

// 深色 / 浅色双预设，与 docs/UI框架架构.md 的 token 表保持一致
constexpr ColorEntry kColorTable[] = {
    {ThemeColor::BgApp, "bg.app", 0x1A1B1DFF, 0xF4F5F7FF},
    {ThemeColor::BgPanel, "bg.panel", 0x232428FF, 0xFFFFFFFF},
    {ThemeColor::BgSurface, "bg.surface", 0x2C2E32FF, 0xF0F1F4FF},
    {ThemeColor::BgRaised, "bg.raised", 0x35373CFF, 0xFFFFFFFF},
    {ThemeColor::BgInput, "bg.input", 0x17181AFF, 0xFFFFFFFF},
    {ThemeColor::BgHover, "bg.hover", 0x3E4147FF, 0xE6E8ECFF},
    {ThemeColor::BgActive, "bg.active", 0x4A4E55FF, 0xD8DBE0FF},
    {ThemeColor::BgSelected, "bg.selected", 0x23405FFF, 0xDCE9FAFF},
    {ThemeColor::BgDisabled, "bg.disabled", 0x2A2B2EFF, 0xECEEF0FF},
    {ThemeColor::TextPrimary, "text.primary", 0xF2F3F5FF, 0x1A1C1FFF},
    {ThemeColor::TextSecondary, "text.secondary", 0xBCBEC4FF, 0x52565EFF},
    {ThemeColor::TextTertiary, "text.tertiary", 0x8E9199FF, 0x6B6F77FF},
    {ThemeColor::TextDisabled, "text.disabled", 0x666970FF, 0xA6AAB1FF},
    {ThemeColor::TextOnAccent, "text.onAccent", 0xFFFFFFFF, 0xFFFFFFFF},
    {ThemeColor::BorderDefault, "border.default", 0x3A3D43FF, 0xD3D7DDFF},
    {ThemeColor::BorderStrong, "border.strong", 0x555961FF, 0xAEB4BDFF},
    {ThemeColor::BorderFocus, "border.focus", 0x4A90E2FF, 0x2F6FCCFF},
    {ThemeColor::AccentPrimary, "accent.primary", 0x2F6FCCFF, 0x2F6FCCFF},
    {ThemeColor::AccentHover, "accent.hover", 0x3373D6FF, 0x24589FFF},
    {ThemeColor::AccentActive, "accent.active", 0x2B6ACBFF, 0x1C4A8CFF},
    {ThemeColor::AccentSubtle, "accent.subtle", 0x1B3050FF, 0xE6F0FCFF},
    {ThemeColor::SuccessFg, "success.fg", 0x4ADE80FF, 0x1E7A46FF},
    {ThemeColor::SuccessSubtle, "success.subtle", 0x193A2AFF, 0xE4F5EAFF},
    {ThemeColor::WarningFg, "warning.fg", 0xFBBF24FF, 0x8A5A00FF},
    {ThemeColor::WarningSubtle, "warning.subtle", 0x3A2E12FF, 0xFFF4D6FF},
    {ThemeColor::DangerFg, "danger.fg", 0xF87171FF, 0xC0392BFF},
    {ThemeColor::DangerSubtle, "danger.subtle", 0x3A1C1CFF, 0xFDE9E7FF},
    {ThemeColor::InfoFg, "info.fg", 0x60A5FAFF, 0x1A5FA6FF},
    {ThemeColor::InfoSubtle, "info.subtle", 0x1B304AFF, 0xE6F0FAFF},
    {ThemeColor::NodeBg, "node.bg", 0x2C2E32FF, 0xFFFFFFFF},
    {ThemeColor::NodeBorder, "node.border", 0x555961FF, 0xC8CDD4FF},
    {ThemeColor::NodeSelected, "node.selected", 0x3B82F6FF, 0x2F6FCCFF},
    {ThemeColor::LinkDefault, "link.default", 0x8E9199FF, 0x8E9299FF},
    {ThemeColor::LinkActive, "link.active", 0x4A90E2FF, 0x2F6FCCFF},
    {ThemeColor::GridLine, "grid.line", 0x26282BFF, 0xE8EAEDFF},
};

struct ContrastPair {
    ThemeColor foreground;
    ThemeColor background;
    bool required; // true = 必须达标；false = 仅提示（禁用态等）
};

constexpr ContrastPair kContrastPairs[] = {
    {ThemeColor::TextPrimary, ThemeColor::BgPanel, true},
    {ThemeColor::TextPrimary, ThemeColor::BgSurface, true},
    {ThemeColor::TextSecondary, ThemeColor::BgPanel, true},
    {ThemeColor::TextTertiary, ThemeColor::BgPanel, true},
    {ThemeColor::TextOnAccent, ThemeColor::AccentPrimary, true},
    {ThemeColor::TextOnAccent, ThemeColor::AccentHover, true},
    {ThemeColor::TextOnAccent, ThemeColor::AccentActive, true},
    // 强调色作为"填充"使用，作为"文字"使用的是 link.active
    {ThemeColor::LinkActive, ThemeColor::BgPanel, true},
    {ThemeColor::SuccessFg, ThemeColor::SuccessSubtle, true},
    {ThemeColor::WarningFg, ThemeColor::WarningSubtle, true},
    {ThemeColor::DangerFg, ThemeColor::DangerSubtle, true},
    {ThemeColor::InfoFg, ThemeColor::InfoSubtle, true},
    {ThemeColor::TextDisabled, ThemeColor::BgPanel, false},
};

std::uint32_t hex_to_rgba(const std::string& text, bool* ok) {
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string body = text;
    if (!body.empty() && body[0] == '#') body.erase(body.begin());
    if (body.size() != 6 && body.size() != 8) {
        if (ok != nullptr) *ok = false;
        return 0;
    }
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < body.size(); i += 2) {
        const int hi = digit(body[i]);
        const int lo = digit(body[i + 1]);
        if (hi < 0 || lo < 0) {
            if (ok != nullptr) *ok = false;
            return 0;
        }
        // 每轮消耗两个十六进制位，因此左移 8 位再拼接 hi/lo
        value = (value << 8) | (static_cast<std::uint32_t>(hi) << 4) |
                static_cast<std::uint32_t>(lo);
    }
    // 6 位色是 "#RRGGBB"，要补在最低字节（0xRRGGBBAA），不能前插：
    // 前插会得到 0xFFRRGGBB，把红色当成 alpha，表现为"设了颜色却全透明"。
    if (body.size() == 6) value = (value << 8) | 0x000000FFu;
    if (ok != nullptr) *ok = true;
    return value;
}

void assign_if_number(const gal::core::Json& node, int* target) {
    if (node.type == gal::core::Json::Type::Number) *target = static_cast<int>(node.number);
}

void assign_if_number(const gal::core::Json& node, float* target) {
    if (node.type == gal::core::Json::Type::Number) *target = static_cast<float>(node.number);
}

void assign_if_string(const gal::core::Json& node, std::string* target) {
    if (node.type == gal::core::Json::Type::String) *target = node.text;
}

} // namespace

const char* token_name(ThemeColor color) {
    for (const auto& entry : kColorTable) {
        if (entry.color == color) return entry.name;
    }
    return "unknown";
}

ThemeColor token_from_name(const std::string& name) {
    for (const auto& entry : kColorTable) {
        if (name == entry.name) return entry.color;
    }
    return ThemeColor::Count;
}

Theme Theme::builtin_dark() {
    Theme theme;
    theme.name = "dark";
    for (const auto& entry : kColorTable) {
        theme.colors[static_cast<std::size_t>(entry.color)] = entry.dark;
    }
    return theme;
}

Theme Theme::builtin_light() {
    Theme theme;
    theme.name = "light";
    for (const auto& entry : kColorTable) {
        theme.colors[static_cast<std::size_t>(entry.color)] = entry.light;
    }
    return theme;
}

Theme Theme::builtin_sweet() {
    // 以浅色预设为底，只覆盖"玩家能看到的界面"语义色：
    // 奶油白面板 + 樱粉强调 + 深梅文字。对比度按 4.5:1 选色，
    // 因此浅粉底上的灰字不会糊掉，白字落在强调色上也清楚。
    Theme theme = builtin_light();
    theme.name = "sweet";
    const auto set = [&theme](ThemeColor token, std::uint32_t rgba) {
        theme.set_color(token, rgba);
    };
    set(ThemeColor::BgApp, 0xFFF3EDF1FF);
    set(ThemeColor::BgPanel, 0xFFFDF8FAFF);
    set(ThemeColor::BgSurface, 0xFFFFF1F6FF);
    set(ThemeColor::BgRaised, 0xFFFFFFFFFF);
    set(ThemeColor::BgInput, 0xFFFFFBFDFF);
    set(ThemeColor::BgHover, 0xFFFBE3ECFF);
    set(ThemeColor::BgActive, 0xFFF7CEDFFF);
    set(ThemeColor::BgSelected, 0xFFF9DCE8FF);
    set(ThemeColor::BgDisabled, 0xFFF1EBEEFF);

    set(ThemeColor::TextPrimary, 0xFF4A3340FF);
    set(ThemeColor::TextSecondary, 0xFF785E6BFF);
    set(ThemeColor::TextTertiary, 0xFF7F6A75FF);
    set(ThemeColor::TextDisabled, 0xFFBCAEB6FF);
    set(ThemeColor::TextOnAccent, 0xFFFFFFFFFF);

    set(ThemeColor::BorderDefault, 0xFFE9C9D6FF);
    set(ThemeColor::BorderStrong, 0xFFD99BB4FF);
    set(ThemeColor::BorderFocus, 0xFFC24C79FF);
    set(ThemeColor::AccentPrimary, 0xFFC24C79FF);
    set(ThemeColor::AccentHover, 0xFFB83E6CFF);
    set(ThemeColor::AccentActive, 0xFFA83663FF);
    set(ThemeColor::AccentSubtle, 0xFFFFE4EEFF);

    set(ThemeColor::SuccessFg, 0xFF2F7A50FF);
    set(ThemeColor::SuccessSubtle, 0xFFE4F3E9FF);
    set(ThemeColor::WarningFg, 0xFF8A5A00FF);
    set(ThemeColor::WarningSubtle, 0xFFFFF2DBFF);
    set(ThemeColor::DangerFg, 0xFFB03A48FF);
    set(ThemeColor::DangerSubtle, 0xFFFFE7EAFF);
    set(ThemeColor::InfoFg, 0xFF1A5FA6FF);
    set(ThemeColor::InfoSubtle, 0xFFE9F1FBFF);
    set(ThemeColor::LinkActive, 0xFFB7416FFF);
    set(ThemeColor::NodeSelected, 0xFFC24C79FF);
    return theme;
}

Theme Theme::builtin_summerpockets() {
    // 以浅色预设为底，覆盖为"海岛夏色"：浅青白面板 + 海蓝强调 + 深青文字。
    // 对白区文字不走这里的 TextPrimary（那要保证编辑器浅底可读），
    // 而是布局数据里的显式白色 —— 与 Summer Pockets 截图一致。
    Theme theme = builtin_light();
    theme.name = "summerpockets";
    const auto set = [&theme](ThemeColor token, std::uint32_t rgba) {
        theme.set_color(token, rgba);
    };
    set(ThemeColor::BgApp, 0xFFEAF5F9FF);
    set(ThemeColor::BgPanel, 0xFFF2FAFCFF);
    set(ThemeColor::BgSurface, 0xFFE3F3F7FF);
    set(ThemeColor::BgRaised, 0xFFFFFFFFFF);
    set(ThemeColor::BgInput, 0xFFF7FBFDFF);
    set(ThemeColor::BgHover, 0xFFD9EDF3FF);
    set(ThemeColor::BgActive, 0xFFC0E1EAFF);
    set(ThemeColor::BgSelected, 0xFFCCE7EFFF);
    set(ThemeColor::BgDisabled, 0xFFE7EEF1FF);

    set(ThemeColor::TextPrimary, 0xFF16303AFF);
    set(ThemeColor::TextSecondary, 0xFF3D5B66FF);
    set(ThemeColor::TextTertiary, 0xFF4E6E7AFF);
    set(ThemeColor::TextDisabled, 0xFF9FB2BAFF);
    set(ThemeColor::TextOnAccent, 0xFFFFFFFFFF);

    set(ThemeColor::BorderDefault, 0xFFBFDCE5FF);
    set(ThemeColor::BorderStrong, 0xFF8FC0D1FF);
    set(ThemeColor::BorderFocus, 0xFF1E6F8CFF);
    set(ThemeColor::AccentPrimary, 0xFF2E7F96FF);
    set(ThemeColor::AccentHover, 0xFF26728AFF);
    set(ThemeColor::AccentActive, 0xFF1E6278FF);
    set(ThemeColor::AccentSubtle, 0xFFD5EDF4FF);

    set(ThemeColor::SuccessFg, 0xFF2F7A50FF);
    set(ThemeColor::SuccessSubtle, 0xFFE4F3E9FF);
    set(ThemeColor::WarningFg, 0xFF8A5A00FF);
    set(ThemeColor::WarningSubtle, 0xFFFFF2DBFF);
    set(ThemeColor::DangerFg, 0xFFB03A48FF);
    set(ThemeColor::DangerSubtle, 0xFFFFE7EAFF);
    set(ThemeColor::InfoFg, 0xFF1A5FA6FF);
    set(ThemeColor::InfoSubtle, 0xFFE9F1FBFF);
    set(ThemeColor::LinkActive, 0xFF1E6F8CFF);
    set(ThemeColor::NodeSelected, 0xFF2E7F96FF);
    return theme;
}

std::uint32_t Theme::color(ThemeColor c) const {
    const auto index = static_cast<std::size_t>(c);
    if (index >= kThemeColorCount) return 0;
    return colors[index];
}

void Theme::set_color(ThemeColor c, std::uint32_t rgba) {
    const auto index = static_cast<std::size_t>(c);
    if (index < kThemeColorCount) colors[index] = rgba;
}

std::uint32_t Theme::parse_color(const std::string& text, bool* ok) {
    return hex_to_rgba(text, ok);
}

std::string Theme::color_to_hex(std::uint32_t rgba) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "#%08X", rgba);
    return std::string(buffer);
}

double Theme::relative_luminance(std::uint32_t rgba) {
    auto channel = [](std::uint32_t raw) -> double {
        const double c = static_cast<double>(raw) / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const double r = channel((rgba >> 24) & 0xFFu);
    const double g = channel((rgba >> 16) & 0xFFu);
    const double b = channel((rgba >> 8) & 0xFFu);
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

double Theme::contrast_ratio(std::uint32_t a, std::uint32_t b) {
    const double la = relative_luminance(a);
    const double lb = relative_luminance(b);
    const double lighter = la > lb ? la : lb;
    const double darker = la > lb ? lb : la;
    return (lighter + 0.05) / (darker + 0.05);
}

std::vector<ContrastIssue> Theme::contrast_failures(double min_ratio) const {
    std::vector<ContrastIssue> issues;
    for (const auto& pair : kContrastPairs) {
        if (!pair.required) continue;
        const double ratio = contrast_ratio(color(pair.foreground), color(pair.background));
        if (ratio < min_ratio) {
            issues.push_back({pair.foreground, pair.background, ratio});
        }
    }
    return issues;
}

bool Theme::load_json(const std::string& text, std::string* error) {
    gal::core::Json root;
    std::string parse_error;
    if (!gal::core::JsonParser::parse(text, &root, &parse_error)) {
        if (error != nullptr) *error = "主题 JSON 解析失败：" + parse_error;
        return false;
    }
    if (root.type != gal::core::Json::Type::Object) {
        if (error != nullptr) *error = "主题 JSON 根节点必须是对象";
        return false;
    }

    if (const auto* version_node = root.find("version")) {
        if (version_node->type == gal::core::Json::Type::Number) {
            this->version = static_cast<int>(version_node->number);
        }
    }
    if (const auto* name_node = root.find("name")) assign_if_string(*name_node, &this->name);

    if (const auto* colors_node = root.find("colors")) {
        if (colors_node->type != gal::core::Json::Type::Object) {
            if (error != nullptr) *error = "colors 必须是对象";
            return false;
        }
        for (const auto& kv : colors_node->members) {
            const ThemeColor token = token_from_name(kv.first);
            if (token == ThemeColor::Count) {
                if (error != nullptr) *error = "未知颜色 token：" + kv.first;
                return false;
            }
            bool ok = false;
            const std::uint32_t rgba = hex_to_rgba(kv.second.as_string(), &ok);
            if (!ok) {
                if (error != nullptr) *error = "颜色值格式错误：" + kv.first;
                return false;
            }
            set_color(token, rgba);
        }
    }

    if (const auto* spacing = root.find("spacing")) {
        if (const auto* v = spacing->find("xs")) assign_if_number(*v, &space_xs);
        if (const auto* v = spacing->find("sm")) assign_if_number(*v, &space_sm);
        if (const auto* v = spacing->find("md")) assign_if_number(*v, &space_md);
        if (const auto* v = spacing->find("lg")) assign_if_number(*v, &space_lg);
        if (const auto* v = spacing->find("xl")) assign_if_number(*v, &space_xl);
        if (const auto* v = spacing->find("xxl")) assign_if_number(*v, &space_xxl);
    }
    if (const auto* radius = root.find("radius")) {
        if (const auto* v = radius->find("none")) assign_if_number(*v, &radius_none);
        if (const auto* v = radius->find("sm")) assign_if_number(*v, &radius_sm);
        if (const auto* v = radius->find("md")) assign_if_number(*v, &radius_md);
        if (const auto* v = radius->find("lg")) assign_if_number(*v, &radius_lg);
        if (const auto* v = radius->find("pill")) assign_if_number(*v, &radius_pill);
    }
    if (const auto* typography = root.find("typography")) {
        if (const auto* v = typography->find("family_ui")) assign_if_string(*v, &font_family_ui);
        if (const auto* v = typography->find("family_mono")) assign_if_string(*v, &font_family_mono);
        if (const auto* v = typography->find("size_xs")) assign_if_number(*v, &font_size_xs);
        if (const auto* v = typography->find("size_sm")) assign_if_number(*v, &font_size_sm);
        if (const auto* v = typography->find("size_md")) assign_if_number(*v, &font_size_md);
        if (const auto* v = typography->find("size_lg")) assign_if_number(*v, &font_size_lg);
        if (const auto* v = typography->find("size_xl")) assign_if_number(*v, &font_size_xl);
        if (const auto* v = typography->find("weight_regular")) assign_if_number(*v, &font_weight_regular);
        if (const auto* v = typography->find("weight_medium")) assign_if_number(*v, &font_weight_medium);
        if (const auto* v = typography->find("line_height")) assign_if_number(*v, &font_line_height);
    }
    if (const auto* icons = root.find("icons")) {
        if (const auto* v = icons->find("size_sm")) assign_if_number(*v, &icon_size_sm);
        if (const auto* v = icons->find("size_md")) assign_if_number(*v, &icon_size_md);
        if (const auto* v = icons->find("size_lg")) assign_if_number(*v, &icon_size_lg);
    }
    if (const auto* motion = root.find("motion")) {
        if (const auto* v = motion->find("fast_ms")) assign_if_number(*v, &motion_fast_ms);
        if (const auto* v = motion->find("normal_ms")) assign_if_number(*v, &motion_normal_ms);
        if (const auto* v = motion->find("slow_ms")) assign_if_number(*v, &motion_slow_ms);
    }
    return true;
}

std::string Theme::to_json() const {
    // 与 IR / 存档共用 gal::core 的 JSON 构造与序列化路径：字符串由 escape_json 统一转义，
    // 数字走 max_digits10 精度，避免手写拼接在 name / 字体名含引号或反斜杠时产出非法 JSON。
    // 字段名与嵌套层级保持原样，load_json 读回完全兼容。
    namespace core = gal::core;

    core::Json root = core::Json::object();
    root.set("version", core::Json::from_number(version));
    root.set("name", core::Json::string(name));

    core::Json colors = core::Json::object();
    for (const auto& entry : kColorTable) {
        colors.set(entry.name, core::Json::string(color_to_hex(color(entry.color))));
    }
    root.set("colors", std::move(colors));

    core::Json spacing = core::Json::object();
    spacing.set("xs", core::Json::from_number(space_xs));
    spacing.set("sm", core::Json::from_number(space_sm));
    spacing.set("md", core::Json::from_number(space_md));
    spacing.set("lg", core::Json::from_number(space_lg));
    spacing.set("xl", core::Json::from_number(space_xl));
    spacing.set("xxl", core::Json::from_number(space_xxl));
    root.set("spacing", std::move(spacing));

    core::Json radius = core::Json::object();
    radius.set("none", core::Json::from_number(radius_none));
    radius.set("sm", core::Json::from_number(radius_sm));
    radius.set("md", core::Json::from_number(radius_md));
    radius.set("lg", core::Json::from_number(radius_lg));
    radius.set("pill", core::Json::from_number(radius_pill));
    root.set("radius", std::move(radius));

    core::Json typography = core::Json::object();
    typography.set("family_ui", core::Json::string(font_family_ui));
    typography.set("family_mono", core::Json::string(font_family_mono));
    typography.set("size_xs", core::Json::from_number(font_size_xs));
    typography.set("size_sm", core::Json::from_number(font_size_sm));
    typography.set("size_md", core::Json::from_number(font_size_md));
    typography.set("size_lg", core::Json::from_number(font_size_lg));
    typography.set("size_xl", core::Json::from_number(font_size_xl));
    typography.set("weight_regular", core::Json::from_number(font_weight_regular));
    typography.set("weight_medium", core::Json::from_number(font_weight_medium));
    typography.set("line_height", core::Json::from_number(font_line_height));
    root.set("typography", std::move(typography));

    core::Json icons = core::Json::object();
    icons.set("size_sm", core::Json::from_number(icon_size_sm));
    icons.set("size_md", core::Json::from_number(icon_size_md));
    icons.set("size_lg", core::Json::from_number(icon_size_lg));
    root.set("icons", std::move(icons));

    core::Json motion = core::Json::object();
    motion.set("fast_ms", core::Json::from_number(motion_fast_ms));
    motion.set("normal_ms", core::Json::from_number(motion_normal_ms));
    motion.set("slow_ms", core::Json::from_number(motion_slow_ms));
    root.set("motion", std::move(motion));

    return core::json_dump(root) + "\n";
}

} // namespace gal::ui
