#include "gal/ui/text_engine.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace gal::ui {
namespace {

// ---------------------------------------------------------------------------
// 局部 UTF-8 工具。
// 计划中 gal/util/string_util.h 由另一个模块提供，当前先在此文件内自带，
// 避免编译顺序依赖；待该头文件落地后可替换为共享实现。
// ---------------------------------------------------------------------------
constexpr std::size_t kNoGlyph = std::numeric_limits<std::size_t>::max();

struct Utf8Cp {
    std::size_t offset = 0;
    std::size_t length = 0;
};

// 取 offset 处一个码点的字节范围。遇到非法前导字节或被截断的序列时
// 按单字节处理，保证调用方永远向前推进、不会切半个汉字也不会越界。
bool next_utf8(const std::string& s, std::size_t offset, Utf8Cp* out) {
    if (offset >= s.size()) return false;
    const unsigned char lead = static_cast<unsigned char>(s[offset]);
    std::size_t len = 1;
    if (lead < 0x80) len = 1;
    else if ((lead & 0xE0) == 0xC0) len = 2;
    else if ((lead & 0xF0) == 0xE0) len = 3;
    else if ((lead & 0xF8) == 0xF0) len = 4;
    // 单独的续字节（0x80-0xBF）走默认 len=1，安全跳过。

    if (offset + len > s.size()) len = 1; // 截断序列：退化为单字节
    out->offset = offset;
    out->length = len;
    return true;
}

// CJK 禁则（简化）：这些标点不允许出现在行首 / 列首。
bool is_forbidden_head(const std::string& cp) {
    static const char* const kForbidden[] = {
        "、", "。", "，", "！", "？", "：", "；",
        "）", "」", "』", "】", "〉", "》", "…", "—", "・",
        ",", ".", "!", "?", ":", ";", ")"
    };
    for (const char* item : kForbidden) {
        if (cp == item) return true;
    }
    return false;
}

// 竖排时需要按日式惯例做 90° 旋转的标点。
// 「、」「。」横排时小圆圈落在字格左下，旋转 90°（顺时针）后转到右上，
// 这正是日式竖排的视觉惯例；各类括号在竖排里同样按 90° 旋转呈现。
// 返回 true 表示该字形需要整体旋转 90° 后绘制（用真实字形，而非小圆点近似）。
bool is_vertical_rotated_punct(const std::string& cp) {
    // 最高优先级：句号 / 顿号（高频，必须做对）
    if (cp == "、" || cp == "。") return true;
    // 成对括号 / 引号：竖排时统一旋转 90°
    static const char* const kBrackets[] = {
        "（", "）", "「", "」", "『", "』", "【", "】",
        "〔", "〕", "〖", "〗", "〈", "〉", "《", "》",
        "(", ")", "[", "]", "{", "}"
    };
    for (const char* item : kBrackets) {
        if (cp == item) return true;
    }
    return false;
}

// 竖排时需要画成竖向点列的省略号。
// 日式竖排惯例：省略号竖着堆叠成「两点一组」，竖向排 2-3 组（共 4-6 点），
// 点小而居中于字格纵向中线、组内密组间疏，而非横排的一行三点。
// 整字形旋转会得到横向三点（朝向错误），所以这里单独识别，走 Ellipsis 专用绘制。
bool is_vertical_ellipsis(const std::string& cp) {
    return cp == "…" || cp == "⋯"; // U+2026 省略号 / U+22EF 中点省略号
}

// 竖排时的破折号：日式竖排惯例是画一条居中的竖线（长度约等于一个字格高）。
// 若走整字形旋转，得到的竖线长度/居中取决于该字体「—」字形的实际墨迹宽度和
// 基线位置（很多字体里 em dash 并不占满字格、也不一定垂直居中），结果不稳定。
// 因此单独识别，走 Dash 专用绘制，直接画一条可控长度、居中的竖线。
bool is_vertical_dash(const std::string& cp) {
    return cp == "—" || cp == "―"; // U+2014 EM DASH / U+2015 HORIZONTAL BAR
}

// 连续的点字符（「.」「。」「·」「･」）可用于拼出「...」「。。。」形式的省略号。
// 竖排时把这样一段连续点识别成 Ellipsis，统一画成竖向点列，而不是逐个旋转。
bool is_dot_char(const std::string& cp) {
    return cp == "." || cp == "。" || cp == "·" || cp == "･" || cp == "．";
}

struct CpInfo {
    std::string bytes;
    std::size_t offset = 0;
    std::size_t length = 0;
    float advance = 0.0f;
};

} // namespace

TextEngine::VertPunct TextEngine::vertical_punct(const std::string& codepoint) {
    if (is_vertical_ellipsis(codepoint)) return VertPunct::Ellipsis;
    if (is_vertical_dash(codepoint)) return VertPunct::Dash;
    return is_vertical_rotated_punct(codepoint) ? VertPunct::Rotate : VertPunct::None;
}

bool TextEngine::layout(const std::string& text,
                        const std::vector<RubySpan>& rubies,
                        const TextLayoutOptions& options,
                        ImFont* font) {
    glyphs_.clear();
    extent_ = ImVec2(0.0f, 0.0f);
    visible_glyphs_ = 0;
    font_ = font;
    if (font == nullptr || options.font_size <= 0.0f) return false;

    options_ = options;
    if (options_.max_columns <= 0) options_.max_columns = 20;
    if (options_.line_spacing <= 0.0f) options_.line_spacing = 1.0f;
    if (options_.ruby_scale <= 0.0f) options_.ruby_scale = 0.5f;

    // 1) UTF-8 按码点切分，逐个测量字形宽度。
    std::vector<CpInfo> cps;
    std::size_t offset = 0;
    while (offset < text.size()) {
        Utf8Cp cp;
        if (!next_utf8(text, offset, &cp)) break;
        CpInfo info;
        info.offset = cp.offset;
        info.length = cp.length;
        info.bytes = text.substr(cp.offset, cp.length);
        info.advance = font->CalcTextSizeA(options_.font_size, 1e9f, 0.0f,
                                           info.bytes.c_str(),
                                           info.bytes.c_str() + info.bytes.size()).x;
        cps.push_back(std::move(info));
        offset = cp.offset + cp.length;
    }
    if (cps.empty()) {
        visible_glyphs_ = 0;
        return true;
    }

    // 2) 分行 + CJK 禁则：行首遇到禁则标点时，把上一行最后一个字一起拉到新行。
    const std::size_t per_line = static_cast<std::size_t>(options_.max_columns);
    std::vector<std::vector<std::size_t>> lines;
    lines.emplace_back();
    for (std::size_t i = 0; i < cps.size(); ++i) {
        if (lines.back().size() >= per_line) lines.emplace_back();
        if (lines.back().empty() && lines.size() > 1 && is_forbidden_head(cps[i].bytes)) {
            std::vector<std::size_t>& prev = lines[lines.size() - 2];
            if (!prev.empty()) {
                const std::size_t moved = prev.back();
                prev.pop_back();
                lines.back().push_back(moved);
            }
        }
        lines.back().push_back(i);
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    if (lines.empty()) {
        visible_glyphs_ = 0;
        return true;
    }

    // 3) 计算位置。竖排：列从右到左（x 递减），字自上而下（y 递增）；
    //    横排：字从左到右，行自上而下。
    glyphs_.resize(cps.size());
    std::vector<std::size_t> glyph_of_byte(text.size() + 1, kNoGlyph);
    std::size_t max_row = 0;
    const float cell = options_.font_size;
    const float line_pitch = cell * options_.line_spacing;

    for (std::size_t c = 0; c < lines.size(); ++c) {
        float advance_acc = 0.0f;
        max_row = std::max(max_row, lines[c].size());
        for (std::size_t r = 0; r < lines[c].size(); ++r) {
            const std::size_t idx = lines[c][r];
            Glyph& g = glyphs_[idx];
            const CpInfo& cp = cps[idx];
            g.utf8 = cp.bytes;
            g.advance = cp.advance;
            // 竖排标点：标记需要真实字形旋转 90° 的标点（横排永远 None，零回归）。
            g.vert_punct = options_.vertical
                               ? TextEngine::vertical_punct(cp.bytes)
                               : TextEngine::VertPunct::None;
            if (options_.vertical) {
                // 列号从左到右增长，用负号让第一列位于最右侧
                g.x = -static_cast<float>(c) * line_pitch;
                g.y = static_cast<float>(r) * cell;
            } else {
                g.x = advance_acc;
                g.y = static_cast<float>(c) * line_pitch;
                advance_acc += cp.advance;
            }
            for (std::size_t b = 0; b < cp.length; ++b) {
                glyph_of_byte[cp.offset + b] = idx;
            }
        }
    }

    // 3.5) 竖排省略号：把连续的点字符（「.」「。」「·」等）拼成的「...」「。。。」
    //      在竖排下识别成 Ellipsis，统一画成竖向点列。单独的「。」/「・」不受影响
    //      （「。」作为句号已走 Rotate，此处仅在竖排下把 3 个及以上的连续点归为一组）。
    //      横排（options_.vertical == false）完全跳过，零回归。
    if (options_.vertical) {
        for (const auto& line : lines) {
            std::size_t r = 0;
            while (r < line.size()) {
                if (is_dot_char(cps[line[r]].bytes)) {
                    std::size_t run_end = r;
                    while (run_end < line.size() &&
                           is_dot_char(cps[line[run_end]].bytes)) {
                        ++run_end;
                    }
                    if (run_end - r >= 3) {
                        for (std::size_t k = r; k < run_end; ++k) {
                            glyphs_[line[k]].vert_punct = VertPunct::Ellipsis;
                        }
                    }
                    r = run_end;
                } else {
                    ++r;
                }
            }
        }
    }

    // 4) Ruby 注音：把标注挂到覆盖范围内第一个字形，按整个 base 跨度居中。
    const float ruby_font_size = cell * options_.ruby_scale;
    for (const RubySpan& span : rubies) {
        if (span.ruby_text.empty()) continue;
        std::size_t first = kNoGlyph;
        std::size_t last = kNoGlyph;
        const std::size_t end = std::min(span.base_offset + span.base_length, text.size());
        for (std::size_t b = span.base_offset; b < end; ++b) {
            const std::size_t g = glyph_of_byte[b];
            if (g == kNoGlyph) continue;
            if (first == kNoGlyph) first = g;
            last = g;
        }
        if (first == kNoGlyph) continue;

        Glyph& anchor = glyphs_[first];
        const Glyph& tail = glyphs_[last];
        anchor.ruby_text = span.ruby_text;
        anchor.ruby_font_size = ruby_font_size;
        if (options_.vertical) {
            // 竖排 Ruby 在右侧，沿列方向按 base 跨度居中
            anchor.ruby_center = (anchor.y + tail.y + cell) * 0.5f;
        } else {
            // 横排 Ruby 在上方，按 base 跨度水平居中
            anchor.ruby_center = (anchor.x + tail.x + tail.advance) * 0.5f;
        }
    }

    // 5) 实际占用尺寸
    if (options_.vertical) {
        extent_ = ImVec2(static_cast<float>(lines.size()) * line_pitch,
                         static_cast<float>(max_row) * cell);
    } else {
        float max_width = 0.0f;
        for (const auto& line : lines) {
            float width = 0.0f;
            for (const std::size_t idx : line) width += cps[idx].advance;
            max_width = std::max(max_width, width);
        }
        extent_ = ImVec2(max_width, static_cast<float>(lines.size()) * line_pitch);
    }

    // 默认全部可见，逐字显示由 set_visible_glyphs 控制。
    visible_glyphs_ = glyphs_.size();
    return true;
}

void TextEngine::draw(ImDrawList* dl, ImVec2 origin, ImVec2 max_size, ImU32 color) {
    if (dl == nullptr || font_ == nullptr) return;
    const std::size_t n = std::min(visible_glyphs_, glyphs_.size());
    const float cell = options_.font_size;
    const float line_pitch = cell * options_.line_spacing;
    // 竖排第一列贴区域右侧，后续列向左推进；横排从左上角开始。
    const float base_x = options_.vertical ? origin.x + max_size.x - line_pitch : origin.x;
    const float base_y = origin.y;

    for (std::size_t i = 0; i < n; ++i) {
        const Glyph& g = glyphs_[i];
        float px = base_x + g.x;
        if (options_.vertical) {
            // 字中心对齐列中线
            px += (line_pitch - g.advance) * 0.5f;
        }
        const float py = base_y + g.y;

        if (g.vert_punct == TextEngine::VertPunct::Ellipsis) {
            // 竖排省略号「…」：日式竖排惯例是把省略号竖着堆叠成「两点一组」，
            // 竖向排 2-3 组（共 4-6 点），而非横排的一行三点。整字形旋转会得到
            // 横向三点（朝向错误），所以这里不画原字形，改用小圆点在字格内竖向排。
            // 这正是 shaping 库 vert 特性要做的事——把「…」替换成字体里专门的
            // 「竖排替代字形」（日式为两点一组的纵向点列）；我们没有 shaping 库，
            // 便用可控绘制精确逼近该竖排形态。
            // 几何要点（全部按 cell = font_size 比例给出，可静态核对，随字号缩放）：
            //   - 横向居中：用列宽 line_pitch（而非字体 advance / 墨迹）定位列中线，
            //     保证点列严格居中于字格纵向中线、不随字体度量漂移；
            //   - 纵向居中：整体关于字格中心线 py + cell*0.5 上下对称；
            //   - 两点一组：组内间距 (intra) 小于组间间距 (inter)，呈现日式「‥」节奏；
            //   - 3 组共 6 点，与单个「…」对应；连续「……」「。。。」走下方分组，不再叠加。
            const float dot_r    = cell * 0.065f;   // 点半径，随字号缩放
            const float intra    = cell * 0.05f;    // 组内两点中心距
            const float inter    = cell * 0.17f;    // 相邻组中心距（> intra，显出分组）
            const float cx       = px + line_pitch * 0.5f;   // 列中线（用 line_pitch 定位）
            const float cy       = py + cell * 0.5f;         // 字格纵向中心线
            // 组 k (k=0,1,2) 的中心相对 cy 的偏移：以中间组为中心、上下各差 inter。
            // 每组内两点相对组中心上下各 intra*0.5。
            for (int kgrp = 0; kgrp < 3; ++kgrp) {
                const float group_cy = cy + (static_cast<float>(kgrp) - 1.0f) * inter;
                for (int d = 0; d < 2; ++d) {
                    const float dy = group_cy + (static_cast<float>(d) - 0.5f) * intra;
                    dl->AddCircleFilled(ImVec2(cx, dy), dot_r, color, 12);
                }
            }
        } else if (g.vert_punct == TextEngine::VertPunct::Dash) {
            // 竖排破折号「—」：日式竖排惯例是一条占满字格高、居中于纵向中线的竖线。
            // 这同样是 shaping 库 vert 特性要做的事——把「—」替换成字体里专门的
            // 「竖排替代字形」（一条纵向贯穿字格的竖线）。不旋转整字形：旋转后竖线的
            // 长度/居中取决于该字体 em dash 字形的实际墨迹宽度和基线，很多字体里它
            // 不占满字格也不垂直居中，结果不稳定。这里直接画一条，几何全部按
            // cell（=font_size）比例给出，可静态核对：
            //   - 横向居中：cx 用列宽 line_pitch（而非字体 advance / 墨迹）定位列中线，
            //     严格居中于字格纵向中线、不随字体度量漂移；
            //   - 纵向：占满整个字格高（py 到 py+cell），这样连续的「――」首尾相接
            //     连成一条线，符合日式惯例；线端为圆帽并各内收半个线宽，
            //     保证视觉首尾正好落在字格边界、不显得出头；
            //   - 粗细：thickness 按 cell 比例取值，随字号缩放；
            //   - 长度、粗细均随 cell 等比缩放。
            const float thickness = cell * 0.085f;                 // 线宽，随字号缩放
            const float cap_inset = thickness * 0.5f;              // 圆帽内收，防出头
            const float cx = px + line_pitch * 0.5f;               // 列中线（用 line_pitch 定位）
            const float y0 = py + cap_inset;                       // 顶端（圆帽中心）
            const float y1 = py + cell - cap_inset;                // 底端（圆帽中心）
            dl->AddLine(ImVec2(cx, y0), ImVec2(cx, y1), color, thickness);
        } else if (g.vert_punct == TextEngine::VertPunct::Rotate) {
            // 竖排标点：先用真实字形正常绘制，再把刚写入的顶点绕自身中心旋转 90°（顺时针）。
            // 这样「、」「。」的小圆圈会转到字格右上，「「」」等括号也按日式竖排惯例转向，
            // 而不是画成一个小圆点近似。只旋转位置，保持 UV 不动，即等价于把字形贴图旋转 90° 采样。
            // 守卫：只有当本码点恰好产出标准 4 顶点 quad（v1 - v0 == 4）时才旋转。
            // 若顶点数不是 4（极端 fallback / 被 CPU 裁成部分 quad / 未来 ImGui 改内部实现），
            // 顶点布局不可靠，此时保持原样绘制、不旋转，避免用错误的中心把字形静默画歪。
            const int v0 = dl->VtxBuffer.Size;
            dl->AddText(font_, cell, ImVec2(px, py), color,
                        g.utf8.c_str(), g.utf8.c_str() + g.utf8.size());
            const int v1 = dl->VtxBuffer.Size;
            if (v1 - v0 == 4) {
                // 旋转中心取 4 个顶点位置的均值（即 quad 外接框中心），对顶点排列顺序不敏感，
                // 不再依赖「v0/v0+1/v0+2 固定排列」的脆弱假设。
                float sum_x = 0.0f, sum_y = 0.0f;
                for (int v = v0; v < v1; ++v) {
                    sum_x += dl->VtxBuffer[v].pos.x;
                    sum_y += dl->VtxBuffer[v].pos.y;
                }
                const float cx = sum_x * 0.25f;
                const float cy = sum_y * 0.25f;
                for (int v = v0; v < v1; ++v) {
                    const ImVec2 p = dl->VtxBuffer[v].pos;
                    dl->VtxBuffer[v].pos.x = cx + (p.y - cy);
                    dl->VtxBuffer[v].pos.y = cy - (p.x - cx);
                }
            }
        } else {
            dl->AddText(font_, cell, ImVec2(px, py), color,
                        g.utf8.c_str(), g.utf8.c_str() + g.utf8.size());
        }

        if (!g.ruby_text.empty()) {
            const ImVec2 ruby_size = font_->CalcTextSizeA(
                g.ruby_font_size, 1e9f, 0.0f,
                g.ruby_text.c_str(), g.ruby_text.c_str() + g.ruby_text.size());
            if (options_.vertical) {
                const float rx = px + g.advance + cell * 0.05f;
                const float ry = base_y + g.ruby_center - ruby_size.y * 0.5f;
                dl->AddText(font_, g.ruby_font_size, ImVec2(rx, ry), color,
                            g.ruby_text.c_str(), g.ruby_text.c_str() + g.ruby_text.size());
            } else {
                const float rx = base_x + g.ruby_center - ruby_size.x * 0.5f;
                const float ry = py - g.ruby_font_size;
                dl->AddText(font_, g.ruby_font_size, ImVec2(rx, ry), color,
                            g.ruby_text.c_str(), g.ruby_text.c_str() + g.ruby_text.size());
            }
        }
    }
}

void TextEngine::set_visible_glyphs(std::size_t n) {
    visible_glyphs_ = std::min(n, glyphs_.size());
}

} // namespace gal::ui
