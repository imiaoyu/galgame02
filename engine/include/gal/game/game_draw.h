#pragma once

// ---------------------------------------------------------------------------
// 运行时共享绘制原语。
//
// 这些函数原先散落在两个文件里各写一份：
//   runtime_stage.cpp —— 蝴蝶、alpha 派生
//   save_overlay.cpp  —— 文本测量/截断、间距字、菜单图标、波浪纹理
// 全屏页（存档/记录/设置/回看）与舞台都要用，复制第三份只是时间问题，
// 所以统一收到这里。只放"画什么"，不放"画在哪"——布局仍由各自模块决定。
// ---------------------------------------------------------------------------

#include "gal/ui/theme.h"

#include "imgui.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace gal::game::draw {

// 主题 token -> ImU32；alpha 覆盖 token 自带的 alpha（不乘，直接替换）。
ImU32 theme_col(const gal::ui::Theme& theme, gal::ui::ThemeColor token, int alpha = 255);
ImU32 with_alpha(ImU32 color, int alpha);
ImU32 fade(ImU32 color, float factor);
ImU32 scaled_rgb(ImU32 color, float factor);

// ---------------------------------------------------------------------------
// 品牌强调青色（标题带 / 页签高亮 / 结局徽标 / 回看头像圈等全屏页统一用的品牌色）。
// 参考图采样 #00ADBE。以前 RGB 字面量在各全屏页各写一遍，改品牌色要改多处易漏，
// 这里只固定 RGB，alpha 由各调用处按需指定——一个函数覆盖所有透明度，不为每个
// alpha 加重载。constexpr 保证与原字面量算出完全相同的像素值（视觉零变化）。
// ---------------------------------------------------------------------------
constexpr std::uint32_t kBrandCyanR = 0;
constexpr std::uint32_t kBrandCyanG = 173;
constexpr std::uint32_t kBrandCyanB = 190;
constexpr ImU32 brand_cyan(std::uint32_t alpha) {
    return IM_COL32(kBrandCyanR, kBrandCyanG, kBrandCyanB, static_cast<int>(alpha));
}

// UTF-8 安全的文本工具：所有截断都按码点推进，绝不切在续字节中间。
std::size_t utf8_char_bytes(unsigned char lead);
float text_width(ImFont* font, float size, std::string_view text);

// ---------------------------------------------------------------------------
// 文字描边 / 阴影效果。默认全 0 = 只画正文，与改动前完全一致（零回归）。
// 作者在 UiStyle 里调大 outline/shadow 时，由 runtime_stage 换算成这里的像素量。
// ---------------------------------------------------------------------------
struct TextFx {
    float outline_px = 0.0f;         // 描边宽度（已按舞台缩放的像素），0 = 无
    float shadow_px = 0.0f;          // 阴影偏移（已按舞台缩放的像素），0 = 无
    std::uint32_t shadow_rgba = 0x00000000u; // 0 = 用内置半透明黑
    std::uint32_t outline_rgba = 0x00000000u; // 0 = 用正文色做同色描边
    bool has_effect() const { return outline_px > 0.0f || shadow_px > 0.0f; }
};

// 带 描边/阴影 的文本绘制：先按 8 方向偏移画描边层，再画阴影层，最后画正文。
// 顺序保证正文压在特效之上。fx 无效果时等价于普通 AddText。
void add_text_fx(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 color,
                 std::string_view text, const TextFx& fx);

void add_text(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 color,
              std::string_view text, const TextFx& fx = {});
std::size_t fitting_bytes(ImFont* font, float size, std::string_view text, float max_width);
std::string ellipsize(ImFont* font, float size, std::string_view text, float max_width);
void split_two_lines(ImFont* font, float size, std::string_view text, float max_width,
                     std::string* line1, std::string* line2);
// 逐字加字距绘制（参考图的标题字距很开）；返回整段实际宽度。
// 逐字走 add_text，因此描边/阴影会作用到每个字上。
float draw_spaced_text(ImDrawList* dl, ImFont* font, float size, const ImVec2& pos, ImU32 color,
                       std::string_view text, float spacing, const TextFx& fx = {});

// 只测量、不绘制：与 draw_spaced_text 逐字同口径（含末尾不补间距）。
// 用于标题/菜单先算宽度再居中——不能拿 strlen(text)*spacing 估算，
// UTF-8 里一个汉字占 3 字节，按字节加间距会把中文标题整体推偏。
float measure_spaced_text(ImFont* font, float size, std::string_view text, float spacing);

// 蝴蝶：四翅（上大下小）+ 细身体 + 触角。姓名条引导线末端、选项绶带两端、
// 推进提示、记录页顶饰都用它，保证是同一种"笔触"。
void butterfly(ImDrawList* dl, ImVec2 center, float size, ImU32 color, bool flip);

// 全屏页底栏的 7 个图标（0 存档 1 读档 2 设置 3 记录 4 标题 5 退出 6 返回）。
void page_icon(ImDrawList* dl, int kind, const ImVec2& center, float size, ImU32 color,
               float thickness);

// 页面背景的水波纹装饰：横向细线，用来把"纯色底"变成"水面"。
void draw_waves(ImDrawList* dl, const ImVec2& view, float header_h, float pad_x, ImU32 color);

} // namespace gal::game::draw
