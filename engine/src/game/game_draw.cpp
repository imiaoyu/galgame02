#include "gal/game/game_draw.h"

#include "gal/util/color_util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gal::game::draw {

namespace {

constexpr float kPi = 3.14159265358979323846f;

} // namespace

ImU32 theme_col(const gal::ui::Theme& theme, gal::ui::ThemeColor token, int alpha) {
    return (gal::util::theme_to_imcol32(theme.color(token)) & 0x00FFFFFFu)
           | (static_cast<ImU32>(alpha) << 24);
}

ImU32 with_alpha(ImU32 color, int alpha) {
    const int a = std::clamp(alpha, 0, 255);
    return (color & 0x00FFFFFFu) | (static_cast<ImU32>(a) << 24);
}

ImU32 fade(ImU32 color, float factor) {
    const float a = static_cast<float>((color >> 24) & 0xFFu) * factor;
    return with_alpha(color, static_cast<int>(a + 0.5f));
}

ImU32 scaled_rgb(ImU32 color, float factor) {
    const auto ch = [factor](ImU32 v) {
        const float f = static_cast<float>(v) * factor;
        return static_cast<ImU32>(std::clamp(f, 0.0f, 255.0f));
    };
    const ImU32 r = ch(color & 0xFFu);
    const ImU32 g = ch((color >> 8) & 0xFFu);
    const ImU32 b = ch((color >> 16) & 0xFFu);
    return (color & 0xFF000000u) | (b << 16) | (g << 8) | r;
}

std::size_t utf8_char_bytes(unsigned char lead) {
    if (lead < 0x80u) return 1;
    if ((lead & 0xE0u) == 0xC0u) return 2;
    if ((lead & 0xF0u) == 0xE0u) return 3;
    if ((lead & 0xF8u) == 0xF0u) return 4;
    return 1; // 非法前导字节按单字节推进，避免死循环
}

float text_width(ImFont* font, float size, std::string_view text) {
    if (font == nullptr || text.empty()) return 0.0f;
    return font->CalcTextSizeA(size, 1.0e9f, 0.0f, text.data(), text.data() + text.size()).x;
}

// 8 方向偏移表：描边用。比 4 方向更圆润，代价是多几次 AddText（仅作者开启时才走）。
constexpr float kOutlineDirs[8][2] = {
    {-1.0f, -1.0f}, {0.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 0.0f},
    {1.0f, 0.0f},   {-1.0f, 1.0f}, {0.0f, 1.0f},  {1.0f, 1.0f},
};

void add_text_fx(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 color,
                 std::string_view text, const TextFx& fx) {
    if (dl == nullptr || font == nullptr || text.empty()) return;
    const char* begin = text.data();
    const char* end = begin + text.size();

    // 1) 描边层：8 方向各偏移 outline_px，用专用色或正文色。先画，保证被正文盖住。
    if (fx.outline_px > 0.0f) {
        const ImU32 outline_col = fx.outline_rgba != 0x00000000u ? fx.outline_rgba : color;
        for (const auto& dir : kOutlineDirs) {
            dl->AddText(font, size,
                        ImVec2(pos.x + dir[0] * fx.outline_px, pos.y + dir[1] * fx.outline_px),
                        outline_col, begin, end);
        }
    }
    // 2) 阴影层：向右下偏移 shadow_px。作者没指定颜色时用半透明黑。
    if (fx.shadow_px > 0.0f) {
        const ImU32 shadow_col =
            fx.shadow_rgba != 0x00000000u ? fx.shadow_rgba : IM_COL32(0, 0, 0, 150);
        dl->AddText(font, size, ImVec2(pos.x + fx.shadow_px, pos.y + fx.shadow_px), shadow_col,
                    begin, end);
    }
    // 3) 正文。
    dl->AddText(font, size, pos, color, begin, end);
}

void add_text(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 color,
              std::string_view text, const TextFx& fx) {
    // fx 无效果时直接 AddText，与改动前的单次绘制完全等价（零回归、无额外开销）。
    if (dl == nullptr || font == nullptr || text.empty()) return;
    if (!fx.has_effect()) {
        dl->AddText(font, size, pos, color, text.data(), text.data() + text.size());
        return;
    }
    add_text_fx(dl, font, size, pos, color, text, fx);
}

std::size_t fitting_bytes(ImFont* font, float size, std::string_view text, float max_width) {
    if (font == nullptr || max_width <= 0.0f) return 0;
    float used = 0.0f;
    std::size_t i = 0;
    while (i < text.size()) {
        const std::size_t n = utf8_char_bytes(static_cast<unsigned char>(text[i]));
        const std::size_t take = std::min(n, text.size() - i);
        const float w = text_width(font, size, text.substr(i, take));
        if (used + w > max_width) break;
        used += w;
        i += take;
    }
    return i;
}

std::string ellipsize(ImFont* font, float size, std::string_view text, float max_width) {
    if (text.empty() || max_width <= 0.0f) return {};
    if (text_width(font, size, text) <= max_width) return std::string(text);
    const float ellipsis_w = text_width(font, size, "…");
    if (max_width <= ellipsis_w) return {};
    const std::size_t n = fitting_bytes(font, size, text, max_width - ellipsis_w);
    return std::string(text.substr(0, n)) + "…";
}

void split_two_lines(ImFont* font, float size, std::string_view text, float max_width,
                     std::string* line1, std::string* line2) {
    line1->clear();
    line2->clear();
    if (text.empty() || max_width <= 0.0f) return;
    std::string clean;
    clean.reserve(text.size());
    for (const char c : text) clean.push_back(c == '\n' || c == '\r' ? ' ' : c);
    if (text_width(font, size, clean) <= max_width) {
        *line1 = std::move(clean);
        return;
    }
    const std::size_t n = fitting_bytes(font, size, clean, max_width);
    *line1 = clean.substr(0, n);
    std::string rest = clean.substr(n);
    while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());
    *line2 = ellipsize(font, size, rest, max_width);
}

float draw_spaced_text(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 color,
                       std::string_view text, float spacing, const TextFx& fx) {
    float x = pos.x;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t n = utf8_char_bytes(static_cast<unsigned char>(text[i]));
        const std::size_t take = std::min(n, text.size() - i);
        const std::string_view ch = text.substr(i, take);
        add_text(dl, font, size, ImVec2(x, pos.y), color, ch, fx);
        x += text_width(font, size, ch) + spacing;
        i += take;
    }
    return std::max(0.0f, x - pos.x - spacing);
}

float measure_spaced_text(ImFont* font, float size, std::string_view text, float spacing) {
    if (spacing <= 0.0f && text.empty()) return 0.0f;
    float width = 0.0f;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t n = utf8_char_bytes(static_cast<unsigned char>(text[i]));
        const std::size_t take = std::min(n, text.size() - i);
        width += text_width(font, size, text.substr(i, take)) + spacing;
        i += take;
    }
    // 与 draw_spaced_text 的返回值同口径：最后一个字后面不补间距。
    return std::max(0.0f, width - spacing);
}

void butterfly(ImDrawList* dl, ImVec2 center, float size, ImU32 color, bool flip) {
    if (dl == nullptr || size <= 1.0f) return;
    const float lw = std::max(1.0f, size * 0.05f);
    // 翅内填充跟随传入颜色的 alpha 比例（选项淡入时 progress=0 不能残留翅斑，
    // 悬停提亮也要一起生效）。22% 是"薄纱"感的经验值。
    const int in_alpha = static_cast<int>((color >> IM_COL32_A_SHIFT) & 0xFF);
    const ImU32 soft = with_alpha(color, std::clamp(static_cast<int>(in_alpha * 0.22f), 0, 80));
    for (int side = -1; side <= 1; side += 2) {
        const float sx = static_cast<float>(side);
        // 上翅：向外上方斜展，横向偏长（蝴蝶停歇时的上翅形态）。
        const ImVec2 up(center.x + sx * size * 0.50f, center.y - size * 0.36f);
        dl->AddEllipse(up, ImVec2(size * 0.50f, size * 0.30f), color, sx * -0.85f, 20, lw);
        dl->AddEllipseFilled(up, ImVec2(size * 0.50f, size * 0.30f), soft, sx * -0.85f, 20);
        // 下翅：更小、更圆，向外下方。
        const ImVec2 down(center.x + sx * size * 0.38f, center.y + size * 0.34f);
        dl->AddEllipse(down, ImVec2(size * 0.34f, size * 0.26f), color, sx * 0.75f, 18, lw);
        dl->AddEllipseFilled(down, ImVec2(size * 0.34f, size * 0.26f), soft, sx * 0.75f, 18);
    }

    // 身体 + 头 + 两根触角（触角朝 flip 的反方向偏，避免两端完全一样）。
    const float lean = flip ? -1.0f : 1.0f;
    dl->AddLine(ImVec2(center.x, center.y - size * 0.42f),
                ImVec2(center.x, center.y + size * 0.50f), color, lw);
    dl->AddCircleFilled(ImVec2(center.x, center.y - size * 0.50f),
                        std::max(0.8f, size * 0.075f), color, 10);
    for (int s2 = -1; s2 <= 1; s2 += 2) {
        dl->AddBezierCubic(ImVec2(center.x, center.y - size * 0.56f),
                           ImVec2(center.x + s2 * size * lean * 0.16f, center.y - size * 0.85f),
                           ImVec2(center.x + s2 * size * lean * 0.30f, center.y - size * 0.92f),
                           ImVec2(center.x + s2 * size * lean * 0.40f, center.y - size * 0.86f),
                           color, std::max(1.0f, lw * 0.8f));
    }
}

void page_icon(ImDrawList* dl, int kind, const ImVec2& c, float s, ImU32 color,
               float thickness) {
    if (dl == nullptr || s <= 0.5f) return;
    const float h = s * 0.5f;
    switch (kind) {
        case 0: // 存档：软盘
            dl->AddRect(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), color, 2.0f, 0,
                        thickness);
            dl->AddRectFilled(ImVec2(c.x - h * 0.45f, c.y - h * 0.78f),
                              ImVec2(c.x + h * 0.45f, c.y - h * 0.05f), color, 1.0f);
            dl->AddRect(ImVec2(c.x - h * 0.55f, c.y + h * 0.12f),
                        ImVec2(c.x + h * 0.55f, c.y + h * 0.8f), color, 1.0f, 0,
                        thickness * 0.8f);
            break;
        case 1: // 读档：托盘 + 下箭头
            dl->AddLine(ImVec2(c.x - h, c.y + h * 0.2f), ImVec2(c.x - h, c.y + h * 0.8f),
                        color, thickness);
            dl->AddLine(ImVec2(c.x - h, c.y + h * 0.8f), ImVec2(c.x + h, c.y + h * 0.8f),
                        color, thickness);
            dl->AddLine(ImVec2(c.x + h, c.y + h * 0.8f), ImVec2(c.x + h, c.y + h * 0.2f),
                        color, thickness);
            dl->AddLine(ImVec2(c.x, c.y - h * 0.8f), ImVec2(c.x, c.y + h * 0.2f), color,
                        thickness);
            dl->AddTriangleFilled(ImVec2(c.x - h * 0.34f, c.y + h * 0.08f),
                                  ImVec2(c.x + h * 0.34f, c.y + h * 0.08f),
                                  ImVec2(c.x, c.y + h * 0.55f), color);
            break;
        case 2: // 设置：齿轮
            dl->AddCircle(c, h * 0.52f, color, 16, thickness);
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * kPi / 4.0f;
                dl->AddLine(ImVec2(c.x + std::cos(a) * h * 0.62f, c.y + std::sin(a) * h * 0.62f),
                            ImVec2(c.x + std::cos(a) * h * 0.95f, c.y + std::sin(a) * h * 0.95f),
                            color, thickness);
            }
            break;
        case 3: // 记录：声波柱
            for (int i = 0; i < 4; ++i) {
                const float bx = c.x - h * 0.66f + static_cast<float>(i) * h * 0.44f;
                const float bh = h * (0.32f + 0.22f * static_cast<float>(i % 2));
                dl->AddRectFilled(ImVec2(bx, c.y - bh), ImVec2(bx + h * 0.22f, c.y + bh), color,
                                  1.0f);
            }
            break;
        case 4: // 标题：显示器
            dl->AddRect(ImVec2(c.x - h, c.y - h * 0.72f), ImVec2(c.x + h, c.y + h * 0.35f),
                        color, 2.0f, 0, thickness);
            dl->AddLine(ImVec2(c.x, c.y + h * 0.35f), ImVec2(c.x, c.y + h * 0.65f), color,
                        thickness);
            dl->AddLine(ImVec2(c.x - h * 0.5f, c.y + h * 0.65f),
                        ImVec2(c.x + h * 0.5f, c.y + h * 0.65f), color, thickness);
            break;
        case 5: // 退出：电源
            dl->AddCircle(ImVec2(c.x, c.y + h * 0.1f), h * 0.62f, color, 20, thickness);
            dl->AddLine(ImVec2(c.x, c.y - h * 0.75f), ImVec2(c.x, c.y - h * 0.1f), color,
                        thickness);
            break;
        default: // 返回：左箭头
            dl->AddLine(ImVec2(c.x + h * 0.7f, c.y), ImVec2(c.x - h * 0.8f, c.y), color,
                        thickness);
            dl->AddLine(ImVec2(c.x - h * 0.8f, c.y), ImVec2(c.x - h * 0.18f, c.y - h * 0.55f),
                        color, thickness);
            dl->AddLine(ImVec2(c.x - h * 0.8f, c.y), ImVec2(c.x - h * 0.18f, c.y + h * 0.55f),
                        color, thickness);
            break;
    }
}

void draw_waves(ImDrawList* dl, const ImVec2& view, float header_h, float pad_x, ImU32 color) {
    if (dl == nullptr) return;
    const int rows = 9;
    for (int r = 0; r < rows; ++r) {
        const float base =
            header_h + (view.y - header_h) * (static_cast<float>(r) + 0.5f) / rows;
        const float amp = view.y * 0.005f;
        ImVec2 prev(pad_x * 0.4f, base);
        for (int i = 1; i <= 24; ++i) {
            const float t = static_cast<float>(i) / 24.0f;
            const ImVec2 cur(pad_x * 0.4f + (view.x - pad_x * 0.8f) * t,
                             base + std::sin(t * 9.4248f + static_cast<float>(r) * 0.8f) * amp);
            dl->AddLine(prev, cur, color, 1.0f);
            prev = cur;
        }
    }
}

} // namespace gal::game::draw
