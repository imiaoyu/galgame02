#pragma once

// ---------------------------------------------------------------------------
// 文本排版引擎：Galgame 对话框的核心排版能力。
//
//   - 用 ImGui DrawList 绘制，与 RuntimeStage 同栈，不引入 Skia / HarfBuzz
//   - 支持横排与竖排（从右到左列、字自上而下）、Ruby 注音、CJK 禁则简化
//   - UTF-8 按码点遍历，绝不切半个汉字
//
// 实现深度说明：这是 v0.1 简化实现。竖排标点（、。及各类括号）按日式惯例
// 对真实字形做 90° 旋转后绘制；Ruby 用逐字绘制居中对齐。生产版应接 SkParagraph
// 或 HarfBuzz 做真实 shaping / 竖排替换字形（vert 特性）/ 复杂禁则。
// ---------------------------------------------------------------------------

#include <cstddef>
#include <string>
#include <vector>

#include "imgui.h"

namespace gal::ui {

struct TextLayoutOptions {
    bool vertical = false;          // true=竖排（从右到左列，字自上而下）
    float font_size = 24.0f;
    float line_spacing = 1.4f;      // 行距倍数：竖排为列间距，横排为行间距
    float ruby_scale = 0.5f;        // Ruby 注音相对正文字号
    int max_columns = 20;           // 竖排每列最大字数（横排沿用为每行最大字数），超出换列
};

struct RubySpan {
    std::size_t base_offset = 0;    // 正文中的字节偏移（UTF-8）
    std::size_t base_length = 0;    // 正文字符的字节长度
    std::string ruby_text;          // 注音文本
};

// 竖排/横排文本布局器：输入 UTF-8 文本 + Ruby 标注，输出可绘制的 glyph 位置。
class TextEngine {
public:
    // 竖排标点处理方式：
    //   None     = 照常绘制；
    //   Rotate   = 整字形旋转 90°（句号/顿号/括号/引号，日式竖排惯例）；
    //   Ellipsis = 省略号「…」，竖排时画成竖向点列：两点一组、竖向 3 组共 6 点
    //              （日式「‥」节奏；不旋转整字形，否则会得到横向三点、朝向错误）。
    //   Dash     = 破折号「—」，竖排时画成一条占满字格高、居中于纵向中线的竖线
    //              （不旋转整字形，因为旋转后竖线长度/居中依赖字体字形墨迹，结果不稳定）。
    enum class VertPunct { None = 0, Rotate = 1, Ellipsis = 2, Dash = 3 };

    // 纯逻辑判定（不依赖字体/绘制）：该码点在竖排下应如何特殊处理。
    // 横排永远返回 None，保证横排零回归。
    static VertPunct vertical_punct(const std::string& codepoint);

    // 计算布局。font 为空或字号非法时返回 false。
    bool layout(const std::string& text,
                const std::vector<RubySpan>& rubies,
                const TextLayoutOptions& options,
                ImFont* font);

    // 绘制到 DrawList。origin 是文本区域左上角，max_size 是区域尺寸。
    // 竖排时第一列贴在区域右侧，后续列向左推进。
    void draw(ImDrawList* dl, ImVec2 origin, ImVec2 max_size, ImU32 color);

    // 查询
    std::size_t glyph_count() const { return glyphs_.size(); }
    ImVec2 text_extent() const { return extent_; } // 布局实际占用宽高

    // 逐字显示：只绘制前 n 个字形（按码点计，UTF-8 安全）。n 超过总数时截断。
    void set_visible_glyphs(std::size_t n);

    // 查询第 i 个字形在竖排下的标点处理方式（越界返回 None）。供纯逻辑测试用。
    VertPunct glyph_vertical_punct(std::size_t i) const {
        return i < glyphs_.size() ? glyphs_[i].vert_punct : VertPunct::None;
    }

    // 该字形是否应画成竖向点列（省略号「…」或连续的「...」「。。。」）。
    // 竖排惯例：省略号竖着堆叠成点列，而非横排的一行三点。
    bool glyph_is_vertical_ellipsis(std::size_t i) const {
        return i < glyphs_.size() && glyphs_[i].vert_punct == VertPunct::Ellipsis;
    }

private:
    struct Glyph {
        std::string utf8;           // 单个码点的 UTF-8 字节
        float x = 0.0f;             // 相对列/行基准线的偏移
        float y = 0.0f;
        float advance = 0.0f;       // 该码点测量宽度（像素）
        VertPunct vert_punct = VertPunct::None; // 竖排标点处理：Rotate=旋转/Dash=竖线/Ellipsis=点列
        std::string ruby_text;      // 非空表示该字带 Ruby
        float ruby_font_size = 0.0f;
        float ruby_center = 0.0f;   // Ruby 居中位置：竖排=y，横排=x
    };

    std::vector<Glyph> glyphs_;
    TextLayoutOptions options_;
    ImFont* font_ = nullptr;
    ImVec2 extent_{0.0f, 0.0f};
    std::size_t visible_glyphs_ = 0;
};

} // namespace gal::ui
