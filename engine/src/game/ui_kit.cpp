#include "gal/game/ui_kit.h"

#include "gal/game/game_draw.h"
#include "gal/ui/ui_layout.h"
#include "gal/util/color_util.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

namespace gal::game::ui_kit {
namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;
using gal::ui::UiElement;
using gal::ui::UiStyle;

ImVec4 vec(const Theme& theme, ThemeColor token) {
    return gal::util::theme_to_imvec4(theme.color(token));
}

ImU32 col(const Theme& theme, ThemeColor token) {
    // 唯一实现收到 game_draw：ui_kit 只是转发，避免"两份 token 换算、将来改一处漏一处"。
    return draw::theme_col(theme, token);
}

// ---------------------------------------------------------------------------
// ImU32(0xAABBGGRR) 通道运算。只拆分/重组已有颜色，不引入任何固定色常量。
// ---------------------------------------------------------------------------

struct Channels {
    int r, g, b, a;
};

Channels unpack(ImU32 c) {
    return {static_cast<int>(c & 0xFFu), static_cast<int>((c >> 8) & 0xFFu),
            static_cast<int>((c >> 16) & 0xFFu), static_cast<int>((c >> 24) & 0xFFu)};
}

ImU32 pack(int r, int g, int b, int a) {
    const auto byte = [](int v) { return std::clamp(v, 0, 255); };
    return gal::util::rgb_to_imcol32(byte(r), byte(g), byte(b), byte(a));
}

int alpha_of(ImU32 c) { return static_cast<int>((c >> 24) & 0xFFu); }

ImU32 with_alpha(ImU32 c, float factor) {
    if (c == 0) return 0;
    const Channels s = unpack(c);
    const int a = static_cast<int>(std::lround(
        static_cast<double>(s.a) * std::clamp(factor, 0.0f, 1.0f)));
    return pack(s.r, s.g, s.b, a);
}

// 两色按 t 混合（含 alpha），用于"fill 与主题色混合"的渐变。
ImU32 mix(ImU32 a, ImU32 b, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    const Channels x = unpack(a);
    const Channels y = unpack(b);
    const auto lerp = [k](int p, int q) {
        return static_cast<int>(std::lround(static_cast<double>(p) +
                                            (static_cast<double>(q) - p) * k));
    };
    return pack(lerp(x.r, y.r), lerp(x.g, y.g), lerp(x.b, y.b), lerp(x.a, y.a));
}

// 只调 RGB 明暗，alpha 不变。投影用它把底板色压暗，深浅主题都成立。
ImU32 shade(ImU32 c, float factor) {
    const Channels s = unpack(c);
    const float f = std::clamp(factor, 0.0f, 2.0f);
    return pack(static_cast<int>(std::lround(s.r * f)),
                static_cast<int>(std::lround(s.g * f)),
                static_cast<int>(std::lround(s.b * f)), s.a);
}

bool finite(float v) { return std::isfinite(v); }

bool valid_rect(const ImVec2& pmin, const ImVec2& pmax) {
    return finite(pmin.x) && finite(pmin.y) && finite(pmax.x) && finite(pmax.y) &&
           (pmax.x - pmin.x) > 1.0f && (pmax.y - pmin.y) > 1.0f;
}

float font_size(const UiElement& element) {
    const float s = element.font_size;
    if (!finite(s) || s <= 0.0f) return ImGui::GetFontSize();
    return std::clamp(s, 6.0f, 96.0f);
}

float pad_x(const UiElement& element) {
    const float p = element.style.padding_x;
    return (finite(p) && p > 0.0f) ? std::clamp(p, 0.0f, 64.0f) : 16.0f;
}

// UiStyle 默认 text_rgba 是白色但不带 token：这是"没配置"的哨兵，不是作者
// 真想要白字。直接拿它当文字色会在浅色主题上糊成一片，所以交给主题 token。
bool text_unset(const UiStyle& style) {
    return style.text_token == UiStyle::kUseTokenNone && style.text_rgba == 0xFFFFFFFFu;
}

ImU32 text_color(const Theme& theme, const UiElement& element, ThemeColor fallback) {
    if (text_unset(element.style)) return col(theme, fallback);
    const ImU32 c = style_color(theme, element.style, UiStyleRole::Text);
    return alpha_of(c) > 0 ? c : col(theme, fallback);
}

ImU32 fill_color(const Theme& theme, const UiElement& element) {
    const ImU32 c = style_color(theme, element.style, UiStyleRole::Fill);
    return alpha_of(c) > 0 ? c : col(theme, ThemeColor::BgPanel);
}

ImU32 border_color(const Theme& theme, const UiElement& element) {
    const ImU32 c = style_color(theme, element.style, UiStyleRole::Border);
    return alpha_of(c) > 0 ? c : col(theme, ThemeColor::BorderStrong);
}

float panel_radius(const UiElement& element, float max_radius) {
    const float r = element.style.radius_px;
    if (!finite(r) || r <= 0.0f) return 0.0f;
    return std::clamp(r, 0.0f, std::max(0.0f, max_radius));
}

float button_rounding(const UiElement& element, float height) {
    const float r = element.style.radius_px > 0.0f && finite(element.style.radius_px)
                        ? element.style.radius_px
                        : 8.0f;
    return std::clamp(r, 2.0f, std::max(2.0f, height * 0.5f));
}

// 菜单按钮的命中与绘制共用的唯一绘制体：旧 menu_button 与新 draw_menu_*
// 都走这里，避免"旧按钮一套、新按钮又一套"。
void draw_menu_button_body(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                           const Theme& theme, const UiElement& element,
                           const char* label, const char* hint,
                           bool hovered, bool enabled) {
    const float fs = font_size(element);
    const float px = pad_x(element);
    const float h = pmax.y - pmin.y;
    const float dim = enabled ? 1.0f : 0.45f;
    const bool active_hover = hovered && enabled;

    if (active_hover) {
        const ImU32 hover = style_color(theme, element.style, UiStyleRole::Hover);
        dl->AddRectFilled(pmin, pmax, with_alpha(hover, dim),
                          button_rounding(element, h));
        // 悬停时左侧亮起强调条，标题类界面的"焦点感"主要靠它。
        const float bar_w = std::clamp(fs * 0.17f, 3.0f, 6.0f);
        const float inset = std::clamp(fs * 0.32f, 4.0f, 12.0f);
        dl->AddRectFilled(ImVec2(pmin.x, pmin.y + inset),
                          ImVec2(pmin.x + bar_w, pmax.y - inset),
                          with_alpha(col(theme, ThemeColor::AccentHover), dim),
                          bar_w * 0.5f);
    }

    if (label != nullptr && label[0] != '\0') {
        const ImU32 c = enabled
                            ? text_color(theme, element, active_hover
                                                           ? ThemeColor::TextPrimary
                                                           : ThemeColor::TextSecondary)
                            : col(theme, ThemeColor::TextDisabled);
        const float ty = pmin.y + std::max(0.0f, (h - fs) * 0.5f);
        dl->AddText(ImGui::GetFont(), fs, ImVec2(pmin.x + px, ty), with_alpha(c, dim), label);
    }

    if (hint != nullptr && hint[0] != '\0') {
        const float hs = fs * 0.82f;
        const float hw = ImGui::GetFont()->CalcTextSizeA(hs, FLT_MAX, 0.0f, hint).x;
        const float hx = std::max(pmin.x + px, pmax.x - px - hw);
        const float hy = pmin.y + std::max(0.0f, (h - hs) * 0.5f);
        dl->AddText(ImGui::GetFont(), hs, ImVec2(hx, hy),
                    with_alpha(col(theme, ThemeColor::TextTertiary), dim), hint);
    }
}

// 滑杆的几何只有这一份：纯绘制与拖动命中必须共用，否则拖动位置和拇指对不上。
struct SliderParts {
    ImVec2 track_min;
    ImVec2 track_max;
    float line_y = 0.0f;
    float value_reserve = 0.0f; // >0 表示右侧画了数值，命中用不到但绘制要用
    bool draw_label = false;
};

SliderParts slider_parts(const ImVec2& pmin, const ImVec2& pmax,
                         const UiElement& element, const char* label) {
    SliderParts out;
    const float fs = font_size(element);
    const float px = pad_x(element);
    out.line_y = (pmin.y + pmax.y) * 0.5f;

    out.draw_label = label != nullptr && label[0] != '\0';
    float label_w = out.draw_label
                        ? ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.0f, label).x + px * 0.6f
                        : 0.0f;
    out.value_reserve = fs * 2.4f;

    float x0 = pmin.x + px + label_w;
    float x1 = pmax.x - px - out.value_reserve;
    if (!(x1 >= x0 + 12.0f)) {
        // 空间不够：整行让给轨道，标签与数值都让位。
        out.draw_label = false;
        out.value_reserve = 0.0f;
        x0 = pmin.x + px;
        x1 = pmax.x - px;
    }
    const float half_h = std::clamp(fs * 0.09f, 1.0f, 2.5f);
    out.track_min = ImVec2(x0, out.line_y - half_h);
    out.track_max = ImVec2(std::max(x0, x1), out.line_y + half_h);
    return out;
}

// 交互控件的 ImGui ID：带上元素 id，避免存档槽等"同文案多实例"抢同一个 ID。
std::string control_id(const char* prefix, const UiElement& element, const char* label) {
    std::string id(prefix);
    id += "##";
    id += element.id;
    id += "##";
    id += label;
    return id;
}

bool valid_size(const ImVec2& size) {
    return finite(size.x) && finite(size.y) && size.x > 0.0f && size.y > 0.0f;
}

} // namespace

ImU32 style_color(const Theme& theme, const UiStyle& style, UiStyleRole role) {
    std::uint32_t rgba = 0;
    switch (role) {
        case UiStyleRole::Fill:
            rgba = gal::ui::resolve_color(&theme, style.fill_token, style.fill_rgba,
                                          style.fill_alpha, style.opacity);
            break;
        case UiStyleRole::Border:
            rgba = gal::ui::resolve_color(&theme, style.border_token, style.border_rgba,
                                          style.border_alpha, style.opacity);
            break;
        case UiStyleRole::Text:
            rgba = gal::ui::resolve_color(&theme, style.text_token, style.text_rgba,
                                          style.text_alpha, style.opacity);
            break;
        case UiStyleRole::Hover:
            rgba = gal::ui::resolve_color(&theme, style.hover_token, style.hover_rgba,
                                          1.0f, style.opacity);
            // Hover 未配置时退化到 Fill，Fill 也没有时退化到主题 BgHover。
            if ((rgba & 0xFFu) == 0) {
                rgba = gal::ui::resolve_color(&theme, style.fill_token, style.fill_rgba,
                                              style.fill_alpha, style.opacity);
            }
            if ((rgba & 0xFFu) == 0) {
                rgba = gal::ui::resolve_color(
                    &theme, static_cast<int>(ThemeColor::BgHover), 0, 1.0f, style.opacity);
            }
            break;
    }
    return gal::util::theme_to_imcol32(rgba);
}

void place_window(const gal::ui::UiElement& element, float view_w, float view_h) {
    if (!finite(view_w) || !finite(view_h) || view_w <= 0.0f || view_h <= 0.0f) return;
    const gal::ui::PixelRect r = gal::ui::resolve_window_rect(element, view_w, view_h);
    // resolve_window_rect 已按 anchor 折算成左上角，这里不再施加 pivot。
    if (!finite(r.x) || !finite(r.y) || !finite(r.w) || !finite(r.h)) return;
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    ImGui::SetNextWindowPos(ImVec2(r.x, r.y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(r.w, r.h), ImGuiCond_Always);
}

void draw_panel(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                const Theme& theme, const UiElement& element) {
    if (dl == nullptr || !valid_rect(pmin, pmax)) return;
    const float w = pmax.x - pmin.x;
    const float h = pmax.y - pmin.y;
    const float radius = panel_radius(element, std::min(w, h) * 0.5f);
    const ImU32 fill = fill_color(theme, element);
    const ImU32 border = border_color(theme, element);
    const ImU32 accent = col(theme, ThemeColor::AccentPrimary);

    // 投影：把底板色压暗（而非写死黑），浅色主题下也能看出层次。
    const ImU32 shadow_base = shade(fill, 0.35f);
    for (int i = 3; i >= 1; --i) {
        const float off = static_cast<float>(i) * 2.0f;
        dl->AddRectFilled(ImVec2(pmin.x + off * 0.5f, pmin.y + off),
                          ImVec2(pmax.x + off * 0.5f, pmax.y + off),
                          with_alpha(shadow_base, 0.17f - static_cast<float>(i) * 0.035f),
                          radius + off);
    }

    // 圆角底板 + 内部垂直渐变。AddRectFilledMultiColor 不支持圆角，
    // 所以先铺圆角纯色底，再在内缩区域画顶浅底深的渐变带。
    dl->AddRectFilled(pmin, pmax, fill, radius);
    const float inset = std::min(radius, std::min(w, h) * 0.28f);
    if (inset > 0.5f && w > inset * 2.0f + 2.0f && h > inset * 2.0f + 2.0f) {
        const ImU32 top = shade(mix(fill, col(theme, ThemeColor::AccentSubtle), 0.18f), 1.10f);
        const ImU32 bottom = shade(mix(fill, col(theme, ThemeColor::BgSurface), 0.28f), 0.90f);
        dl->AddRectFilledMultiColor(
            ImVec2(pmin.x + inset, pmin.y + 1.0f),
            ImVec2(pmax.x - inset, pmax.y - 1.0f), top, top, bottom, bottom);
    }

    // 双线边框：外实内虚，细而清楚。
    const float border_w = element.style.border_width;
    if (alpha_of(border) > 0 && finite(border_w) && border_w > 0.0f) {
        const float bw = std::clamp(border_w, 0.5f, 6.0f);
        dl->AddRect(pmin, pmax, border, radius, bw, 0);
        const float inner = std::min(3.0f, std::min(w, h) * 0.08f);
        if (w > inner * 2.0f + 2.0f && h > inner * 2.0f + 2.0f) {
            dl->AddRect(ImVec2(pmin.x + inner, pmin.y + inner),
                        ImVec2(pmax.x - inner, pmax.y - inner),
                        with_alpha(border, 0.45f), std::max(0.0f, radius - inner), 1.0f, 0);
        }
    }

    // 顶部短缎带 + 四角小圆点：少量几何高光，程序化生成，不依赖素材。
    const float ribbon_w = std::clamp(w * 0.18f, 36.0f, 120.0f);
    const float ribbon_h = std::clamp(h * 0.018f, 3.0f, 7.0f);
    if (w > ribbon_w + 20.0f) {
        const float cx = (pmin.x + pmax.x) * 0.5f;
        dl->AddRectFilled(ImVec2(cx - ribbon_w * 0.5f, pmin.y - 1.0f),
                          ImVec2(cx + ribbon_w * 0.5f, pmin.y + ribbon_h),
                          with_alpha(accent, 0.9f), ribbon_h * 0.5f);
        dl->AddRectFilled(ImVec2(cx - ribbon_w * 0.5f + 4.0f, pmin.y + 1.0f),
                          ImVec2(cx + ribbon_w * 0.5f - 4.0f, pmin.y + 2.0f),
                          with_alpha(col(theme, ThemeColor::AccentSubtle), 0.85f), 1.0f);
    }
    const float dot_r = std::clamp(std::min(w, h) * 0.012f, 1.5f, 3.5f);
    const float corner = std::min(radius * 0.8f, 12.0f) + dot_r;
    if (w > corner * 2.0f && h > corner * 2.0f) {
        const ImU32 dot = with_alpha(accent, 0.55f);
        dl->AddCircleFilled(ImVec2(pmin.x + corner, pmin.y + corner), dot_r, dot, 8);
        dl->AddCircleFilled(ImVec2(pmax.x - corner, pmin.y + corner), dot_r, dot, 8);
        dl->AddCircleFilled(ImVec2(pmin.x + corner, pmax.y - corner), dot_r, dot, 8);
        dl->AddCircleFilled(ImVec2(pmax.x - corner, pmax.y - corner), dot_r, dot, 8);
    }
}

float window_header_height(const UiElement& element, float panel_h) {
    const float fs = font_size(element);
    const float px = pad_x(element);
    const float header_cap = std::max(0.0f, panel_h) * 0.45f;
    // 小面板时 clamp 上界可能小于下界，先兜住再夹。
    return header_cap >= 28.0f ? std::clamp(fs * 2.4f + px * 0.5f, 28.0f, header_cap)
                               : header_cap;
}

ImVec2 window_content_origin(const UiElement& element, const ImVec2& pmin,
                             const ImVec2& pmax) {
    const float px = pad_x(element);
    const float header_h = window_header_height(element, pmax.y - pmin.y);
    return ImVec2(pmin.x + px, pmin.y + header_h + std::max(6.0f, px * 0.5f));
}

void draw_window_header(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                        const Theme& theme, const UiElement& element, const char* title) {
    if (dl == nullptr || !valid_rect(pmin, pmax)) return;
    const float fs = font_size(element);
    const float px = pad_x(element);
    const float header_h = window_header_height(element, pmax.y - pmin.y);
    const ImU32 accent = col(theme, ThemeColor::AccentPrimary);
    const ImU32 border = border_color(theme, element);

    const float bar_x = pmin.x + px;
    const float bar_w = std::clamp(fs * 0.22f, 3.0f, 6.0f);
    const float bar_top = pmin.y + px * 0.6f;
    const float bar_bottom = pmin.y + header_h - px * 0.3f;
    if (bar_bottom > bar_top) {
        dl->AddRectFilled(ImVec2(bar_x, bar_top), ImVec2(bar_x + bar_w, bar_bottom),
                          accent, bar_w * 0.5f);
        dl->AddCircleFilled(ImVec2(bar_x + bar_w * 0.5f, bar_top), bar_w * 0.9f,
                            with_alpha(accent, 0.9f), 10);
    }

    const float ribbon_len = std::clamp((pmax.x - pmin.x) * 0.12f, 24.0f, 90.0f);
    const float ribbon_x = bar_x + bar_w + 6.0f;
    if (ribbon_x + 4.0f < pmax.x) {
        dl->AddRectFilled(ImVec2(ribbon_x, bar_top),
                          ImVec2(std::min(pmax.x - 4.0f, ribbon_x + ribbon_len), bar_top + 2.0f),
                          with_alpha(col(theme, ThemeColor::AccentSubtle), 0.75f), 1.0f);
    }

    if (title != nullptr && title[0] != '\0' && ImGui::GetFont() != nullptr) {
        const float tx = bar_x + bar_w + std::clamp(fs * 0.8f, 10.0f, 24.0f);
        const float ty = pmin.y + std::max(0.0f, (header_h - fs) * 0.5f);
        dl->AddText(ImGui::GetFont(), fs, ImVec2(tx, ty),
                    text_color(theme, element, ThemeColor::TextPrimary), title);
    }

    const float line_y = pmin.y + header_h;
    const float inset = px * 0.5f;
    dl->AddLine(ImVec2(pmin.x + inset, line_y), ImVec2(pmax.x - inset, line_y),
                with_alpha(border, 0.6f), 1.0f);
    dl->AddLine(ImVec2(pmin.x + inset, line_y),
                ImVec2(std::min(pmax.x - inset, pmin.x + inset + ribbon_len * 0.6f), line_y),
                with_alpha(accent, 0.8f), 2.0f);
}

void draw_menu_button_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                             const Theme& theme, const UiElement& element,
                             const char* label, const char* hint,
                             bool hovered, bool enabled) {
    if (dl == nullptr || !valid_rect(pmin, pmax)) return;
    draw_menu_button_body(dl, pmin, pmax, theme, element, label, hint, hovered, enabled);
}

void draw_slider_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                        const Theme& theme, const UiElement& element,
                        const char* label, float value, float min_value, float max_value,
                        bool hovered, bool enabled) {
    if (dl == nullptr || !valid_rect(pmin, pmax)) return;
    const float fs = font_size(element);
    const float px = pad_x(element);
    const float dim = enabled ? 1.0f : 0.45f;
    const SliderParts parts = slider_parts(pmin, pmax, element, label);
    const float x0 = parts.track_min.x;
    const float x1 = parts.track_max.x;
    if (x1 <= x0) return;

    const float track_h = parts.track_max.y - parts.track_min.y;
    const float track_r = track_h * 0.5f;
    dl->AddRectFilled(parts.track_min, parts.track_max,
                      with_alpha(col(theme, ThemeColor::BgInput), dim), track_r);
    dl->AddRect(parts.track_min, parts.track_max,
                with_alpha(border_color(theme, element), dim), track_r, 1.0f, 0);

    float t = 0.0f;
    if (finite(min_value) && finite(max_value) && finite(value) && max_value > min_value) {
        t = std::clamp((value - min_value) / (max_value - min_value), 0.0f, 1.0f);
    }
    const float thumb_x = x0 + (x1 - x0) * t;
    const ImU32 accent = with_alpha(
        col(theme, (hovered && enabled) ? ThemeColor::AccentHover : ThemeColor::AccentPrimary),
        dim);
    if (t > 0.0f) {
        dl->AddRectFilled(ImVec2(x0, parts.track_min.y + 1.0f),
                          ImVec2(thumb_x, parts.track_max.y - 1.0f), accent, track_r * 0.5f);
    }
    const float thumb_r = std::clamp(fs * 0.27f, 3.0f, 8.0f);
    const ImVec2 thumb(thumb_x, parts.line_y);
    dl->AddCircleFilled(thumb, thumb_r, with_alpha(col(theme, ThemeColor::BgRaised), dim), 12);
    dl->AddCircle(thumb, thumb_r, accent, 12, 1.5f);
    dl->AddCircleFilled(thumb, std::max(1.0f, thumb_r * 0.35f), accent, 8);

    if (parts.draw_label) {
        const ImU32 lc = enabled ? text_color(theme, element, ThemeColor::TextSecondary)
                                 : col(theme, ThemeColor::TextDisabled);
        dl->AddText(ImGui::GetFont(), fs, ImVec2(pmin.x + px, parts.line_y - fs * 0.5f),
                    with_alpha(lc, dim), label);
    }
    if (parts.value_reserve > 0.0f && finite(value)) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(value));
        const float tw = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.0f, buf).x;
        dl->AddText(ImGui::GetFont(), fs,
                    ImVec2(pmax.x - px - tw, parts.line_y - fs * 0.5f),
                    with_alpha(col(theme, ThemeColor::TextTertiary), dim), buf);
    }
}

void draw_toggle_visual(ImDrawList* dl, const ImVec2& pmin, const ImVec2& pmax,
                        const Theme& theme, const UiElement& element,
                        const char* label, bool value, bool hovered, bool enabled) {
    if (dl == nullptr || !valid_rect(pmin, pmax)) return;
    const float fs = font_size(element);
    const float px = pad_x(element);
    const float dim = enabled ? 1.0f : 0.45f;
    const float pill_h = std::clamp(fs * 1.05f, 12.0f,
                                    std::max(12.0f, (pmax.y - pmin.y) * 0.7f));
    const float pill_w = pill_h * 1.9f;
    const float cx = pmax.x - px - pill_w * 0.5f;
    const float cy = (pmin.y + pmax.y) * 0.5f;
    const ImVec2 pill_min(cx - pill_w * 0.5f, cy - pill_h * 0.5f);
    const ImVec2 pill_max(cx + pill_w * 0.5f, cy + pill_h * 0.5f);

    const ImU32 on = with_alpha(col(theme, value ? ThemeColor::AccentPrimary
                                                 : ThemeColor::BgInput), dim);
    dl->AddRectFilled(pill_min, pill_max, on, pill_h * 0.5f);
    dl->AddRect(pill_min, pill_max, with_alpha(border_color(theme, element), dim),
                pill_h * 0.5f, 1.0f, 0);

    const float thumb_r = pill_h * 0.34f;
    const ImVec2 thumb(value ? cx + pill_w * 0.25f : cx - pill_w * 0.25f, cy);
    dl->AddCircleFilled(thumb, thumb_r,
                        with_alpha(col(theme, value ? ThemeColor::TextOnAccent
                                                    : ThemeColor::TextSecondary), dim), 12);
    if (hovered && enabled) {
        dl->AddCircle(thumb, thumb_r + 1.5f,
                      with_alpha(col(theme, ThemeColor::BorderFocus), 0.9f), 12, 1.0f);
    }

    if (label != nullptr && label[0] != '\0' && pill_min.x - px * 0.5f > pmin.x + px) {
        const ImU32 lc = enabled ? text_color(theme, element, ThemeColor::TextPrimary)
                                 : col(theme, ThemeColor::TextDisabled);
        dl->AddText(ImGui::GetFont(), fs, ImVec2(pmin.x + px, cy - fs * 0.5f),
                    with_alpha(lc, dim), label);
    }
}

bool draw_menu_button(const Theme& theme, const UiElement& element,
                      const char* label, const char* hint, bool enabled, const ImVec2& size) {
    if (label == nullptr || label[0] == '\0' || !valid_size(size)) return false;
    const std::string id = control_id("menu_button", element, label);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    // 禁用项仍占位（保留布局与视觉），但不参与焦点/键盘导航。
    // 视觉的灰化继续由 _visual 的 enabled 参数负责，BeginDisabled 只管交互。
    if (!enabled) ImGui::BeginDisabled();
    ImGui::InvisibleButton(id.c_str(), size);
    const bool hovered = ImGui::IsItemHovered() && enabled;
    const bool pressed = ImGui::IsItemActivated() && enabled;
    if (!enabled) ImGui::EndDisabled();
    draw_menu_button_visual(ImGui::GetWindowDrawList(), pos,
                            ImVec2(pos.x + size.x, pos.y + size.y),
                            theme, element, label, hint, hovered, enabled);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}

bool draw_menu_slider(const Theme& theme, const UiElement& element,
                      const char* label, float* value, float min_value, float max_value,
                      bool enabled, const ImVec2& size) {
    if (value == nullptr || label == nullptr || label[0] == '\0' || !valid_size(size)) return false;
    if (!finite(min_value) || !finite(max_value) || max_value <= min_value) return false;
    // 手改存档/设置带进来的 NaN 在这里收敛，绝不把 NaN 写回去。
    if (!finite(*value)) *value = min_value;

    const std::string id = control_id("menu_slider", element, label);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 pmax(pos.x + size.x, pos.y + size.y);
    // 与按钮同理：禁用滑杆占位但不进焦点/键盘导航，视觉灰化仍由 visual 负责。
    if (!enabled) ImGui::BeginDisabled();
    ImGui::InvisibleButton(id.c_str(), size);
    const bool hovered = ImGui::IsItemHovered() && enabled;
    const bool activated = ImGui::IsItemActivated() && enabled;
    // IsItemActive 在鼠标移出控件后仍然为真，拖到行外也能继续改值。
    const bool dragging = ImGui::IsItemActive() && enabled;

    bool changed = false;
    if (dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const SliderParts parts = slider_parts(pos, pmax, element, label);
        const float x0 = parts.track_min.x;
        const float x1 = parts.track_max.x;
        if (x1 > x0) {
            const float mouse_x = ImGui::GetMousePos().x;
            const float t = std::clamp((mouse_x - x0) / (x1 - x0), 0.0f, 1.0f);
            const float next = min_value + t * (max_value - min_value);
            if (finite(next)) {
                changed = std::fabs(next - *value) > std::numeric_limits<float>::epsilon();
                *value = next;
            }
        }
    }
    if (!enabled) ImGui::EndDisabled();

    draw_slider_visual(ImGui::GetWindowDrawList(), pos, pmax, theme, element, label,
                       *value, min_value, max_value, hovered, enabled);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return changed || activated;
}

bool draw_menu_toggle(const Theme& theme, const UiElement& element,
                      const char* label, bool* value, bool enabled, const ImVec2& size) {
    if (value == nullptr || label == nullptr || label[0] == '\0' || !valid_size(size)) return false;
    const std::string id = control_id("menu_toggle", element, label);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    // 禁用开关占位但不进焦点/键盘导航；灰化依旧交给 visual 的 enabled 参数。
    if (!enabled) ImGui::BeginDisabled();
    ImGui::InvisibleButton(id.c_str(), size);
    const bool hovered = ImGui::IsItemHovered() && enabled;
    const bool clicked = ImGui::IsItemActivated() && enabled;
    if (!enabled) ImGui::EndDisabled();
    if (clicked) *value = !*value;

    draw_toggle_visual(ImGui::GetWindowDrawList(), pos,
                       ImVec2(pos.x + size.x, pos.y + size.y),
                       theme, element, label, *value, hovered, enabled);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return clicked;
}

// ---------------------------------------------------------------------------
// 既有 API（签名与行为保持不变）。
// ---------------------------------------------------------------------------

void push_window_style(const Theme& theme, float rounding) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, vec(theme, ThemeColor::BgPanel));
    ImGui::PushStyleColor(ImGuiCol_Border, vec(theme, ThemeColor::BorderStrong));
}

void pop_window_style() {
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(5);
}

void dim_backdrop(const Theme& theme, float alpha) {
    dim_backdrop(ImGui::GetBackgroundDrawList(), theme, alpha);
}

void dim_backdrop(ImDrawList* dl, const Theme& theme, float alpha) {
    if (dl == nullptr) dl = ImGui::GetBackgroundDrawList();
    const ImVec2 min = ImGui::GetMainViewport()->Pos;
    const ImVec2 max = ImVec2(min.x + ImGui::GetMainViewport()->Size.x,
                              min.y + ImGui::GetMainViewport()->Size.y);
    // 不再铺一层不透明 BgApp：那会让游戏画面完全消失，玩家失去"还在剧情里"的定位感。
    // 只压半透明暗色 + 极淡的强调色，既保证菜单文字可读，也透出背后的舞台。
    const ImU32 a = with_alpha(col(theme, ThemeColor::AccentPrimary), 0.05f);
    dl->AddRectFilled(min, max, a);
    const int dark = static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
    dl->AddRectFilled(min, max, IM_COL32(0, 0, 0, dark));
}

void section_title(const Theme& theme, const char* text) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(pos.x, pos.y + 2.0f), ImVec2(pos.x + 3.0f, pos.y + h - 2.0f),
                      col(theme, ThemeColor::AccentPrimary), 1.5f);
    ImGui::Dummy(ImVec2(10.0f, 0.0f));
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, vec(theme, ThemeColor::TextSecondary));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::Spacing();
}

bool menu_button(const Theme& theme, const char* label, const char* hint, float height) {
    if (label == nullptr || label[0] == '\0' || !finite(height) || height <= 0.0f) return false;
    const float width = ImGui::GetContentRegionAvail().x;
    if (!finite(width) || width <= 0.0f) return false;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(label, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool pressed = ImGui::IsItemActivated();

    // 默认 UiElement 的所有样式通道都走退化规则，外观与旧实现一致。
    const UiElement element;
    draw_menu_button_body(ImGui::GetWindowDrawList(), pos,
                          ImVec2(pos.x + width, pos.y + height),
                          theme, element, label, hint, hovered, true);

    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}

bool action_button(const Theme& theme, const char* label, bool primary, ImVec2 size) {
    const ImVec4 accent = vec(theme, ThemeColor::AccentPrimary);
    const ImVec4 accent_dim(accent.x * 0.82f, accent.y * 0.82f, accent.z * 0.82f, accent.w);

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_Button,
                          primary ? accent : vec(theme, ThemeColor::BgRaised));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          primary ? accent_dim : vec(theme, ThemeColor::BgHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, primary ? accent_dim
                                                        : vec(theme, ThemeColor::BgSelected));
    ImGui::PushStyleColor(ImGuiCol_Text,
                          primary ? vec(theme, ThemeColor::TextOnAccent)
                                  : vec(theme, ThemeColor::TextPrimary));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);
    return clicked;
}

void notice_text(const Theme& theme, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(theme, ThemeColor::TextTertiary));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

} // namespace gal::game::ui_kit
