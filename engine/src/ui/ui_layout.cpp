// 可编辑 UI 布局：默认值、几何解算、颜色解析、版本化 JSON。
// 纯数据实现，不依赖 ImGui / SDL3，编辑器与运行时共用（见 gal/ui/ui_layout.h）。
#include "gal/ui/ui_layout.h"

#include "gal/core/json.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gal::ui {
namespace {

namespace core = gal::core;

// validate() 用 1280x720 的参考舞台判断「是否完全在画面外」。
// 归一化坐标本身与分辨率无关，这里只是给"像素级别的越界"一个标尺。
constexpr float kValidateStageW = 1280.0f;
constexpr float kValidateStageH = 720.0f;

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float clamp_px(float v) { return std::clamp(v, 0.0f, 400.0f); }

// 手改 JSON 里的 1e300 之类不能直接 static_cast<int>（越界是 UB），先夹到 int 范围。
int to_int(double value) {
    constexpr int kMax = std::numeric_limits<int>::max();
    constexpr int kMin = std::numeric_limits<int>::min();
    if (value > static_cast<double>(kMax)) return kMax;
    if (value < static_cast<double>(kMin)) return kMin;
    return static_cast<int>(value);
}

std::string fmt_px(float value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f", static_cast<double>(value));
    return std::string(buffer);
}

std::string display_name(const UiElement& element) {
    if (element.label.empty()) return element.id;
    return element.label + "（" + element.id + "）";
}

// anchor 解算的唯一实现：cx/cy 是 anchor 指向的点，w/h 是已算好的像素尺寸。
// resolve_rect 与 resolve_window_rect 共用，避免运行时/设计器两套几何渐行渐远。
PixelRect anchored_rect(UiAnchor anchor, float cx, float cy, float w, float h) {
    PixelRect out;
    out.w = w;
    out.h = h;
    switch (anchor) {
        case UiAnchor::TopLeft: out.x = cx; out.y = cy; break;
        case UiAnchor::TopCenter: out.x = cx - w * 0.5f; out.y = cy; break;
        case UiAnchor::TopRight: out.x = cx - w; out.y = cy; break;
        case UiAnchor::Center: out.x = cx - w * 0.5f; out.y = cy - h * 0.5f; break;
        case UiAnchor::BottomLeft: out.x = cx; out.y = cy - h; break;
        case UiAnchor::BottomCenter: out.x = cx - w * 0.5f; out.y = cy - h; break;
        case UiAnchor::BottomRight: out.x = cx - w; out.y = cy - h; break;
    }
    return out;
}

// 窗口尺寸 0 = 未配置（沿用 old rect 语义），负值/非有限值也归 0；
// 正像素量只夹上界：下界放到 1px，允许作者配置 40px 这类小面板，
// 绝不能沿用 rect 的 [0,2] 归一化区间。
float clamp_window_px(float v) {
    if (!std::isfinite(v) || v <= 0.0f) return 0.0f;
    return std::clamp(v, 1.0f, 4096.0f);
}

bool valid_item_kind(UiItemKind kind) {
    switch (kind) {
        case UiItemKind::Button:
        case UiItemKind::Slider:
        case UiItemKind::Toggle:
            return true;
    }
    return false;
}

// ---- 枚举 <-> 字符串（JSON 可读；同时容忍旧数据里写成数字） ----------------

bool anchor_from_name(std::string_view name, UiAnchor* out) {
    if (name == "top_left") { *out = UiAnchor::TopLeft; return true; }
    if (name == "top_center") { *out = UiAnchor::TopCenter; return true; }
    if (name == "top_right") { *out = UiAnchor::TopRight; return true; }
    if (name == "center") { *out = UiAnchor::Center; return true; }
    if (name == "bottom_left") { *out = UiAnchor::BottomLeft; return true; }
    if (name == "bottom_center") { *out = UiAnchor::BottomCenter; return true; }
    if (name == "bottom_right") { *out = UiAnchor::BottomRight; return true; }
    return false;
}

bool anchor_from_index(int index, UiAnchor* out) {
    if (index < 0 || index > static_cast<int>(UiAnchor::BottomRight)) return false;
    *out = static_cast<UiAnchor>(index);
    return true;
}

bool text_align_from_name(std::string_view name, UiTextAlign* out) {
    if (name == "left") { *out = UiTextAlign::Left; return true; }
    if (name == "center") { *out = UiTextAlign::Center; return true; }
    if (name == "right") { *out = UiTextAlign::Right; return true; }
    return false;
}

bool text_align_from_index(int index, UiTextAlign* out) {
    if (index < 0 || index > static_cast<int>(UiTextAlign::Right)) return false;
    *out = static_cast<UiTextAlign>(index);
    return true;
}

bool grow_from_name(std::string_view name, UiGrow* out) {
    if (name == "down") { *out = UiGrow::Down; return true; }
    if (name == "up") { *out = UiGrow::Up; return true; }
    return false;
}

bool grow_from_index(int index, UiGrow* out) {
    if (index < 0 || index > static_cast<int>(UiGrow::Up)) return false;
    *out = static_cast<UiGrow>(index);
    return true;
}

// ---- JSON 读取：类型不对就保留既有默认值，绝不抛异常 ----------------------

void read_number(const core::Json& object, const char* key, float* target) {
    if (target == nullptr) return;
    const core::Json* node = object.find(key);
    if (node != nullptr && node->type == core::Json::Type::Number) {
        // 1e308 之类的值转 float 后是 inf，会让 resolve_rect 产出 inf 坐标，
        // 再传到 ImGui 就是整块 UI 消失。非有限值一律当"没写"。
        const float value = static_cast<float>(node->number);
        if (std::isfinite(value)) *target = value;
    }
}

// token 以「名字字符串」落盘（"bg.panel"）而不是枚举下标：
// 枚举顺序一旦调整，旧工程里存的 1、15 会静默变成别的颜色。
// 同时兼容早期数字写法，避免已保存的工程读不回来。
void read_token(const core::Json& object, const char* key, int* target) {
    if (target == nullptr) return;
    const core::Json* node = object.find(key);
    if (node == nullptr) return;
    if (node->type == core::Json::Type::String) {
        const ThemeColor color = token_from_name(node->text);
        *target = color == ThemeColor::Count ? -1 : static_cast<int>(color);
        return;
    }
    if (node->type == core::Json::Type::Number) {
        const int value = to_int(node->number);
        if (value >= -1 && value < static_cast<int>(kThemeColorCount)) *target = value;
    }
}

void read_int(const core::Json& object, const char* key, int* target) {
    if (target == nullptr) return;
    const core::Json* node = object.find(key);
    if (node != nullptr && node->type == core::Json::Type::Number) {
        if (std::isfinite(node->number)) *target = to_int(node->number);
    }
}

void read_bool(const core::Json& object, const char* key, bool* target) {
    if (target == nullptr) return;
    const core::Json* node = object.find(key);
    if (node != nullptr && node->type == core::Json::Type::Bool) {
        *target = node->boolean;
    }
}

void read_string(const core::Json& object, const char* key, std::string* target) {
    if (target == nullptr) return;
    const core::Json* node = object.find(key);
    if (node != nullptr && node->type == core::Json::Type::String) {
        *target = node->text;
    }
}

// 颜色同时接受 "#RRGGBBAA" / "#RRGGBB" 字符串与 0..2^32-1 数字。
void read_rgba(const core::Json& object, const char* key, std::uint32_t* target) {
    if (target == nullptr) return;
    const core::Json* node = object.find(key);
    if (node == nullptr) return;
    if (node->type == core::Json::Type::String) {
        bool ok = false;
        const std::uint32_t parsed = Theme::parse_color(node->text, &ok);
        if (ok) *target = parsed;
        return;
    }
    if (node->type == core::Json::Type::Number) {
        double value = node->number;
        if (!(value >= 0.0)) value = 0.0;
        const double kMax = 4294967295.0;
        if (value > kMax) value = kMax;
        *target = static_cast<std::uint32_t>(value);
    }
}

void read_rect(const core::Json& node, UiRect* rect) {
    if (rect == nullptr || node.type != core::Json::Type::Object) return;
    read_number(node, "x", &rect->x);
    read_number(node, "y", &rect->y);
    read_number(node, "w", &rect->w);
    read_number(node, "h", &rect->h);
}

void read_style(const core::Json& node, UiStyle* style) {
    if (style == nullptr || node.type != core::Json::Type::Object) return;
    read_token(node, "fill_token", &style->fill_token);
    read_rgba(node, "fill_rgba", &style->fill_rgba);
    read_number(node, "fill_alpha", &style->fill_alpha);
    read_token(node, "border_token", &style->border_token);
    read_rgba(node, "border_rgba", &style->border_rgba);
    read_number(node, "border_width", &style->border_width);
    read_number(node, "border_alpha", &style->border_alpha);
    read_token(node, "text_token", &style->text_token);
    read_rgba(node, "text_rgba", &style->text_rgba);
    read_number(node, "text_alpha", &style->text_alpha);
    read_token(node, "hover_token", &style->hover_token);
    read_rgba(node, "hover_rgba", &style->hover_rgba);
    read_number(node, "radius_px", &style->radius_px);
    read_number(node, "padding_x", &style->padding_x);
    read_number(node, "padding_y", &style->padding_y);
    read_number(node, "opacity", &style->opacity);
    // 视觉套装（扁平/经典）。老工程没有该字段时保持结构体默认 Flat，
    // 与引入该字段前的 Summer Pockets 默认外观等价（零回归）。
    if (const core::Json* variant_node = node.find("variant");
        variant_node != nullptr && variant_node->type == core::Json::Type::String) {
        style->variant = variant_from_name(variant_node->text);
    }
    // 九宫格贴图 + 文字描边/阴影。老工程没有这些字段时 read_* 直接跳过，
    // style 保持结构体默认值（image 空、slice 0、outline/shadow 0），
    // 于是渲染走原有纯色/渐变与既有投影路径，观感与改动前完全一致。
    read_string(node, "image", &style->image);
    read_number(node, "slice_l", &style->slice_l);
    read_number(node, "slice_r", &style->slice_r);
    read_number(node, "slice_t", &style->slice_t);
    read_number(node, "slice_b", &style->slice_b);
    read_number(node, "image_alpha", &style->image_alpha);
    read_number(node, "text_outline_px", &style->text_outline_px);
    read_number(node, "text_shadow_px", &style->text_shadow_px);
    read_rgba(node, "text_shadow_rgba", &style->text_shadow_rgba);
}

// ---- JSON 写出 -------------------------------------------------------------

core::Json number_json(float value) {
    // 归一化坐标不需要 1e-6 以下的精度，但 float→double 会带上 "0.0820000022649765"
    // 这类尾巴。按 1e-6 归整后，最短往返表示就是 "0.082"，工程文件仍然可读可 diff。
    const double clean = std::round(static_cast<double>(value) * 1e6) / 1e6;
    return core::Json::from_number(clean);
}

core::Json token_json(int token) {
    if (token < 0 || token >= static_cast<int>(kThemeColorCount)) {
        return core::Json::from_number(-1);
    }
    return core::Json::string(token_name(static_cast<ThemeColor>(token)));
}

core::Json rgba_json(std::uint32_t rgba) {
    return core::Json::string(Theme::color_to_hex(rgba));
}

core::Json rect_json(const UiRect& rect) {
    core::Json node = core::Json::object();
    node.set("x", number_json(rect.x));
    node.set("y", number_json(rect.y));
    node.set("w", number_json(rect.w));
    node.set("h", number_json(rect.h));
    return node;
}

core::Json style_json(const UiStyle& style) {
    core::Json node = core::Json::object();
    node.set("fill_token", token_json(style.fill_token));
    node.set("fill_rgba", rgba_json(style.fill_rgba));
    node.set("fill_alpha", number_json(style.fill_alpha));
    node.set("border_token", token_json(style.border_token));
    node.set("border_rgba", rgba_json(style.border_rgba));
    node.set("border_width", number_json(style.border_width));
    node.set("border_alpha", number_json(style.border_alpha));
    node.set("text_token", token_json(style.text_token));
    node.set("text_rgba", rgba_json(style.text_rgba));
    node.set("text_alpha", number_json(style.text_alpha));
    node.set("hover_token", token_json(style.hover_token));
    node.set("hover_rgba", rgba_json(style.hover_rgba));
    node.set("radius_px", number_json(style.radius_px));
    node.set("padding_x", number_json(style.padding_x));
    node.set("padding_y", number_json(style.padding_y));
    node.set("opacity", number_json(style.opacity));
    // 视觉套装：Flat 是默认（老工程缺字段即 Flat），只有显式选了经典时才落盘，
    // 让未改动该字段的老工程 JSON 保持改动前的样子（省噪声、可 diff）。
    if (style.variant != UiVariant::Flat) {
        node.set("variant", core::Json::string(variant_name(style.variant)));
    }
    // 九宫格贴图与文字描边/阴影：只写"非默认"的字段，让未启用这些特性的老工程
    // JSON 保持改动前的样子（零噪声、可 diff）。缺字段读回即默认值，往返等价。
    if (!style.image.empty()) node.set("image", core::Json::string(style.image));
    if (style.slice_l > 0.0f) node.set("slice_l", number_json(style.slice_l));
    if (style.slice_r > 0.0f) node.set("slice_r", number_json(style.slice_r));
    if (style.slice_t > 0.0f) node.set("slice_t", number_json(style.slice_t));
    if (style.slice_b > 0.0f) node.set("slice_b", number_json(style.slice_b));
    if (style.image_alpha != 1.0f) node.set("image_alpha", number_json(style.image_alpha));
    if (style.text_outline_px > 0.0f) node.set("text_outline_px", number_json(style.text_outline_px));
    if (style.text_shadow_px > 0.0f) node.set("text_shadow_px", number_json(style.text_shadow_px));
    if (style.text_shadow_rgba != 0x00000000u) {
        node.set("text_shadow_rgba", rgba_json(style.text_shadow_rgba));
    }
    return node;
}

core::Json element_json(const UiElement& element) {
    core::Json node = core::Json::object();
    node.set("id", core::Json::string(element.id));
    node.set("label", core::Json::string(element.label));
    node.set("anchor", core::Json::string(anchor_name(element.anchor)));
    node.set("rect", rect_json(element.rect));
    node.set("style", style_json(element.style));
    node.set("font_size", number_json(element.font_size));
    node.set("line_spacing", number_json(element.line_spacing));
    node.set("item_height", number_json(element.item_height));
    node.set("item_gap", number_json(element.item_gap));
    node.set("text_align", core::Json::string(text_align_name(element.text_align)));
    node.set("grow", core::Json::string(grow_name(element.grow)));
    node.set("locked", core::Json::from_bool(element.locked));
    // visible 默认 true，只有隐藏时才落盘（省噪声）。但绝不能整个字段都不写：
    // 经典套装把 hud.rail 设为 false，漏写会让工程保存重开后右侧竖列"复活"，
    // preset 也只剩一个名字（审查 E6：预设/可见性往返）。
    if (!element.visible) node.set("visible", core::Json::from_bool(false));
    // 只在配置过窗口尺寸时写，避免老工程的对白布局 JSON 平白多出两行噪声。
    if (element.window_w_px > 0.0f) node.set("window_w_px", number_json(element.window_w_px));
    if (element.window_h_px > 0.0f) node.set("window_h_px", number_json(element.window_h_px));
    return node;
}

core::Json screen_item_json(const UiScreenItem& item) {
    core::Json node = core::Json::object();
    node.set("label", core::Json::string(item.label));
    node.set("action", core::Json::string(item.action));
    node.set("hint", core::Json::string(item.hint));
    node.set("enabled", core::Json::from_bool(item.enabled));
    node.set("kind", core::Json::string(item_kind_name(item.kind)));
    node.set("min_value", number_json(item.min_value));
    node.set("max_value", number_json(item.max_value));
    return node;
}

core::Json screen_json(const UiScreen& screen) {
    core::Json node = core::Json::object();
    node.set("id", core::Json::string(screen.id));
    node.set("title", core::Json::string(screen.title));
    node.set("panel_id", core::Json::string(screen.panel_id));
    node.set("columns", core::Json::from_number(screen.columns));
    core::Json items = core::Json::array();
    for (const auto& item : screen.items) items.push(screen_item_json(item));
    node.set("items", std::move(items));
    return node;
}

// 单元素读回：以 default_element(id) 为底，JSON 里出现什么就覆盖什么。
bool element_from_json(const core::Json& node, std::size_t index, UiElement* out,
                       std::string* error) {
    const std::string where = "ui: elements[" + std::to_string(index) + "]";
    if (node.type != core::Json::Type::Object) {
        if (error != nullptr) *error = where + " 必须是对象";
        return false;
    }

    std::string id;
    if (const core::Json* id_node = node.find("id");
        id_node != nullptr && id_node->type == core::Json::Type::String) {
        id = id_node->text;
    }
    if (id.empty()) {
        if (error != nullptr) *error = where + " 缺少字符串 id";
        return false;
    }

    UiElement element = UiLayout::default_element(id);
    element.id = id;

    read_string(node, "label", &element.label);
    if (const core::Json* rect_node = node.find("rect")) read_rect(*rect_node, &element.rect);

    if (const core::Json* anchor_node = node.find("anchor")) {
        if (anchor_node->type == core::Json::Type::String) {
            UiAnchor parsed;
            if (anchor_from_name(anchor_node->text, &parsed)) element.anchor = parsed;
        } else if (anchor_node->type == core::Json::Type::Number) {
            UiAnchor parsed;
            if (anchor_from_index(to_int(anchor_node->number), &parsed)) {
                element.anchor = parsed;
            }
        }
    }

    if (const core::Json* style_node = node.find("style")) read_style(*style_node, &element.style);

    read_number(node, "font_size", &element.font_size);
    read_number(node, "line_spacing", &element.line_spacing);
    read_number(node, "item_height", &element.item_height);
    read_number(node, "item_gap", &element.item_gap);

    if (const core::Json* align_node = node.find("text_align")) {
        if (align_node->type == core::Json::Type::String) {
            UiTextAlign parsed;
            if (text_align_from_name(align_node->text, &parsed)) element.text_align = parsed;
        } else if (align_node->type == core::Json::Type::Number) {
            UiTextAlign parsed;
            if (text_align_from_index(to_int(align_node->number), &parsed)) {
                element.text_align = parsed;
            }
        }
    }

    if (const core::Json* grow_node = node.find("grow")) {
        if (grow_node->type == core::Json::Type::String) {
            UiGrow parsed;
            if (grow_from_name(grow_node->text, &parsed)) element.grow = parsed;
        } else if (grow_node->type == core::Json::Type::Number) {
            UiGrow parsed;
            if (grow_from_index(to_int(grow_node->number), &parsed)) {
                element.grow = parsed;
            }
        }
    }

    read_bool(node, "locked", &element.locked);
    // 老工程没有 visible 字段 -> 保持默认 true；显式 false 才隐藏。
    read_bool(node, "visible", &element.visible);
    read_number(node, "window_w_px", &element.window_w_px);
    read_number(node, "window_h_px", &element.window_h_px);

    *out = std::move(element);
    return true;
}

UiScreenItem make_item(const char* label, const char* action, const char* hint = "",
                       UiItemKind kind = UiItemKind::Button, float min_value = 0.0f,
                       float max_value = 1.0f) {
    UiScreenItem item;
    item.label = label;
    item.action = action;
    item.hint = hint;
    item.kind = kind;
    item.min_value = min_value;
    item.max_value = max_value;
    return item;
}

// 五个屏幕的内置默认表。函数内 static：首次调用时才构造，
// 不依赖任何跨 TU 的全局初始化顺序。
const std::vector<UiScreen>& default_screens() {
    static const std::vector<UiScreen> screens = [] {
        std::vector<UiScreen> all;
        all.reserve(5);

        UiScreen title;
        title.id = screen_ids::kTitle;
        title.title = "标题菜单";
        title.panel_id = ui_ids::kTitleMenu;
        title.items = {make_item("开始新游戏", "new_game"), make_item("继续游戏", "continue"),
                       make_item("画廊", "gallery"),
                       make_item("选项设置", "settings"), make_item("退出游戏", "quit")};
        all.push_back(std::move(title));

        UiScreen pause;
        pause.id = screen_ids::kPause;
        pause.title = "菜单";
        pause.panel_id = ui_ids::kPauseMenu;
        pause.items = {make_item("返回游戏", "resume", "Esc"), make_item("存档", "save", "Tab"),
                       make_item("读档", "load"), make_item("选项设置", "settings", "F1"),
                       make_item("画廊", "gallery"),
                       make_item("返回标题", "back_to_title"), make_item("退出游戏", "quit")};
        all.push_back(std::move(pause));

        UiScreen save;
        save.id = screen_ids::kSave;
        save.title = "存档 / 读档";
        save.panel_id = ui_ids::kSaveWindow;
        // 5 列 × 2 行 = 每页 10 个槽位（对照参考存档页）；经典套装在 preset_layout 里改回 4。
        save.columns = 5;
        save.items = {make_item("保存", "save"),
                      make_item("读取", "load"),
                      make_item("删除", "delete"),
                      make_item("关闭", "close"),
                      make_item("按槽号", "sort_by_slot"),
                      make_item("按时间", "sort_by_recent"),
                      make_item("读取自动档", "auto_load", "auto")};
        all.push_back(std::move(save));

        UiScreen settings;
        settings.id = screen_ids::kSettings;
        settings.title = "选项设置";
        settings.panel_id = ui_ids::kSettingsWindow;
        settings.items = {
            make_item("BGM 音量", "bgm_volume", "", UiItemKind::Slider, 0.0f, 1.0f),
            make_item("音效音量", "sfx_volume", "", UiItemKind::Slider, 0.0f, 1.0f),
            make_item("语音音量", "voice_volume", "", UiItemKind::Slider, 0.0f, 1.0f),
            make_item("文字速度（字/秒）", "text_speed", "", UiItemKind::Slider, 10.0f, 120.0f),
            make_item("自动播放间隔（秒）", "auto_delay", "", UiItemKind::Slider, 0.3f, 5.0f),
            make_item("跳过未读（关闭时只跳已读）", "skip_unread", "", UiItemKind::Toggle),
            make_item("全屏", "fullscreen", "", UiItemKind::Toggle),
            make_item("分辨率", "resolution"),
            make_item("界面语言", "ui_language"),
            make_item("恢复默认", "reset_settings"),
            make_item("关闭", "close")};
        all.push_back(std::move(settings));

        UiScreen backlog;
        backlog.id = screen_ids::kBacklog;
        backlog.title = "回看";
        backlog.panel_id = ui_ids::kBacklogWindow;
        backlog.items = {make_item("关闭", "close")};
        all.push_back(std::move(backlog));

        return all;
    }();
    return screens;
}

const UiScreen* find_default_screen(std::string_view id) {
    for (const auto& screen : default_screens()) {
        if (std::string_view(screen.id) == id) return &screen;
    }
    return nullptr;
}

// ---- 功能栏按钮：内置默认 / 极简模式 / 默认文案 -----------------------------
// 顺序与改造前 hud_button_label 的固定 12 项严格一致（Q.SAVE..HIDE），
// 保证老工程载入后外观与文案逐项等价。
HudQuickbarButton make_hud_button(HudButtonAction action, const char* label,
                                  bool visible = true) {
    HudQuickbarButton button;
    button.action = action;
    button.label = label;
    button.visible = visible;
    return button;
}

} // namespace

const std::vector<HudQuickbarButton>& UiLayout::default_hud_buttons() {
    static const std::vector<HudQuickbarButton> buttons = {
        make_hud_button(HudButtonAction::QuickSave, "快速存档"),
        make_hud_button(HudButtonAction::QuickLoad, "快速读档"),
        make_hud_button(HudButtonAction::Save,      "存档"),
        make_hud_button(HudButtonAction::Load,      "读档"),
        make_hud_button(HudButtonAction::Back,      "返回"),
        make_hud_button(HudButtonAction::Auto,      "自动"),
        make_hud_button(HudButtonAction::Skip,      "跳过"),
        make_hud_button(HudButtonAction::Title,     "标题"),
        make_hud_button(HudButtonAction::Quit,      "退出"),
        make_hud_button(HudButtonAction::Settings,  "设置"),
        make_hud_button(HudButtonAction::Record,    "记录"),
        make_hud_button(HudButtonAction::Hide,      "隐藏"),
    };
    return buttons;
}

void UiLayout::reset_hud_buttons() {
    hud_buttons = default_hud_buttons();
}

void UiLayout::apply_hud_minimal() {
    // 只留最高频的 5 个入口；其余按需在编辑器里手动加回。
    hud_buttons = {
        make_hud_button(HudButtonAction::Save,     "存档"),
        make_hud_button(HudButtonAction::Load,     "读档"),
        make_hud_button(HudButtonAction::Record,   "记录"),
        make_hud_button(HudButtonAction::Auto,     "自动"),
        make_hud_button(HudButtonAction::Settings, "设置"),
    };
}

const char* default_hud_button_label(HudButtonAction action) {
    for (const HudQuickbarButton& button : UiLayout::default_hud_buttons()) {
        if (button.action == action) return button.label.c_str();
    }
    return "";
}

int hud_button_count() {
    return static_cast<int>(UiLayout::default_hud_buttons().size());
}

const char* hud_button_label(int index) {
    const std::vector<HudQuickbarButton>& buttons = UiLayout::default_hud_buttons();
    if (index < 0 || index >= static_cast<int>(buttons.size())) return "";
    return buttons[static_cast<std::size_t>(index)].label.c_str();
}

int hud_button_count(const UiLayout& layout) {
    if (layout.hud_buttons.empty()) return hud_button_count();
    int count = 0;
    for (const HudQuickbarButton& button : layout.hud_buttons) {
        if (button.visible) ++count;
    }
    return count;
}

HudButtonAction hud_button_action(const UiLayout& layout, int index) {
    if (index < 0) return HudButtonAction::None;
    if (layout.hud_buttons.empty()) {
        const std::vector<HudQuickbarButton>& buttons = UiLayout::default_hud_buttons();
        if (index >= static_cast<int>(buttons.size())) return HudButtonAction::None;
        return buttons[static_cast<std::size_t>(index)].action;
    }
    int seen = 0;
    for (const HudQuickbarButton& button : layout.hud_buttons) {
        if (!button.visible) continue;
        if (seen == index) return button.action;
        ++seen;
    }
    return HudButtonAction::None;
}

const char* hud_button_label(const UiLayout& layout, int index) {
    if (index < 0) return "";
    if (layout.hud_buttons.empty()) return hud_button_label(index);
    int seen = 0;
    for (const HudQuickbarButton& button : layout.hud_buttons) {
        if (!button.visible) continue;
        if (seen == index) {
            // 空文案回退到动作默认文案，作者只调顺序时不必重填文案。
            return button.label.empty() ? default_hud_button_label(button.action)
                                        : button.label.c_str();
        }
        ++seen;
    }
    return "";
}

namespace {
bool screen_item_from_json(const core::Json& node, std::size_t index, UiScreenItem* out,
                           std::string* error) {
    const std::string where = "ui: screens.items[" + std::to_string(index) + "]";
    if (node.type != core::Json::Type::Object) {
        if (error != nullptr && error->empty()) *error = where + " 必须是对象";
        return false;
    }

    UiScreenItem item;
    read_string(node, "label", &item.label);
    read_string(node, "action", &item.action);
    read_string(node, "hint", &item.hint);
    read_bool(node, "enabled", &item.enabled);
    read_number(node, "min_value", &item.min_value);
    read_number(node, "max_value", &item.max_value);

    if (const core::Json* kind_node = node.find("kind")) {
        if (kind_node->type == core::Json::Type::String) {
            UiItemKind parsed;
            if (item_kind_from_name(kind_node->text, &parsed)) item.kind = parsed;
        } else if (kind_node->type == core::Json::Type::Number &&
                   std::isfinite(kind_node->number)) {
            const int value = to_int(kind_node->number);
            if (value >= 0 && value <= static_cast<int>(UiItemKind::Toggle)) {
                item.kind = static_cast<UiItemKind>(value);
            }
        }
    }

    *out = std::move(item);
    return true;
}

bool screen_from_json(const core::Json& node, std::size_t index, UiScreen* out,
                      std::string* error) {
    const std::string where = "ui: screens[" + std::to_string(index) + "]";
    if (node.type != core::Json::Type::Object) {
        if (error != nullptr && error->empty()) *error = where + " 必须是对象";
        return false;
    }

    std::string id;
    if (const core::Json* id_node = node.find("id");
        id_node != nullptr && id_node->type == core::Json::Type::String) {
        id = id_node->text;
    }
    if (id.empty()) {
        if (error != nullptr && error->empty()) *error = where + " 缺少字符串 id";
        return false;
    }

    UiScreen screen;
    screen.id = std::move(id);
    read_string(node, "title", &screen.title);
    read_string(node, "panel_id", &screen.panel_id);
    read_int(node, "columns", &screen.columns);

    if (const core::Json* items_node = node.find("items")) {
        if (items_node->type != core::Json::Type::Array) {
            if (error != nullptr && error->empty()) *error = where + " 的 items 必须是数组";
            return false;
        }
        std::size_t skipped = 0;
        std::string item_error;
        for (std::size_t i = 0; i < items_node->items.size(); ++i) {
            UiScreenItem item;
            if (!screen_item_from_json(items_node->items[i], i, &item, &item_error)) {
                ++skipped;
                if (error != nullptr && error->empty()) *error = item_error;
                continue;
            }
            screen.items.push_back(std::move(item));
        }
        if (skipped > 0 && error != nullptr && error->find("跳过") == std::string::npos) {
            *error = where + "：跳过 " + std::to_string(skipped) + " 个损坏项目";
        }
    }

    *out = std::move(screen);
    return true;
}

UiElement make_element(const char* id, const char* label, UiAnchor anchor, const UiRect& rect) {
    UiElement element;
    element.id = id;
    element.label = label;
    element.anchor = anchor;
    element.rect = rect;
    return element;
}

// 五个窗口面板共用一份样式：BgPanel 底 + BorderStrong 边 + TextPrimary 字 +
// BgHover 悬停，圆角 18、边框 1px；尺寸走 window_*_px，rect.w/h 留 0。
UiElement make_window(const char* id, const char* label, float x, float y, float width_px,
                      float height_px, float fill_alpha, float pad_x, float pad_y) {
    UiElement element = make_element(id, label, UiAnchor::Center, UiRect{x, y, 0.0f, 0.0f});
    element.window_w_px = width_px;
    element.window_h_px = height_px;
    element.style.fill_token = static_cast<int>(ThemeColor::BgPanel);
    element.style.fill_alpha = fill_alpha;
    element.style.border_token = static_cast<int>(ThemeColor::BorderStrong);
    element.style.border_alpha = 190.0f / 255.0f;
    element.style.border_width = 1.0f;
    element.style.text_token = static_cast<int>(ThemeColor::TextPrimary);
    element.style.hover_token = static_cast<int>(ThemeColor::BgHover);
    element.style.radius_px = 18.0f;
    element.style.padding_x = pad_x;
    element.style.padding_y = pad_y;
    element.font_size = 0.0f;
    return element;
}

} // namespace

// ---------------------------------------------------------------------------
// 枚举名
// ---------------------------------------------------------------------------

const char* anchor_name(UiAnchor anchor) {
    switch (anchor) {
        case UiAnchor::TopLeft: return "top_left";
        case UiAnchor::TopCenter: return "top_center";
        case UiAnchor::TopRight: return "top_right";
        case UiAnchor::Center: return "center";
        case UiAnchor::BottomLeft: return "bottom_left";
        case UiAnchor::BottomCenter: return "bottom_center";
        case UiAnchor::BottomRight: return "bottom_right";
    }
    return "top_left";
}

const char* text_align_name(UiTextAlign align) {
    switch (align) {
        case UiTextAlign::Left: return "left";
        case UiTextAlign::Center: return "center";
        case UiTextAlign::Right: return "right";
    }
    return "left";
}

const char* grow_name(UiGrow grow) {
    switch (grow) {
        case UiGrow::Down: return "down";
        case UiGrow::Up: return "up";
    }
    return "down";
}

const char* variant_name(UiVariant variant) {
    switch (variant) {
        case UiVariant::Default: return "default";
        case UiVariant::Flat: return "flat";
    }
    return "flat";
}

UiVariant variant_from_name(std::string_view name) {
    // 未知字符串归 Flat：与"老工程缺该字段"同义，保持历史默认外观。
    if (name == "default") return UiVariant::Default;
    return UiVariant::Flat;
}

const char* item_kind_name(UiItemKind kind) {
    switch (kind) {
        case UiItemKind::Button: return "button";
        case UiItemKind::Slider: return "slider";
        case UiItemKind::Toggle: return "toggle";
    }
    return "button";
}

bool item_kind_from_name(std::string_view name, UiItemKind* out) {
    if (out == nullptr) return false;
    if (name == "button") { *out = UiItemKind::Button; return true; }
    if (name == "slider") { *out = UiItemKind::Slider; return true; }
    if (name == "toggle") { *out = UiItemKind::Toggle; return true; }
    return false;
}

const char* hud_button_action_name(HudButtonAction action) {
    switch (action) {
        case HudButtonAction::None: return "";
        case HudButtonAction::QuickSave: return "quick_save";
        case HudButtonAction::QuickLoad: return "quick_load";
        case HudButtonAction::Save: return "save";
        case HudButtonAction::Load: return "load";
        case HudButtonAction::Back: return "back";
        case HudButtonAction::Auto: return "auto";
        case HudButtonAction::Skip: return "skip";
        case HudButtonAction::Title: return "title";
        case HudButtonAction::Quit: return "quit";
        case HudButtonAction::Settings: return "settings";
        case HudButtonAction::Record: return "record";
        case HudButtonAction::Hide: return "hide";
    }
    return "";
}

HudButtonAction hud_button_action_from_name(std::string_view name) {
    if (name == "quick_save") return HudButtonAction::QuickSave;
    if (name == "quick_load") return HudButtonAction::QuickLoad;
    if (name == "save") return HudButtonAction::Save;
    if (name == "load") return HudButtonAction::Load;
    if (name == "back") return HudButtonAction::Back;
    if (name == "auto") return HudButtonAction::Auto;
    if (name == "skip") return HudButtonAction::Skip;
    if (name == "title") return HudButtonAction::Title;
    if (name == "quit") return HudButtonAction::Quit;
    if (name == "settings") return HudButtonAction::Settings;
    if (name == "record") return HudButtonAction::Record;
    if (name == "hide") return HudButtonAction::Hide;
    return HudButtonAction::None;
}

const char* ui_action_name(UiAction action) {
    switch (action) {
        case UiAction::None: return "";
        case UiAction::NewGame: return "new_game";
        case UiAction::Continue: return "continue";
        case UiAction::Settings: return "settings";
        case UiAction::Quit: return "quit";
        case UiAction::Resume: return "resume";
        case UiAction::Save: return "save";
        case UiAction::Load: return "load";
        case UiAction::AutoLoad: return "auto_load";
        case UiAction::Delete: return "delete";
        case UiAction::BackToTitle: return "back_to_title";
        case UiAction::Close: return "close";
        case UiAction::SortBySlot: return "sort_by_slot";
        case UiAction::SortByRecent: return "sort_by_recent";
        case UiAction::BgmVolume: return "bgm_volume";
        case UiAction::SfxVolume: return "sfx_volume";
        case UiAction::VoiceVolume: return "voice_volume";
        case UiAction::TextSpeed: return "text_speed";
        case UiAction::AutoDelay: return "auto_delay";
        case UiAction::SkipUnread: return "skip_unread";
        case UiAction::Fullscreen: return "fullscreen";
        case UiAction::Resolution: return "resolution";
        case UiAction::UiLanguage: return "ui_language";
        case UiAction::Gallery: return "gallery";
        case UiAction::ResetSettings: return "reset_settings";
        case UiAction::Backlog: return "backlog";
        case UiAction::ToggleAuto: return "toggle_auto";
        case UiAction::ToggleSkip: return "toggle_skip";
        case UiAction::Hide: return "hide";
    }
    return "";
}

UiAction ui_action_from_name(std::string_view name) {
    // "auto_load" 是独立的自动档读取动作（默认屏幕里 hint="auto" 仅作展示）。
    if (name == "auto_load") return UiAction::AutoLoad;
    if (name == "new_game") return UiAction::NewGame;
    if (name == "continue") return UiAction::Continue;
    if (name == "settings") return UiAction::Settings;
    if (name == "quit") return UiAction::Quit;
    if (name == "resume") return UiAction::Resume;
    if (name == "save") return UiAction::Save;
    if (name == "load") return UiAction::Load;
    if (name == "delete") return UiAction::Delete;
    if (name == "back_to_title") return UiAction::BackToTitle;
    if (name == "close") return UiAction::Close;
    if (name == "sort_by_slot") return UiAction::SortBySlot;
    if (name == "sort_by_recent") return UiAction::SortByRecent;
    if (name == "bgm_volume") return UiAction::BgmVolume;
    if (name == "sfx_volume") return UiAction::SfxVolume;
    if (name == "voice_volume") return UiAction::VoiceVolume;
    if (name == "text_speed") return UiAction::TextSpeed;
    if (name == "auto_delay") return UiAction::AutoDelay;
    if (name == "skip_unread") return UiAction::SkipUnread;
    if (name == "fullscreen") return UiAction::Fullscreen;
    if (name == "resolution") return UiAction::Resolution;
    if (name == "ui_language") return UiAction::UiLanguage;
    if (name == "gallery") return UiAction::Gallery;
    if (name == "reset_settings") return UiAction::ResetSettings;
    if (name == "backlog") return UiAction::Backlog;
    if (name == "toggle_auto") return UiAction::ToggleAuto;
    if (name == "toggle_skip") return UiAction::ToggleSkip;
    if (name == "hide") return UiAction::Hide;
    return UiAction::None;
}

bool is_window_element(std::string_view id) {
    return id == ui_ids::kTitleMenu || id == ui_ids::kPauseMenu || id == ui_ids::kSaveWindow ||
           id == ui_ids::kSettingsWindow || id == ui_ids::kBacklogWindow;
}

// ---------------------------------------------------------------------------
// 查找与默认值
// ---------------------------------------------------------------------------

const UiElement* UiLayout::find(std::string_view id) const {
    for (const auto& element : elements) {
        if (std::string_view(element.id) == id) return &element;
    }
    return nullptr;
}

UiElement* UiLayout::find(std::string_view id) {
    for (auto& element : elements) {
        if (std::string_view(element.id) == id) return &element;
    }
    return nullptr;
}

const UiElement& UiLayout::element_or_default(std::string_view id) const {
    if (const UiElement* found = find(id)) return *found;
    return default_element(id);
}

const UiScreen* UiLayout::find_screen(std::string_view id) const {
    for (const auto& screen : screens) {
        if (std::string_view(screen.id) == id) return &screen;
    }
    return nullptr;
}

UiScreen* UiLayout::find_screen(std::string_view id) {
    for (auto& screen : screens) {
        if (std::string_view(screen.id) == id) return &screen;
    }
    return nullptr;
}

const UiScreen& UiLayout::screen_or_default(std::string_view id) const {
    if (const UiScreen* found = find_screen(id)) return *found;
    return default_screen(id);
}

const UiScreen& UiLayout::default_screen(std::string_view id) {
    if (const UiScreen* found = find_default_screen(id)) return *found;
    static const UiScreen empty;
    return empty;
}

void UiLayout::reset_screen(std::string_view id) {
    const UiScreen* def = find_default_screen(id);
    // 未知 id 没有可恢复的默认值，保持原样（与 reset_element 一致）。
    if (def == nullptr) return;
    for (auto& screen : screens) {
        if (std::string_view(screen.id) == id) {
            screen = *def;
            return;
        }
    }
}

void UiLayout::ensure_defaults() {
    const UiLayout defaults = default_layout();

    std::vector<UiElement> merged;
    merged.reserve(elements.size() + defaults.elements.size());
    std::vector<bool> used(elements.size(), false);

    // 默认元素按默认顺序排在前面：已有同 id 元素原位复制其字段，缺失则补默认。
    for (const auto& def : defaults.elements) {
        std::size_t match = elements.size();
        for (std::size_t i = 0; i < elements.size(); ++i) {
            if (!used[i] && elements[i].id == def.id) {
                match = i;
                break;
            }
        }
        if (match < elements.size()) {
            used[match] = true;
            merged.push_back(elements[match]);
        } else {
            merged.push_back(def);
        }
    }

    // 非默认元素（后续窗口的自定义 id）原序追加到末尾，保证顺序稳定。
    for (std::size_t i = 0; i < elements.size(); ++i) {
        if (!used[i]) merged.push_back(elements[i]);
    }

    elements = std::move(merged);

    // 屏幕同理：默认顺序在前，已有屏幕字段不动，自定义屏幕原序追加到末尾。
    std::vector<UiScreen> merged_screens;
    merged_screens.reserve(screens.size() + default_screens().size());
    std::vector<bool> screen_used(screens.size(), false);
    for (const auto& def : default_screens()) {
        std::size_t match = screens.size();
        for (std::size_t i = 0; i < screens.size(); ++i) {
            if (!screen_used[i] && screens[i].id == def.id) {
                match = i;
                break;
            }
        }
        if (match < screens.size()) {
            screen_used[match] = true;
            merged_screens.push_back(screens[match]);
        } else {
            merged_screens.push_back(def);
        }
    }
    for (std::size_t i = 0; i < screens.size(); ++i) {
        if (!screen_used[i]) merged_screens.push_back(screens[i]);
    }
    screens = std::move(merged_screens);

    // 功能栏按钮：未配置（空）时补默认，老工程 / 作者清空后都能恢复到可用的按钮集合。
    if (hud_buttons.empty()) hud_buttons = default_hud_buttons();
}

void UiLayout::reset_element(std::string_view id) {
    const UiElement& def = default_element(id);
    // 未知 id 没有可恢复的默认值（def.id 为空），保持原样，避免把元素清成空壳。
    if (def.id.empty()) return;
    for (auto& element : elements) {
        if (std::string_view(element.id) == id) {
            element = def;
            return;
        }
    }
}

void UiLayout::reset_to_default() {
    *this = default_layout();
}

// ---------------------------------------------------------------------------
// 数值收敛
// ---------------------------------------------------------------------------

void UiLayout::clamp() {
    // std::clamp(NaN, lo, hi) 会原样返回 NaN（比较全 false），
    // 而后面 x+w>2 对 NaN 也是 false，NaN 会一路穿到绘制层。
    // 因此先做一次"非有限值归零"。
    const auto sane = [](float v, float fallback = 0.0f) {
        return std::isfinite(v) ? v : fallback;
    };
    for (auto& element : elements) {
        UiRect& rect = element.rect;
        rect.x = sane(rect.x);
        rect.y = sane(rect.y);
        rect.w = sane(rect.w);
        rect.h = sane(rect.h);
        rect.x = std::clamp(rect.x, -2.0f, 2.0f);
        rect.y = std::clamp(rect.y, -2.0f, 2.0f);
        rect.w = std::clamp(rect.w, 0.0f, 2.0f);
        rect.h = std::clamp(rect.h, 0.0f, 2.0f);
        // 先夹单值，再保证右/下边界不超出舞台归一化范围。
        if (rect.x + rect.w > 2.0f) rect.w = std::clamp(2.0f - rect.x, 0.0f, 2.0f);
        if (rect.y + rect.h > 2.0f) rect.h = std::clamp(2.0f - rect.y, 0.0f, 2.0f);

        // 窗口尺寸是 720p 像素量，与上面的归一化 [0,2] 不是一套区间：
        // 0 必须原样保留（表示"非窗口 / 用 rect 语义"），正值单独夹到 [1,4096]。
        element.window_w_px = clamp_window_px(element.window_w_px);
        element.window_h_px = clamp_window_px(element.window_h_px);

        UiStyle& style = element.style;
        style.fill_alpha = sane(style.fill_alpha);
        style.border_alpha = sane(style.border_alpha);
        style.text_alpha = sane(style.text_alpha);
        style.opacity = sane(style.opacity);
        style.border_width = sane(style.border_width);
        style.radius_px = sane(style.radius_px);
        style.padding_x = sane(style.padding_x);
        style.padding_y = sane(style.padding_y);
        element.font_size = sane(element.font_size);
        element.line_spacing = sane(element.line_spacing, 1.45f);
        element.item_height = sane(element.item_height);
        element.item_gap = sane(element.item_gap);
        style.fill_alpha = clamp01(style.fill_alpha);
        style.border_alpha = clamp01(style.border_alpha);
        style.text_alpha = clamp01(style.text_alpha);
        style.opacity = clamp01(style.opacity);

        style.border_width = clamp_px(style.border_width);
        style.radius_px = clamp_px(style.radius_px);
        style.padding_x = clamp_px(style.padding_x);
        style.padding_y = clamp_px(style.padding_y);

        // 九宫格边距：非有限值归 0，再夹到 [0,400]（与其它 720p 像素量同区间）。
        // 负值视为"未配置"归 0；过大由 nine_slice_rects 再按底板/贴图一半收敛。
        style.slice_l = clamp_px(sane(style.slice_l));
        style.slice_r = clamp_px(sane(style.slice_r));
        style.slice_t = clamp_px(sane(style.slice_t));
        style.slice_b = clamp_px(sane(style.slice_b));
        style.image_alpha = clamp01(sane(style.image_alpha, 1.0f));
        // 文字描边/阴影：默认 0 = 关闭，负值同样视为关闭。
        style.text_outline_px = clamp_px(sane(style.text_outline_px));
        style.text_shadow_px = clamp_px(sane(style.text_shadow_px));

        element.font_size = std::clamp(element.font_size, 0.0f, 200.0f);
        element.line_spacing = std::clamp(element.line_spacing, 0.8f, 3.0f);
        element.item_height = clamp_px(element.item_height);
        element.item_gap = clamp_px(element.item_gap);

        // token 越界会被 Theme::color 判成 0（=全透明），表现为"对话框消失"。
        // 这里把越界值当作"未指定 token"，让它回落到显式色或默认外观。
        const auto sane_token = [](int token) {
            return (token < -1 || token >= static_cast<int>(kThemeColorCount)) ? -1 : token;
        };
        style.fill_token = sane_token(style.fill_token);
        style.border_token = sane_token(style.border_token);
        style.text_token = sane_token(style.text_token);
        style.hover_token = sane_token(style.hover_token);
        // 视觉套装只有两档：任何越界值（理论上读不到）收敛为 Flat，渲染层不会踩空。
        if (style.variant != UiVariant::Default) style.variant = UiVariant::Flat;
    }

    for (auto& screen : screens) {
        bool bad_range = false;
        for (auto& item : screen.items) {
            item.min_value = sane(item.min_value, 0.0f);
            item.max_value = sane(item.max_value, 1.0f);
            // 用 > 而非 >=：NaN 与 max<=min 都判为坏区间（NaN 的比较全 false）。
            if (!(item.max_value > item.min_value)) bad_range = true;
        }
        if (bad_range) {
            // 只修复坏区间的那一项：整屏替换会把作者在同一屏的其它合法自定义
            // （新条目、改过的文案）一并吞掉。按 action/label 找回内置区间，
            // 自定义屏幕没有默认值时退回 0..1。
            const UiScreen* def = find_default_screen(screen.id);
            for (auto& item : screen.items) {
                if (item.max_value > item.min_value) continue;
                const UiScreenItem* src = nullptr;
                if (def != nullptr) {
                    for (const UiScreenItem& candidate : def->items) {
                        if (candidate.action == item.action ||
                            (!item.label.empty() && candidate.label == item.label)) {
                            src = &candidate;
                            break;
                        }
                    }
                }
                item.min_value = src != nullptr ? src->min_value : 0.0f;
                item.max_value = src != nullptr ? src->max_value : 1.0f;
            }
        }
        // 0 = 由各屏幕自行决定列数，保留；非 0 才夹到合法区间。
        if (screen.columns != 0) screen.columns = std::clamp(screen.columns, 1, 8);
        for (auto& item : screen.items) {
            if (!valid_item_kind(item.kind)) item.kind = UiItemKind::Button;
            // action 原样保留：作者自定义的 / 未来版本新增的动作名，运行时不认识
            // 也不该被抹掉（否则升级引擎会静默丢失作者的条目配置）；
            // 未知动作由 validate() 提示，clamp 只负责数值收敛。
        }
    }
}

std::vector<std::string> UiLayout::validate() const {
    std::vector<std::string> issues;

    // id 重复：查找只会命中第一个，编辑器里改另一个会"没反应"。
    for (std::size_t i = 0; i < elements.size(); ++i) {
        const std::string& id = elements[i].id;
        if (id.empty()) continue;
        int count = 0;
        for (const auto& element : elements) {
            if (element.id == id) ++count;
        }
        if (count < 2) continue;
        bool reported = false;
        for (std::size_t j = 0; j < i; ++j) {
            if (elements[j].id == id) {
                reported = true;
                break;
            }
        }
        if (!reported) {
            issues.push_back("元素 id 重复：" + id + " 出现 " + std::to_string(count) +
                             " 次，查找只会命中第一个");
        }
    }

    for (const auto& element : elements) {
        const std::string element_name = display_name(element);
        const bool window = is_window_element(element.id);
        if (!window && (element.rect.w < 0.0f || element.rect.h < 0.0f)) {
            issues.push_back("元素「" + element_name + "」宽或高为负（w=" + fmt_px(element.rect.w) +
                             ", h=" + fmt_px(element.rect.h) + "），运行时会按 0 处理");
        }

        // 窗口元素的尺寸来自 window_*_px；拿归一化 rect（w/h=0）套
        // 1280x720 的越界规则会把 760x716 这类正常窗口误报成"看不见"。
        const PixelRect pixels = window
                                     ? resolve_window_rect(element, kValidateStageW, kValidateStageH)
                                     : resolve_rect(element, kValidateStageW, kValidateStageH);
        if (pixels.right() <= 0.0f || pixels.bottom() <= 0.0f || pixels.x >= kValidateStageW ||
            pixels.y >= kValidateStageH) {
            issues.push_back("元素「" + element_name + "」完全在舞台外（x=" + fmt_px(pixels.x) +
                             ", y=" + fmt_px(pixels.y) + ", w=" + fmt_px(pixels.w) +
                             ", h=" + fmt_px(pixels.h) + "），玩家看不到");
        }

        // 小窗口是合法的（clamp 只夹到 1px），但很可能挤掉内容：给软提示，不改数据。
        if (window && ((element.window_w_px > 0.0f && element.window_w_px < 64.0f) ||
                       (element.window_h_px > 0.0f && element.window_h_px < 64.0f))) {
            issues.push_back("元素「" + element_name + "」窗口尺寸偏小（w=" +
                             fmt_px(element.window_w_px) + "px, h=" +
                             fmt_px(element.window_h_px) + "px，720p 基准），内容可能被挤压");
        }

        if (element.id == ui_ids::kDialogueBox && element.style.opacity <= 0.0f) {
            issues.push_back(
                "对话框透明不可见：dialogue.box 的 opacity 为 0，玩家将看不到对白底板");
        }

        // 九宫格软提示（非阻断）：填了贴图但四边切片全 0，等于把整张图硬拉伸铺满。
        // 多数九宫格素材（圆角边框之类）这样会被拉变形，提示作者补切片边距。
        // 纯数据层拿不到贴图真实尺寸，故只按"切片全 0"提示，不做宽高比判断。
        const UiStyle& st = element.style;
        if (!st.image.empty() && st.slice_l <= 0.0f && st.slice_r <= 0.0f &&
            st.slice_t <= 0.0f && st.slice_b <= 0.0f) {
            issues.push_back("元素「" + element_name + "」设置了底板贴图（" + st.image +
                             "）但九宫格四边切片全为 0，贴图会被整体拉伸铺满；"
                             "若素材含圆角/边框，请设置四边切片边距");
        }
    }

    // 选项组向上生长时，底边一旦低过对话框上沿，选项会被底板挡住。
    const UiElement* list = find(ui_ids::kChoiceList);
    const UiElement* box = find(ui_ids::kDialogueBox);
    if (list != nullptr && box != nullptr) {
        const PixelRect list_pixels = resolve_rect(*list, kValidateStageW, kValidateStageH);
        const PixelRect box_pixels = resolve_rect(*box, kValidateStageW, kValidateStageH);
        if (list_pixels.bottom() > box_pixels.y) {
            issues.push_back("选项组与对话框重叠：choice.list 底边 y=" +
                             fmt_px(list_pixels.bottom()) + " 大于对话框顶边 y=" +
                             fmt_px(box_pixels.y) + "，item_height+gap 会被遮挡");
        }
    }

    // 屏幕：重复 id、面板指向、动作与滑杆区间。
    for (std::size_t i = 0; i < screens.size(); ++i) {
        const UiScreen& screen = screens[i];
        const std::string screen_name = "屏幕「" + screen.id + "」";
        if (screen.id.empty()) {
            issues.push_back("存在 id 为空的屏幕，编辑器无法区分它与其它屏幕");
        } else {
            int count = 0;
            for (const auto& other : screens) {
                if (other.id == screen.id) ++count;
            }
            bool reported = false;
            for (std::size_t j = 0; j < i; ++j) {
                if (screens[j].id == screen.id) {
                    reported = true;
                    break;
                }
            }
            if (count >= 2 && !reported) {
                issues.push_back(screen_name + " id 重复 " + std::to_string(count) +
                                 " 次，查找只会命中第一个");
            }
        }

        if (screen.panel_id.empty()) {
            issues.push_back(screen_name + " 没有指定 panel_id，运行时找不到要绘制的面板");
        } else if (find(screen.panel_id) == nullptr) {
            issues.push_back(screen_name + " 的 panel_id「" + screen.panel_id +
                             "」在元素列表中不存在，屏幕将无法绘制");
        }

        for (const auto& item : screen.items) {
            const std::string item_name = screen_name + " 的项目「" +
                                           (item.label.empty() ? item.action : item.label) + "」";
            if (item.action.empty()) {
                issues.push_back(item_name + " 未设置 action，点击后不会有任何响应");
            } else if (ui_action_from_name(item.action) == UiAction::None) {
                // clamp 不再改作者数据（未来动作要能原样往返），所以这里给软提示，
                // 否则拼错的 action 会静默变成一个点不动的按钮。
                issues.push_back(item_name + " 的 action「" + item.action +
                                 "」无法识别，运行时不会响应");
            }
            if (item.kind == UiItemKind::Slider && !(item.max_value > item.min_value)) {
                issues.push_back(item_name + " 是滑杆但区间非法（min=" + fmt_px(item.min_value) +
                                 ", max=" + fmt_px(item.max_value) +
                                 "），拖动值会失效");
            }
        }
    }

    // 功能栏按钮：占位动作点了没反应，给软提示（不阻断）。
    for (std::size_t i = 0; i < hud_buttons.size(); ++i) {
        const HudQuickbarButton& button = hud_buttons[i];
        if (!button.visible) continue;
        if (button.action == HudButtonAction::None) {
            issues.push_back("功能栏第 " + std::to_string(i + 1) + " 个按钮未设置动作，"
                             "点击后不会有任何响应");
        }
    }

    return issues;
}

// ---------------------------------------------------------------------------
// 序列化
// ---------------------------------------------------------------------------

std::string UiLayout::to_json() const {
    core::Json root = core::Json::object();
    root.set("version", core::Json::from_number(version));
    root.set("name", core::Json::string(name));
    // preset 只记录"这套数值来自哪个内置套装"，方便一键切回；缺字段的老工程按当前默认。
    root.set("preset", core::Json::string(normalize_ui_preset(preset)));

    core::Json array = core::Json::array();
    for (const auto& element : elements) {
        array.push(element_json(element));
    }
    root.set("elements", std::move(array));

    // 始终写 screens（哪怕是空数组）：设计器保存时不会因为缺字段而误删屏幕。
    core::Json screen_array = core::Json::array();
    for (const auto& screen : screens) screen_array.push(screen_json(screen));
    root.set("screens", std::move(screen_array));

    // 功能栏按钮条目：始终写出（默认也写），保证 JSON 往返一致；老工程缺该字段时
    // from_json 回退内置默认，外观等价。
    core::Json hud_array = core::Json::array();
    for (const HudQuickbarButton& button : hud_buttons) {
        core::Json node = core::Json::object();
        node.set("action", core::Json::string(hud_button_action_name(button.action)));
        node.set("label", core::Json::string(button.label));
        // visible 默认 true，只有隐藏时落盘，省噪声（与 element.visible 同约定）。
        if (!button.visible) node.set("visible", core::Json::from_bool(false));
        hud_array.push(std::move(node));
    }
    root.set("hud_buttons", std::move(hud_array));

    return core::json_dump(root) + "\n";
}

bool UiLayout::from_json(const std::string& text, std::string* error) {
    if (error != nullptr) error->clear();

    core::Json root;
    std::string parse_error;
    if (!core::JsonParser::parse(text, &root, &parse_error)) {
        if (error != nullptr) *error = "ui: JSON 解析失败：" + parse_error;
        return false;
    }
    if (root.type != core::Json::Type::Object) {
        if (error != nullptr) *error = "ui: 根节点必须是对象";
        return false;
    }

    // 先解析到临时对象：任何失败都不触碰 *this。
    UiLayout temp = default_layout();
    // default_layout 自带内置屏幕（供 reset_to_default 用）；老工程没有 screens
    // 字段时必须保持空，由后续 ensure_defaults 补齐，不能在这里偷塞默认值。
    temp.screens.clear();
    if (const core::Json* version_node = root.find("version");
        version_node != nullptr && version_node->type == core::Json::Type::Number) {
        temp.version = to_int(version_node->number);
    }
    if (const core::Json* name_node = root.find("name");
        name_node != nullptr && name_node->type == core::Json::Type::String) {
        temp.name = name_node->text;
    }
    if (const core::Json* preset_node = root.find("preset");
        preset_node != nullptr && preset_node->type == core::Json::Type::String) {
        temp.preset = normalize_ui_preset(preset_node->text);
    }

    if (const core::Json* elements_node = root.find("elements")) {
        if (elements_node->type != core::Json::Type::Array) {
            if (error != nullptr) *error = "ui: elements 必须是数组";
            return false;
        }
        std::vector<UiElement> parsed;
        parsed.reserve(elements_node->items.size());
        std::string element_error;
        std::size_t skipped = 0;
        for (std::size_t i = 0; i < elements_node->items.size(); ++i) {
            UiElement element;
            // 单个元素写坏（例如 id 写成数字）不应让整份界面定制静默回到默认：
            // 跳过坏的、保留好的，并把原因记进 error 供上层提示（仍算解析成功）。
            if (!element_from_json(elements_node->items[i], i, &element, &element_error)) {
                ++skipped;
                if (error != nullptr && error->empty()) *error = element_error;
                continue;
            }
            parsed.push_back(std::move(element));
        }
        if (parsed.empty() && !elements_node->items.empty()) {
            // 全坏 = 等于没写，保留默认 5 个元素，避免编辑器列表空白。
            if (error != nullptr && error->empty()) *error = "ui: 全部元素解析失败，已回退默认布局";
            skipped = 0;
        } else {
            temp.elements = std::move(parsed);
        }
        if (skipped > 0 && error != nullptr && error->find("跳过") == std::string::npos) {
            *error = "ui: 跳过 " + std::to_string(skipped) + " 个损坏元素";
        }
    }
    // elements 缺失（老版本 / 空工程）时保留 default_layout() 的全部默认元素。

    if (const core::Json* screens_node = root.find("screens")) {
        if (screens_node->type != core::Json::Type::Array) {
            if (error != nullptr) *error = "ui: screens 必须是数组";
            return false;
        }
        std::vector<UiScreen> parsed_screens;
        parsed_screens.reserve(screens_node->items.size());
        std::string screen_error;
        std::size_t skipped = 0;
        for (std::size_t i = 0; i < screens_node->items.size(); ++i) {
            UiScreen screen;
            // 单个屏幕 / 项目写坏只跳过它自己，其余定制内容照常加载。
            if (!screen_from_json(screens_node->items[i], i, &screen, &screen_error)) {
                ++skipped;
                if (error != nullptr && error->empty()) *error = screen_error;
                continue;
            }
            parsed_screens.push_back(std::move(screen));
        }
        temp.screens = std::move(parsed_screens);
        if (skipped > 0 && error != nullptr && error->find("跳过") == std::string::npos) {
            *error = "ui: 跳过 " + std::to_string(skipped) + " 个损坏屏幕";
        }
    }
    // screens 缺失时保持空，与"缺字段 = 老工程"的兼容约定一致。

    // 功能栏按钮条目：缺字段（老工程）时保留 default_layout() 的内置默认 12 项，
    // 外观与改造前逐项等价；显式给了数组（哪怕是空）就按作者的来。
    if (const core::Json* hud_node = root.find("hud_buttons")) {
        if (hud_node->type != core::Json::Type::Array) {
            if (error != nullptr) *error = "ui: hud_buttons 必须是数组";
            return false;
        }
        std::vector<HudQuickbarButton> parsed_buttons;
        parsed_buttons.reserve(hud_node->items.size());
        for (const core::Json& node : hud_node->items) {
            if (node.type != core::Json::Type::Object) continue;
            HudQuickbarButton button;
            button.action = HudButtonAction::None;
            button.visible = true;
            std::string action_name;
            read_string(node, "action", &action_name);
            button.action = hud_button_action_from_name(action_name);
            read_string(node, "label", &button.label);
            // 老数据没有 visible 字段 -> 保持默认 true；显式 false 才隐藏。
            read_bool(node, "visible", &button.visible);
            parsed_buttons.push_back(std::move(button));
        }
        temp.hud_buttons = std::move(parsed_buttons);
    }

    temp.clamp();

    // v1 -> v2 迁移：补齐 v2 新增的屏幕项（只追加缺失项、不动作者已有的条目与顺序）。
    // 补完 version=2 不再补，作者之后删掉也不会被反复加回。避免老工程 / 已导出的
    // dist 工程看不到「全屏 / 分辨率 / 画廊」这些新功能入口。
    if (temp.version < 2) {
        const auto ensure_item = [&temp](std::string_view screen_id, const char* action,
                                         const char* before_action) {
            UiScreen* screen = temp.find_screen(screen_id);
            if (screen == nullptr) return;
            for (const UiScreenItem& item : screen->items) {
                if (item.action == action) return; // 已有，不重复补
            }
            const UiScreen& def = UiLayout::default_screen(screen_id);
            const UiScreenItem* tmpl = nullptr;
            for (const UiScreenItem& item : def.items) {
                if (item.action == action) {
                    tmpl = &item;
                    break;
                }
            }
            if (tmpl == nullptr) return;
            std::size_t pos = screen->items.size();
            for (std::size_t i = 0; i < screen->items.size(); ++i) {
                if (screen->items[i].action == before_action) {
                    pos = i;
                    break;
                }
            }
            screen->items.insert(
                screen->items.begin() + static_cast<std::ptrdiff_t>(pos), *tmpl);
        };
        ensure_item(screen_ids::kSettings, "fullscreen", "reset_settings");
        ensure_item(screen_ids::kSettings, "resolution", "reset_settings");
        ensure_item(screen_ids::kSettings, "ui_language", "reset_settings");
        ensure_item(screen_ids::kTitle, "gallery", "settings");
        ensure_item(screen_ids::kPause, "gallery", "settings");
        temp.version = 2;
    }

    // 说明：「界面语言」设置项不另开版本档位。它已进 default_screens（新工程 / {}
    // 解析直接带），v1 老工程由上面 v1->v2 的 ensure_item 补齐；v2 工程保留作者已有
    // 屏幕（作者可用编辑器「重置此屏幕」取回默认，含语言项）。version 全路径收敛为 2。

    *this = std::move(temp);
    return true;
}

// ---------------------------------------------------------------------------
// 默认布局：数值必须与 runtime_stage.cpp 的历史常量等价
// ---------------------------------------------------------------------------

const std::vector<UiPreset>& ui_presets() {
    static const std::vector<UiPreset> kPresets = {
        {"summer_pockets", "Summer Pockets 风",
         "无底板白字对白 + 绶带选项 + 底部 12 图标栏 + 右侧竖列，海蓝配色"},
        {"classic", "经典胶囊风",
         "半透明圆角底板 + 列表式选项 + 右上胶囊功能栏，暗色配色"},
    };
    return kPresets;
}

const UiPreset* find_ui_preset(std::string_view id) {
    for (const UiPreset& preset : ui_presets()) {
        if (id == preset.id) return &preset;
    }
    return nullptr;
}

std::string normalize_ui_preset(std::string_view id) {
    if (find_ui_preset(id) != nullptr) return std::string(id);
    return "summer_pockets";
}

UiLayout UiLayout::preset_layout(std::string_view preset_id) {
    const std::string id = normalize_ui_preset(preset_id);
    UiLayout layout = default_layout();
    layout.preset = id;
    if (id != "classic") return layout;

    // ---- 经典胶囊风：数值取自引入 SP 风之前的默认布局（保持作者已有的观感） ----
    // 只覆盖 6 个对白/选项/功能栏元素与右侧竖列的可见性，窗口元素与屏幕条目共用。
    if (UiElement* box = layout.find(ui_ids::kDialogueBox)) {
        box->rect = UiRect{0.06f, 0.68f, 0.88f, 0.28f};
        box->style.fill_token = static_cast<int>(ThemeColor::BgPanel);
        box->style.fill_rgba = 0u;
        box->style.fill_alpha = 215.0f / 255.0f;
        box->style.border_token = static_cast<int>(ThemeColor::BorderStrong);
        box->style.border_alpha = 190.0f / 255.0f;
        box->style.border_width = 1.0f;
        box->style.radius_px = 10.0f;
        box->style.variant = UiVariant::Default; // 经典胶囊风：走投影/描边分支
    }
    if (UiElement* name = layout.find(ui_ids::kNameBox)) {
        name->rect = UiRect{0.08f, 0.635f, 0.0f, 0.075f};
        name->style.fill_token = static_cast<int>(ThemeColor::BgSurface);
        name->style.fill_rgba = 0u;
        name->style.fill_alpha = 240.0f / 255.0f;
        name->style.border_token = static_cast<int>(ThemeColor::BorderStrong);
        name->style.border_rgba = 0u;
        name->style.border_alpha = 190.0f / 255.0f;
        name->style.border_width = 1.0f;
        name->style.radius_px = 6.0f;
        name->style.padding_x = 15.0f;
        name->style.text_token = static_cast<int>(ThemeColor::TextPrimary);
        name->style.text_rgba = 0u;
        name->style.text_alpha = 1.0f;
        name->font_size = 0.0f;
    }
    if (UiElement* text = layout.find(ui_ids::kDialogueText)) {
        text->rect = UiRect{0.082f, 0.735f, 0.836f, 0.20f};
        text->style.text_token = static_cast<int>(ThemeColor::TextPrimary);
        text->style.text_rgba = 0u;
        text->style.text_alpha = 1.0f;
        text->font_size = 0.0f;
        text->line_spacing = 1.45f;
    }
    if (UiElement* choices = layout.find(ui_ids::kChoiceList)) {
        choices->rect = UiRect{0.50f, 0.625f, 0.50f, 0.0f};
        choices->style.fill_token = static_cast<int>(ThemeColor::BgRaised);
        choices->style.fill_rgba = 0u;
        choices->style.fill_alpha = 235.0f / 255.0f;
        choices->style.hover_token = static_cast<int>(ThemeColor::BgHover);
        choices->style.hover_rgba = 0u;
        choices->style.border_token = static_cast<int>(ThemeColor::AccentPrimary);
        choices->style.border_rgba = 0u;
        choices->style.border_alpha = 220.0f / 255.0f;
        choices->style.border_width = 1.0f;
        choices->style.radius_px = 8.0f;
        choices->style.padding_x = 23.0f;
        choices->style.variant = UiVariant::Default; // 经典列表式选项：非绶带
        choices->item_height = 61.0f;
        choices->item_gap = 13.0f;
        choices->font_size = 0.0f;
    }
    if (UiElement* bar = layout.find(ui_ids::kHudQuickbar)) {
        // 12 个按钮要塞进胶囊，比旧版 7 个时更宽；仍贴右上角，保持"胶囊"语义。
        bar->anchor = UiAnchor::TopRight;
        bar->rect = UiRect{0.985f, 0.028f, 0.62f, 0.052f};
        bar->style.fill_token = static_cast<int>(ThemeColor::BgPanel);
        bar->style.fill_rgba = 0u;
        bar->style.fill_alpha = 150.0f / 255.0f;
        bar->style.border_token = static_cast<int>(ThemeColor::BorderStrong);
        bar->style.border_rgba = 0u;
        bar->style.border_alpha = 120.0f / 255.0f;
        bar->style.border_width = 1.0f;
        bar->style.text_token = static_cast<int>(ThemeColor::TextSecondary);
        bar->style.text_rgba = 0u;
        bar->style.hover_token = static_cast<int>(ThemeColor::BgHover);
        bar->style.hover_rgba = 0u;
        bar->style.radius_px = 24.0f;
        bar->style.padding_x = 4.0f;
    }
    if (UiElement* rail = layout.find(ui_ids::kHudRail)) {
        // 经典套装没有右侧竖列：隐藏而不是删除，切回 SP 套装即可恢复。
        rail->visible = false;
    }
    // 经典存档窗是浮动面板、单页 4 列；SP 是全屏 5×2 分页。
    if (UiScreen* save_screen = layout.find_screen(screen_ids::kSave)) {
        save_screen->columns = 4;
    }
    return layout;
}

// 见头文件注释：切套装只换元素排版与配色，screens 整批用作者现有数据。
UiLayout merge_preserving_screens(const UiLayout& new_layout,
                                  const std::vector<UiScreen>& old_screens) {
    UiLayout merged = new_layout;
    // 整套替换而不是按 id 合并：作者的屏幕表就是唯一真相，避免"新套装默认条目
    // 混进来"或"作者删掉的条目被默认值复活"这类反向覆盖。
    merged.screens = old_screens;
    return merged;
}

UiLayout UiLayout::default_layout() {
    UiLayout layout;
    // version=2：与 test_core 冻结的契约一致（default_layout().version == 2、
    // from_json("{}").version == 2）。设置页的「界面语言」项已进 default_screens，
    // 新工程直接带；v1 老工程经 v1->v2 的 ensure_item 一并补上，不另开 v3 档位。
    layout.version = 2;
    layout.name = "default";
    layout.preset = "summer_pockets";
    layout.elements.reserve(12);

    // 1. 对话框底板：参考截图里**没有底板**——文字直接压在 CG 上，靠文字自身
    //    的柔和投影保证可读。这里保留元素（排版区仍需要它），但填充全透明，
    //    运行时不画任何面板；作者改成有 alpha 的填充即可恢复旧观感。
    UiElement box = make_element(ui_ids::kDialogueBox, "对话框", UiAnchor::TopLeft,
                                 UiRect{0.02f, 0.655f, 0.96f, 0.345f});
    box.style.fill_token = UiStyle::kUseTokenNone;
    box.style.fill_rgba = 0x00000000u;
    box.style.fill_alpha = 0.0f;
    box.style.border_width = 0.0f;
    box.style.radius_px = 0.0f;
    box.style.opacity = 1.0f;
    layout.elements.push_back(std::move(box));

    // 2. 姓名框（w=0：按文字自适应）：细条、无填充无边框无圆角，白色文字，
    //    运行时画虚线下划线 + 右端小装饰。
    //    实测参考图（1920×1080）：姓名文字左边缘 x≈0.320W、文字顶 y≈0.712H、
    //    字高约 22px（720p 基准 ≈ 15）。
    UiElement name = make_element(ui_ids::kNameBox, "姓名框", UiAnchor::TopLeft,
                                  UiRect{0.32f, 0.712f, 0.0f, 0.045f});
    name.style.fill_token = UiStyle::kUseTokenNone;
    name.style.fill_rgba = 0x00000000u;
    name.style.border_width = 0.0f;
    name.style.radius_px = 0.0f;
    name.style.padding_x = 0.0f;
    // 对白文字保持白色（token=-1 + 显式白），不随编辑器浅色主题变深。
    name.style.text_token = UiStyle::kUseTokenNone;
    name.style.text_rgba = 0xFFFFFFFFu;
    name.font_size = 15.0f;
    layout.elements.push_back(std::move(name));

    // 3. 对白文字排版区（不画底/边，只贡献内边距与字号）：白色。
    //    实测：首行左边缘 x≈0.193W、文字顶 y≈0.787H、字高约 26px（720p ≈ 17）、
    //    行距约 1.45 倍。
    UiElement text = make_element(ui_ids::kDialogueText, "对白文字", UiAnchor::TopLeft,
                                  UiRect{0.193f, 0.787f, 0.62f, 0.185f});
    text.style.fill_token = UiStyle::kUseTokenNone;
    text.style.fill_rgba = 0x00000000u;
    text.style.border_width = 0.0f;
    text.style.text_token = UiStyle::kUseTokenNone;
    text.style.text_rgba = 0xFFFFFFFFu;
    // 内边距刻意留 0：rect 本身已经是"内缩后的排版区"。再给 padding 会二次内缩，
    // 表现为文字整体下移——这种偏差只靠肉眼对比截图才发现，故写死注释。
    text.style.padding_x = 0.0f;
    text.style.padding_y = 0.0f;
    text.style.radius_px = 0.0f;
    text.font_size = 17.0f;
    text.line_spacing = 1.45f;
    layout.elements.push_back(std::move(text));

    // 4. 推进提示（编辑器里锁定，避免误拖）
    // x 收到 0.895：0.91 时蝴蝶右缘会探进右侧快捷列的命中区，点"继续"变成点"记录"。
    UiElement hint = make_element(ui_ids::kAdvanceHint, "推进提示", UiAnchor::Center,
                                  UiRect{0.895f, 0.925f, 0.03f, 0.03f});
    hint.style.fill_token = UiStyle::kUseTokenNone;
    hint.style.border_width = 0.0f;
    hint.style.text_rgba = 0xE6DCFFFFu;
    hint.style.radius_px = 0.0f;
    hint.locked = true;
    layout.elements.push_back(std::move(hint));

    // 5. 选项组（BottomCenter：x 为中心、y 为底边，向上堆叠）：横向条带，浅蓝
    //    半透明填充、无圆角无边框、文字居中、无序号前缀；运行时在两端画蝴蝶装饰。
    //    实测参考（1464×826）：条带高 49（=720p 43）、间距 35（=30）、
    //    宽 0.594W 且水平居中、四条时底边 y≈0.574H。
    UiElement choices = make_element(ui_ids::kChoiceList, "选项组", UiAnchor::BottomCenter,
                                     UiRect{0.50f, 0.574f, 0.594f, 0.0f});
    choices.style.fill_token = static_cast<int>(ThemeColor::AccentSubtle);
    choices.style.fill_alpha = 0.42f;
    choices.style.hover_token = UiStyle::kUseTokenNone; // 悬停由运行时提亮/提透明
    choices.style.border_width = 0.0f;
    choices.style.radius_px = 0.0f;
    choices.style.padding_x = 0.0f;
    choices.item_height = 43.0f;
    choices.item_gap = 30.0f;
    choices.grow = UiGrow::Up;
    choices.text_align = UiTextAlign::Center;
    choices.font_size = 19.0f;
    layout.elements.push_back(std::move(choices));

    // 6. 游戏内功能栏（底部横向图标+文字条）：无背景面板。
    //    实测参考（1920×1080）：12 个按钮，中心距 0.05W，首项中心 0.223W，
    //    图标高 31px、图标带 y 0.948..0.976，标签 y 0.982..0.992（字高 11px）。
    //    条带取 w=0.60、底边贴舞台底缘，12 等分正好得到 0.05 的步距。
    UiElement quickbar = make_element(ui_ids::kHudQuickbar, "游戏功能栏", UiAnchor::BottomCenter,
                                      UiRect{0.5f, 1.0f, 0.60f, 0.085f});
    quickbar.style.fill_token = UiStyle::kUseTokenNone;
    quickbar.style.fill_rgba = 0x00000000u;
    quickbar.style.border_width = 0.0f;
    quickbar.style.text_token = UiStyle::kUseTokenNone;
    quickbar.style.text_rgba = 0xFFFFFFFFu;
    quickbar.style.hover_token = static_cast<int>(ThemeColor::BgHover);
    quickbar.style.radius_px = 0.0f;
    quickbar.style.padding_x = 0.0f;
    quickbar.font_size = 0.0f;
    layout.elements.push_back(std::move(quickbar));

    // 7. 右侧竖排快捷列：4 个按钮纵向等分，整体贴舞台右侧、纵向落在
    //    0.79..0.98 区间（参考图右列中心 0.810/0.860/0.911/0.961）。
    // 右边留 1.5% 的内缩：参考图右列文字右缘距画面右边约 20px（0.010W），
    // 贴到 1.0 会被舞台边界裁掉。
    // 宽度只包住"图标 + 两字标签"（约 0.062W）：之前给到 0.13W，左半是不可见
    // 空白，却把推进蝴蝶和对话框右下角的点击都吃掉了。
    UiElement rail = make_element(ui_ids::kHudRail, "侧边快捷列", UiAnchor::TopRight,
                                  UiRect{0.985f, 0.79f, 0.062f, 0.19f});
    rail.style.fill_token = UiStyle::kUseTokenNone;
    rail.style.fill_rgba = 0x00000000u;
    rail.style.border_width = 0.0f;
    rail.style.text_token = UiStyle::kUseTokenNone;
    rail.style.text_rgba = 0xFFFFFFFFu;
    rail.style.hover_token = static_cast<int>(ThemeColor::BgHover);
    rail.style.radius_px = 0.0f;
    rail.style.padding_x = 0.0f;
    rail.text_align = UiTextAlign::Right;
    rail.font_size = 0.0f;
    layout.elements.push_back(std::move(rail));

    // 7. 标题菜单（y=.72 让菜单落在标题画面下半部）
    layout.elements.push_back(make_window(ui_ids::kTitleMenu, "标题菜单", 0.5f, 0.72f, 360.0f,
                                          248.0f, 0.88f, 16.0f, 14.0f));
    // 8. Esc 暂停菜单
    layout.elements.push_back(make_window(ui_ids::kPauseMenu, "暂停菜单", 0.5f, 0.5f, 408.0f,
                                          416.0f, 0.88f, 16.0f, 14.0f));
    // 9. 存档 / 读档窗口（最大，716px 高刚好落在 720p 舞台内）
    layout.elements.push_back(make_window(ui_ids::kSaveWindow, "存档窗口", 0.5f, 0.5f, 760.0f,
                                          716.0f, 0.96f, 20.0f, 16.0f));
    // 10. 设置窗口
    layout.elements.push_back(make_window(ui_ids::kSettingsWindow, "设置窗口", 0.5f, 0.5f, 540.0f,
                                          440.0f, 0.96f, 20.0f, 16.0f));
    // 11. 回看窗口
    layout.elements.push_back(make_window(ui_ids::kBacklogWindow, "回看窗口", 0.5f, 0.5f, 640.0f,
                                          460.0f, 0.96f, 20.0f, 16.0f));

    layout.screens = default_screens();
    layout.hud_buttons = default_hud_buttons();
    return layout;
}

const UiLayout& default_layout_ref() {
    static const UiLayout layout = UiLayout::default_layout();
    return layout;
}

const UiElement& UiLayout::default_element(std::string_view id) {
    const UiLayout& layout = default_layout_ref();
    for (const auto& element : layout.elements) {
        if (std::string_view(element.id) == id) return element;
    }

    // 未知 id 的静态兜底：不画填充/边框、无显示名；其余字段取结构体默认值。
    static const UiElement fallback = [] {
        UiElement element;
        element.style.fill_token = UiStyle::kUseTokenNone;
        element.style.fill_rgba = 0x00000000u;
        element.style.border_token = UiStyle::kUseTokenNone;
        element.style.border_width = 0.0f;
        element.style.radius_px = 0.0f;
        return element;
    }();
    return fallback;
}

// ---------------------------------------------------------------------------
// 颜色
// ---------------------------------------------------------------------------

std::uint32_t resolve_color(const Theme* theme, int token, std::uint32_t rgba, float alpha,
                            float opacity) {
    std::uint32_t base = rgba;
    if (token >= 0 && theme != nullptr) {
        base = theme->color(static_cast<ThemeColor>(token));
    }

    // 显式色为 0 且不使用 token = 明确表达"不画"，直接返回 0（保留该语义）。
    if (token < 0 && base == 0) return 0;

    const float source_alpha = static_cast<float>(base & 0xFFu);
    const float factor = clamp01(alpha) * clamp01(opacity);
    long blended = std::lround(static_cast<double>(source_alpha * factor));
    if (blended < 0) blended = 0;
    if (blended > 255) blended = 255;

    return (base & 0xFFFFFF00u) | static_cast<std::uint32_t>(blended);
}

bool theme_color_at(int index, ThemeColor* out) {
    if (out == nullptr) return false;
    if (index < 0 || index >= static_cast<int>(kThemeColorCount)) return false;
    *out = static_cast<ThemeColor>(index);
    return true;
}

int theme_color_index(ThemeColor color) {
    const int index = static_cast<int>(color);
    if (index < 0 || index >= static_cast<int>(kThemeColorCount)) return -1;
    return index;
}

// ---------------------------------------------------------------------------
// 几何解算
// ---------------------------------------------------------------------------

PixelRect resolve_rect(const UiElement& element, float stage_w, float stage_h) {
    const UiRect& rect = element.rect;

    // w/h 为 0（或非法负值）时输出 0：内容尺寸由调用方决定，这里不猜。
    const float w = rect.w > 0.0f ? rect.w * stage_w : 0.0f;
    const float h = rect.h > 0.0f ? rect.h * stage_h : 0.0f;
    return anchored_rect(element.anchor, rect.x * stage_w, rect.y * stage_h, w, h);
}

PixelRect resolve_window_rect(const UiElement& element, float view_w, float view_h) {
    // 尺寸优先用 720p 基准像素；未配置时退回旧的归一化 rect，老数据也能画。
    // 走 stage_scale：极小窗下缩放基准有下限，窗口面板不会被压成一团。
    const float w = element.window_w_px > 0.0f ? stage_scale(element.window_w_px, view_h)
                                               : element.rect.w * view_w;
    const float h = element.window_h_px > 0.0f ? stage_scale(element.window_h_px, view_h)
                                               : element.rect.h * view_h;
    return anchored_rect(element.anchor, element.rect.x * view_w, element.rect.y * view_h, w, h);
}

// ---------------------------------------------------------------------------
// 九宫格切片几何：运行时与设计器共用的唯一实现（WYSIWYG，见头文件契约）。
// ---------------------------------------------------------------------------
void nine_slice_rects(const PixelRect& box, float tex_w, float tex_h, float slice_l,
                      float slice_r, float slice_t, float slice_b, float stage_h,
                      NineSlice* out_slice, NineSliceCell* out_cells) {
    // 先把输出清零：任何早退路径下调用方拿到的都是"全 0 = 不画"的安全值。
    if (out_slice != nullptr) *out_slice = NineSlice{};
    if (out_cells != nullptr) {
        for (int i = 0; i < kNineSliceCells; ++i) out_cells[i] = NineSliceCell{};
    }

    const float box_w = box.w;
    const float box_h = box.h;
    if (box_w <= 0.0f || box_h <= 0.0f) return;

    // 1) 720p 基准像素 -> 底板（目标）像素。
    float dl = stage_scale(slice_l, stage_h);
    float dr = stage_scale(slice_r, stage_h);
    float dt = stage_scale(slice_t, stage_h);
    float db = stage_scale(slice_b, stage_h);
    // 2) 底板像素 -> 源贴图像素：按"贴图 / 底板"尺寸比换算。贴图尺寸无效
    //    （<=0）时源边距退化为 0，此时等价于整图取样，不会越界。
    const float sx = (tex_w > 0.0f) ? (tex_w / box_w) : 0.0f;
    const float sy = (tex_h > 0.0f) ? (tex_h / box_h) : 0.0f;
    float sl = dl * sx;
    float sr = dr * sx;
    float st_top = dt * sy;
    float sb = db * sy;

    // 3) 收敛：任一边距都不能超过对应边的一半，否则格子会反转、中心变负宽。
    const float half_w = box_w * 0.5f;
    const float half_h = box_h * 0.5f;
    dl = std::clamp(dl, 0.0f, half_w);
    dr = std::clamp(dr, 0.0f, half_w);
    dt = std::clamp(dt, 0.0f, half_h);
    db = std::clamp(db, 0.0f, half_h);
    const float shalf_w = tex_w > 0.0f ? tex_w * 0.5f : 0.0f;
    const float shalf_h = tex_h > 0.0f ? tex_h * 0.5f : 0.0f;
    sl = std::clamp(sl, 0.0f, shalf_w);
    sr = std::clamp(sr, 0.0f, shalf_w);
    st_top = std::clamp(st_top, 0.0f, shalf_h);
    sb = std::clamp(sb, 0.0f, shalf_h);

    if (out_slice != nullptr) {
        out_slice->dest_l = dl;
        out_slice->dest_r = dr;
        out_slice->dest_t = dt;
        out_slice->dest_b = db;
        out_slice->src_l = sl;
        out_slice->src_r = sr;
        out_slice->src_t = st_top;
        out_slice->src_b = sb;
    }
    if (out_cells == nullptr) return;

    // 中心/边格的尺寸：目标 = 底板减两侧边距，源 = 贴图减两侧边距。
    const float mid_dx = box_w - dl - dr;
    const float mid_dy = box_h - dt - db;
    const float mid_sx = tex_w - sl - sr;
    const float mid_sy = tex_h - st_top - sb;

    // 三列（左/中/右）的目标 x 起点、目标宽、源 x 起点、源宽。
    const float col_x[3] = {box.x, box.x + dl, box.x + dl + mid_dx};
    const float col_dw[3] = {dl, mid_dx, dr};
    const float col_sx[3] = {0.0f, sl, sl + mid_sx};
    const float col_sw[3] = {sl, mid_sx, sr};
    // 三行（上/中/下）同理。
    const float row_y[3] = {box.y, box.y + dt, box.y + dt + mid_dy};
    const float row_dh[3] = {dt, mid_dy, db};
    const float row_sy[3] = {0.0f, st_top, st_top + mid_sy};
    const float row_sh[3] = {st_top, mid_sy, sb};

    // 输出顺序固定：0..8 = 左上、上、右上、左、中、右、左下、下、右下。
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            NineSliceCell& cell = out_cells[row * 3 + col];
            cell.dest.x = col_x[col];
            cell.dest.y = row_y[row];
            cell.dest.w = col_dw[col];
            cell.dest.h = row_dh[row];
            cell.src.x = col_sx[col];
            cell.src.y = row_sy[row];
            cell.src.w = col_sw[col];
            cell.src.h = row_sh[row];
        }
    }
}

int rail_button_count() { return 4; }

const char* rail_button_label(int index) {
    // 顺序对应参考图右列：CLOSE / VOICE / LOG / LOCK。
    // 第 3 项是回看（对话记录）：底栏的 RECORD 已经叫"记录"了，
    // 两个同名入口会让人以为点哪个都一样。
    static const char* const kLabels[] = {"关闭", "语音", "回看", "锁定"};
    static_assert(std::size(kLabels) == 4, "右列标签数量必须等于 rail_button_count()");
    if (index < 0 || index >= static_cast<int>(std::size(kLabels))) return "";
    return kLabels[index];
}

float advance_tip_size(const UiElement& element, float stage_w, float stage_h) {
    // 三角宽约 2*size、高约 1.4*size，直接用 rect.h 会在 h 很大时冲出元素框；
    // 用 min(h, w/2) 让宽高都能影响尺寸，且运行时与设计器得到完全相同的值。
    // rect 是归一化值，直接乘舞台尺寸；不能走 scale_px（那是给 720p 像素用的）。
    const float h_px = element.rect.h * stage_h;
    const float w_px = element.rect.w * stage_w;
    return std::max(std::min(h_px, w_px * 0.5f), 6.0f);
}

PixelRect hud_button_rect(const UiElement& bar, float stage_w, float stage_h, int index,
                          int count) {
    if (index < 0 || count <= 0 || index >= count) return PixelRect{};
    const PixelRect area = resolve_rect(bar, stage_w, stage_h);
    const float pad = stage_scale(bar.style.padding_x, stage_h);
    // 底部安全边距：HUD 栏默认贴舞台底缘（rect y=1.0），按钮与胶囊底板会顶到屏幕最底边，
    // 窄屏/刘海/非 16:9 窗口下容易被系统手势条或屏幕边缘吃掉。这里让整组内容相对
    // 栏底边上收一个固定安全边距（720p 基准 6px），绘制/命中/设计器预览共用这一份几何，
    // 三端一致。取 min(6px, 栏高*0.08) 防止栏被作者调得极矮时边距吃掉全部高度。
    const float bottom_safe = std::min(stage_scale(6.0f, stage_h), area.h * 0.08f);
    // 横向用 padding_x 均分；纵向固定按高度 8% 留白，再上收底部安全边距。
    // 之前纵向也减 padding_x，作者把内边距调到 40 时按钮会变成 1px 高的可点条并掉出胶囊。
    const float usable = std::max(area.w - pad * 2.0f, 0.0f);
    const float step = usable / static_cast<float>(count);
    const float inner_h = std::max(area.h - bottom_safe, 0.0f);
    PixelRect out;
    out.x = area.x + pad + step * static_cast<float>(index);
    out.y = area.y + inner_h * 0.08f;
    out.w = step;
    out.h = std::max(inner_h * 0.84f, 1.0f);
    return out;
}

PixelRect rail_button_rect(const UiElement& rail, float stage_w, float stage_h, int index,
                           int count) {
    if (index < 0 || count <= 0 || index >= count) return PixelRect{};
    const PixelRect area = resolve_rect(rail, stage_w, stage_h);
    // 纵向内缩用 padding_y：padding_x 的语义是"文字距右边缘"，拿它做纵向缩进时
    // 作者一调大，4 个格子就会被压扁——与 hud_button_rect 修过的坑同源。
    const float pad = stage_scale(rail.style.padding_y, stage_h);
    // 纵向等分；横向按元素宽度右对齐（文字贴右边，图标贴文字左侧由运行时装）。
    const float usable = std::max(area.h - pad * 2.0f, 0.0f);
    const float step = usable / static_cast<float>(count);
    PixelRect out;
    out.x = area.x;
    out.y = area.y + pad + step * static_cast<float>(index);
    out.w = area.w;
    out.h = step;
    return out;
}

PixelRect choice_item_rect(const UiElement& list, float stage_w, float stage_h, int index,
                           int count) {
    // count<=0 时没有"第 index 个按钮"这种东西，按契约返回空矩形。
    if (index < 0 || count <= 0 || index >= count) return PixelRect{};

    const PixelRect area = resolve_rect(list, stage_w, stage_h);
    // item_height 为 0（未配置）时按舞台高度的 8.5% 兜底，保证总能画出可点的按钮。
    const float item_h =
        list.item_height > 0.0f ? stage_scale(list.item_height, stage_h) : stage_h * 0.085f;
    const float gap = list.item_gap > 0.0f ? stage_scale(list.item_gap, stage_h) : 0.0f;

    PixelRect out;
    out.w = area.w;
    out.h = item_h;
    // area.x 已经是按 anchor 解算后的左边缘：Center 系在 resolve_rect 里减过 w/2，
    // Right 系减过 w，这里不能再居中一次。
    out.x = area.x;

    const float step = item_h + gap;
    if (list.grow == UiGrow::Up) {
        // 第 0 项贴 list 底边，第 i 项再往上挪 i 个 (item_h + gap)。
        out.y = area.bottom() - static_cast<float>(index + 1) * item_h -
                static_cast<float>(index) * gap;
    } else {
        out.y = area.y + static_cast<float>(index) * step;
    }
    return out;
}

float auto_font_size(std::string_view id, float stage_height) {
    // 比例与上下限来自改造前 runtime_stage.cpp 的三处 clamp，迁移时原样保留，
    // 避免"数据化"顺手改了字号。未知 id 用对白的中间值。
    if (id == ui_ids::kNameBox) {
        return std::clamp(stage_height * 0.040f, 12.0f, 26.0f);
    }
    if (id == ui_ids::kDialogueText) {
        return std::clamp(stage_height * 0.046f, 13.0f, 30.0f);
    }
    if (id == ui_ids::kChoiceList) {
        return std::clamp(stage_height * 0.038f, 12.0f, 24.0f);
    }
    if (id == ui_ids::kAdvanceHint) {
        return std::clamp(stage_height * 0.024f, 10.0f, 15.0f);
    }
    if (id == ui_ids::kHudQuickbar || id == ui_ids::kHudRail) {
        // 参考图标签是 11px@1080p 的小字（≈7.3px@720p）。拉丁字母 7px 仍可辨认，
        // 中文 7px 会糊成一团，故取 0.016H 并夹到 10..20：比例接近，也保证可读。
        return std::clamp(stage_height * 0.016f, 10.0f, 20.0f);
    }
    if (id == ui_ids::kTitleMenu || id == ui_ids::kPauseMenu) {
        return std::clamp(stage_height * 0.030f, 12.0f, 22.0f);
    }
    if (id == ui_ids::kSaveWindow || id == ui_ids::kSettingsWindow ||
        id == ui_ids::kBacklogWindow) {
        return std::clamp(stage_height * 0.026f, 12.0f, 20.0f);
    }
    return std::clamp(stage_height * 0.036f, 12.0f, 24.0f);
}

float aligned_text_x(UiTextAlign align, float box_x, float box_w, float text_w,
                     float padding) {
    const float usable = std::max(box_w - padding * 2.0f, 0.0f);
    switch (align) {
        case UiTextAlign::Center:
            return box_x + padding + (usable - text_w) * 0.5f;
        case UiTextAlign::Right:
            return box_x + padding + (usable - text_w);
        case UiTextAlign::Left:
        default:
            return box_x + padding;
    }
}

PixelRect element_visual_rect(const UiElement& element, float stage_w, float stage_h,
                              int list_count) {
    // 窗口元素的尺寸在 window_w_px/h_px（720p 像素），rect.w/h 恒为 0；
    // 漏掉这个分派会让设计器的选框与命中变成 0×0（审查 A2）。
    if (is_window_element(element.id)) return resolve_window_rect(element, stage_w, stage_h);
    const PixelRect base = resolve_rect(element, stage_w, stage_h);
    if (element.id != ui_ids::kChoiceList || list_count <= 0) return base;

    // 按钮向上生长时 base.h 为 0（list 的 rect 只描述"底边 + 宽"），
    // 若直接拿 base 画选框，框会落在按钮下方——这正是 R1 的成因。
    PixelRect union_rect = choice_item_rect(element, stage_w, stage_h, 0, list_count);
    for (int i = 1; i < list_count; ++i) {
        const PixelRect item = choice_item_rect(element, stage_w, stage_h, i, list_count);
        const float left = std::min(union_rect.x, item.x);
        const float top = std::min(union_rect.y, item.y);
        const float right = std::max(union_rect.right(), item.right());
        const float bottom = std::max(union_rect.bottom(), item.bottom());
        union_rect = PixelRect{left, top, right - left, bottom - top};
    }
    return union_rect;
}

// ---------------------------------------------------------------------------
// 命中框：只读纯函数（见头文件契约）。绘制与命中各自调用，不再靠副作用累积。
// ---------------------------------------------------------------------------

std::vector<PixelRect> choice_hit_rects(const UiElement& list, float stage_w, float stage_h,
                                        int count, float rise) {
    std::vector<PixelRect> hits;
    if (count <= 0) return hits;
    hits.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const PixelRect item = choice_item_rect(list, stage_w, stage_h, i, count);
        // rise 作用在 y 上：选项组淡入时整体从下方上浮，命中矩形跟最终绘制矩形一致。
        PixelRect hit = item;
        hit.y = item.y + rise;
        hits.push_back(hit);
    }
    return hits;
}

std::vector<PixelRect> hud_hit_rects(const UiElement& bar, float stage_w, float stage_h,
                                     int count) {
    std::vector<PixelRect> hits;
    if (count <= 0) return hits;
    hits.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        // hud_button_rect 对越界下标返回空矩形，这里照实 push（调用方按 w<=0 跳过）。
        hits.push_back(hud_button_rect(bar, stage_w, stage_h, i, count));
    }
    return hits;
}

std::vector<PixelRect> rail_hit_rects(const UiElement& rail, float stage_w, float stage_h) {
    std::vector<PixelRect> hits;
    const int count = rail_button_count();
    hits.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        hits.push_back(rail_button_rect(rail, stage_w, stage_h, i, count));
    }
    return hits;
}

} // namespace gal::ui
