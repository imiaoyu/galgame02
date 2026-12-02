#include "gal/game/runtime_stage.h"

#include "gal/game/game_draw.h"

#include "gal/util/color_util.h"

// 转场需要在 CPU 侧拿到旧/新背景的像素做混合：用 glGetTexImage 回读背景 GL 纹理。
// 仅声明 gl* 原型，与 texture_manager.cpp 同一份头；本 TU 不含 ImGui 的 GL backend，
// 不会与其内部的 GL loader 宏冲突。
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

namespace gal::game {
namespace {

constexpr float kStageAspect = 16.0f / 9.0f;
constexpr float kMinStageHeight = 240.0f;

// ---------------------------------------------------------------------------
// 场景转场默认参数（背景切换时触发，编辑器预览与播放器共用）。
//   - 类型/时长先做成常量，后续要做 UI 可配再从外部注入，不在渲染层放可变状态。
//   - 工作分辨率上限：整屏 CPU 逐像素混合有成本，把混合/回读都限制在这个宽度内，
//     转场结束后立刻回到普通 GPU 绘制路径，稳态零开销。640 宽（16:9 约 640x360）经
//     离线实测溶解单帧约 5ms，叠加 ~0.9MB 上传，稳在 16.6ms 帧预算内；转场那几百毫秒
//     里轻微放大模糊肉眼基本看不出，换来的是不掉帧。
// ---------------------------------------------------------------------------
constexpr gal::ui::TransitionType kSceneTransitionType = gal::ui::TransitionType::Dissolve;
constexpr float kSceneTransitionSeconds = 0.8f;
constexpr int kSceneTransitionMaxWorkWidth = 640;

// ---------------------------------------------------------------------------
// Summer Pockets 参考截图实测色值（1920×1080 采样）。
//
// 这些是「像素采样」结果而非主题推导值：截图里选项条带与对白投影并不跟着
// 主题色走，所以集中在这里，方便日后按新截图替换；其余颜色仍从 UiStyle /
// Theme 解析。alpha 已按截图实际不透明度换算（0.62 -> 158/255 等）。
// ---------------------------------------------------------------------------
constexpr ImU32 kChoiceTopColor = IM_COL32(150, 225, 245, 158);   // 顶部 rgba(...,0.62)
constexpr ImU32 kChoiceMidColor = IM_COL32(70, 150, 210, 128);    // 中部 rgba(...,0.50)
constexpr ImU32 kChoiceBottomColor = IM_COL32(40, 110, 180, 140); // 底部 rgba(...,0.55)
constexpr ImU32 kChoiceEdgeTopColor = IM_COL32(190, 245, 255, 140);    // 顶 1px 亮边 0.55
constexpr ImU32 kChoiceEdgeBottomColor = IM_COL32(20, 60, 110, 115);   // 底 1px 暗边 0.45
constexpr ImU32 kChoiceButterflyColor = IM_COL32(210, 240, 255, 217);  // 两侧蝴蝶 0.85
constexpr ImU32 kDialogueShadowFar = IM_COL32(0, 0, 0, 70);   // +(0,2) 柔和投影
constexpr ImU32 kDialogueShadowNear = IM_COL32(0, 0, 0, 45);  // ±1/0,1 三层淡投影
// 1080 参考像素 -> 当前舞台像素的换算系数（装饰性 1.6px/4.5px 等尺寸用）。
inline float ref_px(float stage_height, float px_at_1080) {
    return px_at_1080 * (stage_height / 1080.0f);
}

// UiStyle 里的描边/阴影是 720p 基准像素，这里按舞台高度换算成实际像素，
// 供 add_text_fx 使用。默认（两值都 0）has_effect()==false，各调用点走原有路径。
inline draw::TextFx text_fx_from_style(const gal::ui::UiStyle& style, float stage_h) {
    draw::TextFx fx;
    fx.outline_px = gal::ui::stage_scale(style.text_outline_px, stage_h);
    fx.shadow_px = gal::ui::stage_scale(style.text_shadow_px, stage_h);
    fx.shadow_rgba = style.text_shadow_rgba;
    return fx;
}

// ---------------------------------------------------------------------------
// UTF-8 工具：所有截断都按「码点边界」进行，绝不切在续字节中间。
// UTF-8 续字节形如 10xxxxxx，即 0x80 ~ 0xBF；前导字节及 ASCII 均不在此范围。
// ---------------------------------------------------------------------------

inline bool is_utf8_continuation(unsigned char c) {
    return (c & 0xC0) == 0x80; // 0x80 - 0xBF
}

// 统计 UTF-8 码点个数（非法孤立续字节按一个字符计，保证循环必然推进）。
std::size_t utf8_char_count(const std::string& text) {
    std::size_t count = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        ++i; // 消费一个前导字节
        while (i < text.size() && is_utf8_continuation(static_cast<unsigned char>(text[i]))) {
            ++i; // 跳过它的 0x80-0xBF 续字节（2/3/4 字节序列通吃）
        }
        ++count;
    }
    return count;
}

// 返回显示前 chars 个码点对应的字节偏移，一定是字符边界。
std::size_t utf8_byte_offset(const std::string& text, std::size_t chars) {
    if (chars == 0) {
        return 0;
    }
    std::size_t i = 0;
    std::size_t count = 0;
    while (i < text.size() && count < chars) {
        ++i;
        while (i < text.size() && is_utf8_continuation(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        ++count;
    }
    return i;
}

// 选项组的「出现动画」标识：把所有选项文本拼成一个 key。
// key 变化 = 新的一组选项，重置淡入/上浮动画时钟。放在纯 helper 里，
// 让「动画时钟推进」与「绘制」解耦——命中框的计算不必依赖绘制走到哪一步。
std::string choices_appear_key(const StageState& state) {
    std::string key;
    for (const auto& choice : state.pending_choices) {
        key += choice.text;
        key += '\x1E';
    }
    return key;
}

// 手动折行：按码点累加宽度，保证 DrawList 一次提交。
std::vector<std::string> wrap_text(const std::string& text, ImFont* font,
                                   float font_size, float max_width) {
    std::vector<std::string> lines;
    std::string line;
    float line_width = 0.0f;

    const auto flush = [&]() {
        lines.push_back(line);
        line.clear();
        line_width = 0.0f;
    };

    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') {
            flush();
            ++i;
            continue;
        }
        std::size_t j = i + 1;
        while (j < text.size() && is_utf8_continuation(static_cast<unsigned char>(text[j]))) {
            ++j;
        }
        const std::string glyph = text.substr(i, j - i);
        const float glyph_width = draw::text_width(font, font_size, glyph);
        if (!line.empty() && line_width + glyph_width > max_width) {
            flush();
        }
        line += glyph;
        line_width += glyph_width;
        i = j;
    }
    if (!line.empty() || lines.empty()) {
        flush();
    }
    return lines;
}

// ---------------------------------------------------------------------------
// 颜色工具：Theme 用 RGBA(0xRRGGBBAA)，ImGui 用 ABGR(IM_COL32)。
// ---------------------------------------------------------------------------

struct Channels {
    int r, g, b, a;
};

ImU32 pack(const Channels& c) {
    // 打包逻辑与 util::rgb_to_imcol32 相同，统一走工具函数避免两份位移。
    return gal::util::rgb_to_imcol32(std::clamp(c.r, 0, 255), std::clamp(c.g, 0, 255),
                                     std::clamp(c.b, 0, 255), std::clamp(c.a, 0, 255));
}

Channels unpack(ImU32 col) {
    return Channels{
        static_cast<int>(col & 0xFF),
        static_cast<int>((col >> 8) & 0xFF),
        static_cast<int>((col >> 16) & 0xFF),
        static_cast<int>((col >> 24) & 0xFF)};
}

// 未注入布局时整帧共用一份默认布局。函数内 static 保证只构造一次，
// 返回引用避免每帧复制 elements 里的字符串。
const gal::ui::UiLayout& default_layout_ref() {
    static const gal::ui::UiLayout layout = gal::ui::UiLayout::default_layout();
    return layout;
}

// 颜色派生与蝴蝶都收到 game_draw：舞台、存档页、记录页共用同一份实现，
// 否则"同一个蝴蝶画三遍、每份略有差异"只是时间问题。
using draw::butterfly;
using draw::scaled_rgb;
using draw::with_alpha;

// 统一改用标准库 std::hash<std::string>，删除此前手写的 FNV-1a 实现。
// 注意：哈希算法改变会让背景渐变档位与立绘占位色的色相重新分布；
// 这里只影响占位配色，不涉及剧情数据，属于可接受的变更。
std::size_t hash_id(const std::string& id) {
    return std::hash<std::string>{}(id);
}

struct Gradient {
    ImU32 upper_left;
    ImU32 upper_right;
    ImU32 lower_right;
    ImU32 lower_left;
};

// 未注入 tint 时按 id 哈希选三档场景色：雾蓝 / 暮紫 / 暖粉。
Gradient gradient_from_hash(std::size_t h) {
    switch (h % 3) {
        case 0: // 雾蓝
            return {IM_COL32(58, 74, 110, 255), IM_COL32(80, 100, 142, 255),
                    IM_COL32(126, 144, 180, 255), IM_COL32(44, 58, 94, 255)};
        case 1: // 暮紫
            return {IM_COL32(62, 46, 88, 255), IM_COL32(98, 62, 122, 255),
                    IM_COL32(148, 102, 158, 255), IM_COL32(42, 34, 76, 255)};
        default: // 暖粉
            return {IM_COL32(108, 68, 84, 255), IM_COL32(154, 94, 108, 255),
                    IM_COL32(202, 142, 146, 255), IM_COL32(78, 52, 70, 255)};
    }
}

// 注入 tint 时以其色相为基调生成渐变。
Gradient gradient_from_tint(ImU32 tint) {
    const Channels base = unpack(tint);
    const int a = base.a > 0 ? base.a : 255;
    return {
        pack({static_cast<int>(base.r * 0.72f), static_cast<int>(base.g * 0.76f), static_cast<int>(base.b * 0.84f), a}),
        pack({static_cast<int>(base.r * 1.00f), static_cast<int>(base.g * 1.00f), static_cast<int>(base.b * 1.04f), a}),
        pack({static_cast<int>(base.r * 1.26f), static_cast<int>(base.g * 1.20f), static_cast<int>(base.b * 1.14f), a}),
        pack({static_cast<int>(base.r * 0.58f), static_cast<int>(base.g * 0.64f), static_cast<int>(base.b * 0.74f), a})};
}

// 立绘占位色：哈希决定色相，柔和低饱和，看起来像人物剪影。
ImU32 figure_color_from_hash(std::size_t h, int alpha) {
    const float hue = static_cast<float>(h % 360) / 360.0f;
    constexpr float saturation = 0.36f;
    constexpr float value = 0.92f;

    const float scaled = hue * 6.0f;
    const int sector = static_cast<int>(scaled) % 6;
    const float f = scaled - static_cast<float>(static_cast<int>(scaled));
    const float p = value * (1.0f - saturation);
    const float q = value * (1.0f - f * saturation);
    const float t = value * (1.0f - (1.0f - f) * saturation);

    float r = 0.0f, g = 0.0f, b = 0.0f;
    switch (sector) {
        case 0: r = value; g = q;     b = p;     break;
        case 1: r = q;     g = value; b = p;     break;
        case 2: r = p;     g = value; b = t;     break;
        case 3: r = p;     g = q;     b = value; break;
        case 4: r = t;     g = p;     b = value; break;
        default:r = value; g = p;     b = q;     break;
    }
    return IM_COL32(static_cast<int>(r * 255.0f), static_cast<int>(g * 255.0f),
                    static_cast<int>(b * 255.0f), alpha);
}

// ---------------------------------------------------------------------------
// 场景转场的 CPU 混合辅助（见 gal/ui/transition.h 的纯函数 apply_transition）。
//
// 路线（与 PoC 一致，纯 CPU 逐像素混合）：
//   1) 起始帧 / 目标背景各回读一次 GL 纹理到 CPU RGBA8。回读时借 GPU mipmap 链先
//      降到接近目标的层（避免整幅 1080p 原图回读），再盒式降采样到「工作分辨率」。
//   2) 转场进行中每帧：apply_transition(起始帧, 目标背景, t) 混合到工作分辨率缓冲，
//      上传一张 GL 纹理，铺满舞台矩形画出来。
//   3) 转场结束释放工作纹理，回到普通背景绘制路径。
// 只在转场那几百毫秒付费，背景无变化时零开销。
// ---------------------------------------------------------------------------

// 回读 GL 纹理并降采样到 (work_w x work_h)，写入 out（RGBA8，行主序、上到下）。
// 走 GL 1.1 就有的 glGetTexImage（不依赖 glGenerateMipmap / FBO，避免额外 GL 负担），
// 整幅回读后在 CPU 盒式降采样到目标尺寸。每张背景只在「转场开始那一帧」回读一次，
// 之后的混合都在工作分辨率上进行，稳态不再回读。会临时改绑定/像素对齐，用完即恢复。
bool read_texture_downsampled(unsigned int gl_texture, int tex_w, int tex_h,
                              int work_w, int work_h,
                              std::vector<uint8_t>& out) {
    out.clear();
    if (gl_texture == 0 || tex_w <= 0 || tex_h <= 0 || work_w <= 0 || work_h <= 0) {
        return false;
    }

    GLint prev_pack = 4;
    glGetIntegerv(GL_PACK_ALIGNMENT, &prev_pack);
    GLint prev_tex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);

    std::vector<uint8_t> full;
    full.resize(size_t(tex_w) * size_t(tex_h) * 4u);
    glBindTexture(GL_TEXTURE_2D, gl_texture);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, full.data());
    glPixelStorei(GL_PACK_ALIGNMENT, prev_pack);
    glBindTexture(GL_TEXTURE_2D, prev_tex);

    // 整幅 (tex_w x tex_h) 盒式降采样到 (work_w x work_h)：缩小平滑、放大不越界。
    out.assign(size_t(work_w) * size_t(work_h) * 4u, 0);
    for (int y = 0; y < work_h; ++y) {
        const int sy0 = static_cast<int>(static_cast<long long>(y) * tex_h / work_h);
        const int sy1 = std::max(sy0 + 1,
            static_cast<int>(static_cast<long long>(y + 1) * tex_h / work_h));
        for (int x = 0; x < work_w; ++x) {
            const int sx0 = static_cast<int>(static_cast<long long>(x) * tex_w / work_w);
            const int sx1 = std::max(sx0 + 1,
                static_cast<int>(static_cast<long long>(x + 1) * tex_w / work_w));
            int r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int sy = sy0; sy < sy1 && sy < tex_h; ++sy) {
                const uint8_t* row = full.data() + size_t(sy) * size_t(tex_w) * 4u;
                for (int sx = sx0; sx < sx1 && sx < tex_w; ++sx) {
                    const uint8_t* p = row + size_t(sx) * 4u;
                    r += p[0]; g += p[1]; b += p[2]; a += p[3]; ++n;
                }
            }
            uint8_t* o = &out[(size_t(y) * size_t(work_w) + size_t(x)) * 4u];
            if (n > 0) {
                o[0] = uint8_t(r / n); o[1] = uint8_t(g / n);
                o[2] = uint8_t(b / n); o[3] = uint8_t(a / n);
            }
        }
    }
    return true;
}

// 把工作分辨率的 RGBA8 帧上传/更新到 gl_texture（尺寸 w x h 必须与首次分配一致）。
void upload_rgba_texture(unsigned int gl_texture, int w, int h, const uint8_t* rgba) {
    if (gl_texture == 0 || w <= 0 || h <= 0 || rgba == nullptr) return;
    GLint prev_unpack = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_unpack);
    GLint prev_tex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);

    glBindTexture(GL_TEXTURE_2D, gl_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glPixelStorei(GL_UNPACK_ALIGNMENT, prev_unpack);
    glBindTexture(GL_TEXTURE_2D, prev_tex);
}

// 新建一张工作分辨率 RGBA8 纹理，供转场期间每帧上传混合结果（线性过滤、边缘 clamp）。
// 返回 0 表示创建失败（调用方回退到普通背景绘制）。
unsigned int create_rgba_texture(int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (tex == 0) return 0;
    GLint prev_tex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, prev_tex);
    return static_cast<unsigned int>(tex);
}

// 混合工作分辨率：按舞台尺寸等比缩到宽度 <= kSceneTransitionMaxWorkWidth。
// 整屏 CPU 逐像素混合有成本，把混合/回读都限制在这个尺寸内，转场观感仍平滑。
void scene_transition_work_size(float stage_w, float stage_h, int& out_w, int& out_h) {
    out_w = 0;
    out_h = 0;
    if (stage_w <= 0.0f || stage_h <= 0.0f) return;
    const float scale = std::min(1.0f, float(kSceneTransitionMaxWorkWidth) / stage_w);
    out_w = std::max(1, static_cast<int>(stage_w * scale));
    out_h = std::max(1, static_cast<int>(stage_h * scale));
}

// ---------------------------------------------------------------------------
// 全屏滤镜接入辅助（纯算法见 gal/ui/screen_filter.h）。
// ---------------------------------------------------------------------------

// 暗角：在舞台矩形上叠一层「径向压暗」渐变（路线甲，零回读零上传）。
// 实现：以舞台中心为圆心、半对角线为半径，画同心环三角扇；每个顶点为黑色、
// alpha = 255*strength*smoothstep(inner,outer,d_norm)，中心 alpha=0，越靠外越暗。
// 逐环分段线性逼近 PoC 的 smoothstep 曲线；圆盘覆盖整个舞台并被 clip 到舞台内。
// 顶点/索引数固定（kVignetteRings × kVignetteSegs），确定性、每帧开销可忽略。
constexpr int kVignetteRings = 10;
constexpr int kVignetteSegs = 40;

void add_vignette_overlay(ImDrawList* dl, ImVec2 p_min, ImVec2 p_max,
                          const gal::ui::ScreenFilterSettings& f) {
    if (dl == nullptr || !f.vignette_enabled) return;
    const float strength = std::min(1.0f, std::max(0.0f, f.vignette_strength));
    if (strength <= 0.0f) return;
    const float cx = (p_min.x + p_max.x) * 0.5f;
    const float cy = (p_min.y + p_max.y) * 0.5f;
    const float half_w = (p_max.x - p_min.x) * 0.5f;
    const float half_h = (p_max.y - p_min.y) * 0.5f;
    const float maxd = std::sqrt(half_w * half_w + half_h * half_h); // 半对角线
    if (maxd <= 0.0f) return;

    // clip 到舞台矩形，避免圆盘溢出到信箱区/窗口其它区域。
    dl->PushClipRect(p_min, p_max, true);

    // ★ 修复暗角把画面冲淡成青色椭圆的 bug：暗角用 PrimWriteVtx 且所有顶点 uv=(0,0)，
    //   但此时绑定的纹理是上一个 AddImage 留下的【背景图】。暗角三角片会采样背景图 (0,0)
    //   那一个 texel，把那个颜色铺满整个径向渐变 -> 整幅被染成该 texel 的颜色（教室图左上
    //   是冷色窗光 -> 青色椭圆），把背景/立绘全冲淡成线条。
    //   修复：绘制暗角图元前切到【字体图集】纹理——它的 (0,0) 是 ImGui 保留的白像素，
    //   白 * 顶点色(黑+alpha) = 纯暗角渐变，不再采样背景图。绘制完 PopTextureID 恢复。
    dl->PushTextureID(ImGui::GetIO().Fonts->TexID);

    const int vtx_count = 1 + kVignetteRings * kVignetteSegs;
    const int idx_count = kVignetteSegs * 3 + (kVignetteRings - 1) * kVignetteSegs * 6;
    dl->PrimReserve(idx_count, vtx_count);

    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();  // ★ 白像素 UV（本版 ImGui 不在 0,0）
    dl->PrimWriteVtx(ImVec2(cx, cy), uv, IM_COL32(0, 0, 0, 0)); // 中心不压暗
    for (int r = 1; r <= kVignetteRings; ++r) {
        const float fr = float(r) / float(kVignetteRings);   // 半径比例 0..1
        const float d_norm = fr;                             // = 距离 / 半对角线
        const float fac = gal::ui::vignette_factor(d_norm, strength,
                                                   f.vignette_inner, f.vignette_outer);
        const int alpha = static_cast<int>((1.0f - fac) * 255.0f + 0.5f);
        const ImU32 col = IM_COL32(0, 0, 0, alpha);
        const float radius = fr * maxd;
        for (int s = 0; s < kVignetteSegs; ++s) {
            const float a = float(s) / float(kVignetteSegs) * 6.2831853f;
            dl->PrimWriteVtx(ImVec2(cx + std::cos(a) * radius,
                                    cy + std::sin(a) * radius), uv, col);
        }
    }
    // 中心扇 -> 第 1 环
    for (int s = 0; s < kVignetteSegs; ++s) {
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(0));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(1 + s));
        dl->PrimWriteIdx(static_cast<ImDrawIdx>(1 + (s + 1) % kVignetteSegs));
    }
    // 相邻环之间的四边形带
    for (int r = 0; r < kVignetteRings - 1; ++r) {
        const int base_a = 1 + r * kVignetteSegs;
        const int base_b = 1 + (r + 1) * kVignetteSegs;
        for (int s = 0; s < kVignetteSegs; ++s) {
            const ImDrawIdx a0 = static_cast<ImDrawIdx>(base_a + s);
            const ImDrawIdx a1 = static_cast<ImDrawIdx>(base_a + (s + 1) % kVignetteSegs);
            const ImDrawIdx b0 = static_cast<ImDrawIdx>(base_b + s);
            const ImDrawIdx b1 = static_cast<ImDrawIdx>(base_b + (s + 1) % kVignetteSegs);
            dl->PrimWriteIdx(a0); dl->PrimWriteIdx(b0); dl->PrimWriteIdx(b1);
            dl->PrimWriteIdx(a0); dl->PrimWriteIdx(b1); dl->PrimWriteIdx(a1);
        }
    }
    dl->PopTextureID();  // 恢复暗角前的纹理绑定
    dl->PopClipRect();
}

// 色偏：把一个 ImU32 颜色按 (grade_r,grade_g,grade_b) 归一化后逐通道乘。
// 未启用时原样返回。仅作用于背景/立绘，不碰对白文字（保持可读）。
ImU32 grade_color(ImU32 col, const gal::ui::ScreenFilterSettings& f) {
    if (!f.grade_enabled) return col;
    float nr, ng, nb;
    gal::ui::normalized_grade(f.grade_r, f.grade_g, f.grade_b, nr, ng, nb);
    const int r = static_cast<int>(float((col >> IM_COL32_R_SHIFT) & 0xFF) * nr + 0.5f);
    const int g = static_cast<int>(float((col >> IM_COL32_G_SHIFT) & 0xFF) * ng + 0.5f);
    const int b = static_cast<int>(float((col >> IM_COL32_B_SHIFT) & 0xFF) * nb + 0.5f);
    const int a = static_cast<int>((col >> IM_COL32_A_SHIFT) & 0xFF);
    return IM_COL32(std::min(255, r), std::min(255, g), std::min(255, b), a);
}

// 色偏：用于 AddImage 的 tint（白 = 不变）。归一化后乘到 0..255 逐通道。
ImU32 grade_image_tint(const gal::ui::ScreenFilterSettings& f) {
    if (!f.grade_enabled) return IM_COL32(255, 255, 255, 255);
    float nr, ng, nb;
    gal::ui::normalized_grade(f.grade_r, f.grade_g, f.grade_b, nr, ng, nb);
    return IM_COL32(static_cast<int>(nr * 255.0f + 0.5f),
                    static_cast<int>(ng * 255.0f + 0.5f),
                    static_cast<int>(nb * 255.0f + 0.5f), 255);
}

// ---------------------------------------------------------------------------
// Summer Pockets 扁平样式的矢量装饰（近似即可，不复刻原始素材）。
// ---------------------------------------------------------------------------

// 功能栏图标：12 个线性图标，统一 20×20 网格、统一细线宽、全部描边不填充
// （参考截图是 1.3px 白描线，旧的实心三角会显得又重又糊）。
// index 与 hud_button_label 的 12 项严格对应：
//   0 快速存档(软盘+闪电) 1 快速读档(软盘+上箭头) 2 存档(软盘)
//   3 读档(文件夹+下箭头) 4 返回(左弯箭头) 5 自动(圆环+播放)
//   6 跳过(双三角) 7 标题(房子) 8 退出(电源) 9 设置(8 齿齿轮)
//   10 记录(麦克风) 11 隐藏(眼睛)
void draw_hud_icon(ImDrawList* dl, int index, ImVec2 center, float size, ImU32 color) {
    if (dl == nullptr || size <= 2.0f) return;
    const float u = size / 20.0f;
    const float lw = std::max(1.0f, size * 0.045f); // 1080p 下约 1.3px
    const auto P = [&](float x, float y) {
        return ImVec2(center.x + (x - 10.0f) * u, center.y + (y - 10.0f) * u);
    };
    const auto poly = [&](std::initializer_list<ImVec2> pts, bool closed) {
        dl->AddPolyline(pts.begin(), static_cast<int>(pts.size()), color,
                        closed ? ImDrawFlags_Closed : 0, lw);
    };
    switch (index) {
        case 0: // 快速存档：软盘 + 闪电
            poly({P(3, 3), P(13, 3), P(17, 7), P(17, 17), P(3, 17)}, true);
            poly({P(6, 3), P(13, 3), P(13, 8), P(6, 8)}, true);
            poly({P(6, 12.5f), P(12, 12.5f)}, false);
            poly({P(11.5f, 9.0f), P(8.0f, 13.0f), P(10.5f, 13.0f), P(7.5f, 17.0f)}, false);
            break;
        case 1: // 快速读档：软盘 + 上箭头
            poly({P(3, 6), P(12, 6), P(17, 9.5f), P(17, 17), P(3, 17)}, true);
            poly({P(6, 6), P(11, 6), P(11, 9.5f), P(6, 9.5f)}, true);
            poly({P(6, 14.5f), P(12, 14.5f)}, false);
            poly({P(13.5f, 16.5f), P(13.5f, 11.5f)}, false);
            poly({P(11.3f, 13.6f), P(13.5f, 11.0f), P(15.7f, 13.6f)}, false);
            break;
        case 2: // 存档：软盘
            poly({P(3, 3), P(13, 3), P(17, 7), P(17, 17), P(3, 17)}, true);
            poly({P(6, 3), P(13, 3), P(13, 8), P(6, 8)}, true);
            poly({P(6.5f, 12.5f), P(13.5f, 12.5f), P(13.5f, 16), P(6.5f, 16)}, true);
            break;
        case 3: // 读档：文件夹 + 下箭头
            poly({P(2, 6), P(7, 6), P(9, 8.5f), P(18, 8.5f), P(18, 17), P(2, 17)}, true);
            poly({P(11, 10.5f), P(11, 15.0f)}, false);
            poly({P(8.8f, 12.8f), P(11, 15.3f), P(13.2f, 12.8f)}, false);
            break;
        case 4: // 返回：左弯箭头
            dl->AddBezierCubic(P(17, 16), P(17, 6), P(9, 4), P(6, 8.5f), color, lw, 24);
            poly({P(6, 8.5f), P(6, 3.5f)}, false);
            poly({P(6, 8.5f), P(11, 8.5f)}, false);
            break;
        case 5: // 自动：圆环 + 播放三角
            dl->AddCircle(center, size * 0.34f, color, 28, lw);
            poly({P(8.5f, 6.6f), P(8.5f, 13.4f), P(14.0f, 10.0f)}, true);
            break;
        case 6: // 跳过：双三角（细线）
            poly({P(3.5f, 5.0f), P(3.5f, 15.0f), P(9.0f, 10.0f)}, true);
            poly({P(10.0f, 5.0f), P(10.0f, 15.0f), P(15.5f, 10.0f)}, true);
            break;
        case 7: // 标题：房子 / 门框
            poly({P(2.5f, 9.5f), P(10, 2.5f), P(17.5f, 9.5f)}, false);
            poly({P(5, 9.5f), P(15, 9.5f), P(15, 17), P(5, 17)}, true);
            poly({P(8.5f, 17), P(8.5f, 12.5f), P(11.5f, 12.5f), P(11.5f, 17)}, false);
            break;
        case 8: // 退出：电源符号
            dl->PathArcTo(center, size * 0.31f, -1.0f, 4.14f, 32);
            dl->PathStroke(color, 0, lw);
            poly({P(10, 2.5f), P(10, 9.5f)}, false);
            break;
        case 9: { // 设置：8 齿齿轮
            dl->AddCircle(center, size * 0.27f, color, 28, lw);
            dl->AddCircle(center, size * 0.10f, color, 16, lw);
            for (int k = 0; k < 8; ++k) {
                const float a = static_cast<float>(k) * 0.7853982f; // 45°
                const float dx = std::cos(a);
                const float dy = std::sin(a);
                dl->AddLine(ImVec2(center.x + dx * size * 0.27f, center.y + dy * size * 0.27f),
                            ImVec2(center.x + dx * size * 0.40f, center.y + dy * size * 0.40f),
                            color, lw);
            }
            break;
        }
        case 10: // 记录：麦克风
            dl->AddRect(P(7, 2.8f), P(13, 10.5f), color, size * 0.15f, 0, lw);
            dl->PathArcTo(ImVec2(center.x, center.y + size * 0.03f), size * 0.22f, 0.0f,
                          3.1415927f, 20);
            dl->PathStroke(color, 0, lw);
            poly({P(10, 14.5f), P(10, 17.5f)}, false);
            poly({P(7, 17.5f), P(13, 17.5f)}, false);
            break;
        case 11: // 隐藏：眼睛（上下弧 + 瞳孔）
        default:
            dl->AddBezierQuadratic(P(2, 10), P(10, 2.5f), P(18, 10), color, lw, 20);
            dl->AddBezierQuadratic(P(2, 10), P(10, 17.5f), P(18, 10), color, lw, 20);
            dl->AddCircle(center, size * 0.13f, color, 12, lw);
            dl->AddCircleFilled(center, size * 0.05f, color, 8);
            break;
    }
}

// 右侧竖排快捷列图标：20×20 网格、1.3px 细线，仅 4 个。
//   0 关闭(X) 1 语音(声波弧) 2 记录(三横线+播放) 3 锁定(锁头)
void draw_rail_icon(ImDrawList* dl, int index, ImVec2 center, float size, ImU32 color) {
    if (dl == nullptr || size <= 2.0f) return;
    const float u = size / 20.0f;
    const float lw = std::max(1.0f, size * 0.045f);
    const auto P = [&](float x, float y) {
        return ImVec2(center.x + (x - 10.0f) * u, center.y + (y - 10.0f) * u);
    };
    const auto poly = [&](std::initializer_list<ImVec2> pts, bool closed) {
        dl->AddPolyline(pts.begin(), static_cast<int>(pts.size()), color,
                        closed ? ImDrawFlags_Closed : 0, lw);
    };
    switch (index) {
        case 0: // 关闭：X
            dl->AddLine(P(4.5f, 4.5f), P(15.5f, 15.5f), color, lw);
            dl->AddLine(P(15.5f, 4.5f), P(4.5f, 15.5f), color, lw);
            break;
        case 1: { // 语音：声波弧线
            const ImVec2 source(center.x - size * 0.22f, center.y);
            dl->AddCircleFilled(source, std::max(1.0f, lw * 0.9f), color, 8);
            for (int k = 1; k <= 3; ++k) {
                dl->PathArcTo(source, size * 0.14f * static_cast<float>(k), -0.85f, 0.85f, 16);
                dl->PathStroke(color, 0, lw);
            }
            break;
        }
        case 2: // 记录：三条横线 + 播放点
            poly({P(3, 5.5f), P(12, 5.5f)}, false);
            poly({P(3, 10.0f), P(12, 10.0f)}, false);
            poly({P(3, 14.5f), P(12, 14.5f)}, false);
            dl->AddTriangleFilled(P(14.0f, 7.2f), P(14.0f, 12.8f), P(18.2f, 10.0f), color);
            break;
        case 3: // 锁定：锁头
            dl->PathArcTo(P(10, 8.5f), size * 0.18f, 3.1415927f, 6.2831853f, 20);
            dl->PathStroke(color, 0, lw);
            dl->AddRect(P(6, 9.5f), P(14, 17), color, size * 0.08f, 0, lw);
            dl->AddCircleFilled(P(10, 13.0f), std::max(1.0f, lw * 0.9f), color, 8);
            break;
        default:
            break;
    }
}


} // namespace

// ---------------------------------------------------------------------------
// 状态与配置
// ---------------------------------------------------------------------------

void RuntimeStage::set_state(const StageState* state) {
    state_ = state;
}

void RuntimeStage::set_theme(const gal::ui::Theme* theme) {
    theme_ = theme;
}

void RuntimeStage::set_ui_layout(const gal::ui::UiLayout* layout) {
    ui_layout_ = layout;
}

void RuntimeStage::set_resource_tint(const std::string& resource_id, ImU32 tint) {
    tints_[resource_id] = tint;
}

void RuntimeStage::set_texture_lookup(TextureLookup lookup) {
    texture_lookup_ = std::move(lookup);
}

void RuntimeStage::set_chars_per_second(float cps) {
    chars_per_second_ = cps;
}

void RuntimeStage::set_auto_mode(bool enabled) {
    auto_mode_ = enabled;
    if (!enabled) {
        auto_timer_ = 0.0f;
        auto_requested_ = false;
        if (selected_choice_ == -2) {
            selected_choice_ = -1;
        }
    }
}

void RuntimeStage::set_auto_delay(float seconds) {
    auto_delay_ = std::max(0.0f, seconds);
}

int RuntimeStage::selected_choice_index() const {
    return selected_choice_;
}

bool RuntimeStage::stage_rect(ImVec2* stage_min, ImVec2* stage_max) const {
    // stage_min_/stage_max_ 是 draw() 缓存的窗口局部坐标；背景/立绘都是画在
    // 「局部 + GetWindowPos()」的屏幕坐标上，这里做同一换算，把屏幕矩形交出去。
    // 本帧没算出布局（窗口折叠 / avail<=0 / 还没 draw）时返回 false，调用方跳过。
    if (stage_min == nullptr || stage_max == nullptr) return false;
    if (!has_layout_) return false;
    const ImVec2 window_pos = ImGui::GetWindowPos();
    *stage_min = ImVec2(stage_min_.x + window_pos.x, stage_min_.y + window_pos.y);
    *stage_max = ImVec2(stage_max_.x + window_pos.x, stage_max_.y + window_pos.y);
    return true;
}

void RuntimeStage::move_choice_selection(int delta) {
    if (!state_ || state_->pending_choices.empty()) {
        return;
    }
    const int count = static_cast<int>(state_->pending_choices.size());
    keyboard_selected_ = ((keyboard_selected_ + delta) % count + count) % count;
    // 只在玩家真用过上下键时短暂显示操作提示（参考图里没有这行常驻文字）。
    choice_hint_until_ = ImGui::GetTime() + 2.0;
}

int RuntimeStage::confirm_choice() {
    if (!state_ || state_->pending_choices.empty()) {
        return -1;
    }
    const int count = static_cast<int>(state_->pending_choices.size());
    keyboard_selected_ = std::clamp(keyboard_selected_, 0, count - 1);
    selected_choice_ = keyboard_selected_;
    return selected_choice_;
}

const ImU32* RuntimeStage::find_tint(const std::string& id) const {
    const auto it = tints_.find(id);
    return it == tints_.end() ? nullptr : &it->second;
}

// 新台词 / 新选项组时重置逐字机与一次性选择结果。
void RuntimeStage::sync_state() {
    if (!state_) {
        last_line_key_.clear();
        last_choices_key_.clear();
        revealed_chars_ = 0.0f;
        auto_timer_ = 0.0f;
        auto_requested_ = false;
        selected_choice_ = -1;
        keyboard_selected_ = 0;
        has_layout_ = false;
        sprite_visuals_.clear();
        return;
    }

    // 用执行器提供的唯一序号，避免连续相同文本被误判为同一句而连跳
    const std::string line_key = std::to_string(state_->line_serial) + '\x1F' +
                                 state_->speaker + '\x1F' + state_->text;
    if (line_key != last_line_key_) {
        last_line_key_ = line_key;
        revealed_chars_ = 0.0f;
        auto_timer_ = 0.0f;
        auto_requested_ = false;
        selected_choice_ = -1;
    }

    std::string choices_key;
    for (const auto& choice : state_->pending_choices) {
        choices_key += choice.text;
        choices_key += '\x1E';
    }
    if (choices_key != last_choices_key_) {
        last_choices_key_ = choices_key;
        selected_choice_ = -1;
        keyboard_selected_ = 0; // 新选项组，键盘高亮回到第一项
    }
}

// ---------------------------------------------------------------------------
// 立绘视觉状态机：淡入 / 差分 crossfade / 淡出隐藏
// ---------------------------------------------------------------------------

void RuntimeStage::sync_sprites() {
    if (!state_) {
        sprite_visuals_.clear();
        return;
    }

    // 每 slot 的过渡时长来自 state_->sprite_fade_ms（毫秒），默认 600ms；<=0 表示瞬时。
    const auto duration_for = [this](const std::string& slot) -> float {
        const auto it = state_->sprite_fade_ms.find(slot);
        const double ms = (it == state_->sprite_fade_ms.end()) ? 600.0 : it->second;
        return ms > 0.0 ? static_cast<float>(ms) / 1000.0f : 0.0f;
    };

    // 1) 当前 state 中声明的 slot：新增 / 换资源（差分）/ 由隐藏转显示。
    for (const auto& entry : state_->sprites) {
        const std::string& slot = entry.first;
        const std::string& resource = entry.second;
        const float duration = duration_for(slot);

        if (resource.empty()) {
            // 资源变空：保持 current，目标 alpha=0，淡出后移除。
            auto it = sprite_visuals_.find(slot);
            if (it != sprite_visuals_.end() && !it->second.remove_when_done) {
                SpriteVisual& v = it->second;
                v.fade_duration = duration;
                v.target_alpha = 0.0f;
                v.remove_when_done = true;
                v.transitioning = duration > 0.0f;
                v.prev_resource.clear();
                v.prev_alpha = 0.0f;
                if (duration <= 0.0f) {
                    sprite_visuals_.erase(it);
                }
            }
            continue;
        }

        auto it = sprite_visuals_.find(slot);
        if (it == sprite_visuals_.end()) {
            // 新 slot 出现：淡入 0 -> 1。
            SpriteVisual v;
            v.current_resource = resource;
            v.alpha = 0.0f;
            v.fade_duration = duration;
            v.target_alpha = 1.0f;
            v.transitioning = duration > 0.0f;
            if (duration <= 0.0f) {
                v.alpha = 1.0f; // 瞬时切换
            }
            sprite_visuals_.emplace(slot, std::move(v));
            continue;
        }

        SpriteVisual& v = it->second;
        if (v.current_resource == resource) {
            // 资源未变：若之前正在淡出（隐藏被撤销），重新淡入。
            if (v.remove_when_done) {
                v.remove_when_done = false;
                v.target_alpha = 1.0f;
                v.fade_duration = duration;
                v.transitioning = duration > 0.0f;
                if (duration <= 0.0f) {
                    v.alpha = 1.0f;
                }
            }
            continue;
        }

        // 同 slot 换资源（表情差分）：旧资源作为 prev 淡出，新资源淡入。
        if (v.remove_when_done) {
            // 之前在淡出，视为重新出现，不叠加旧表情。
            v.prev_resource.clear();
            v.prev_alpha = 0.0f;
        } else {
            v.prev_resource = v.current_resource;
            v.prev_alpha = v.alpha;
        }
        v.current_resource = resource;
        v.alpha = 0.0f;
        v.fade_duration = duration;
        v.target_alpha = 1.0f;
        v.remove_when_done = false;
        v.transitioning = duration > 0.0f;
        if (duration <= 0.0f) {
            v.alpha = 1.0f;
            v.prev_alpha = 0.0f;
            v.prev_resource.clear();
        }
    }

    // 2) state 中彻底消失的 slot：同样视为隐藏，淡出后移除。
    for (auto it = sprite_visuals_.begin(); it != sprite_visuals_.end(); ) {
        const std::string& slot = it->first;
        SpriteVisual& v = it->second;
        if (state_->sprites.find(slot) == state_->sprites.end() && !v.remove_when_done) {
            const float duration = duration_for(slot);
            v.fade_duration = duration;
            v.target_alpha = 0.0f;
            v.remove_when_done = true;
            v.transitioning = duration > 0.0f;
            v.prev_resource.clear();
            v.prev_alpha = 0.0f;
            if (duration <= 0.0f) {
                it = sprite_visuals_.erase(it);
                continue;
            }
        }
        ++it;
    }
}

void RuntimeStage::advance_sprite_visuals(float dt_seconds) {
    const float dt = std::max(0.0f, dt_seconds);
    for (auto it = sprite_visuals_.begin(); it != sprite_visuals_.end(); ) {
        SpriteVisual& v = it->second;
        if (!v.transitioning) {
            ++it;
            continue;
        }

        if (v.fade_duration <= 0.0f) {
            v.alpha = v.target_alpha;
            v.prev_alpha = 0.0f;
        } else {
            const float step = dt / v.fade_duration;
            if (v.alpha < v.target_alpha) {
                v.alpha = std::min(v.target_alpha, v.alpha + step);
            } else {
                v.alpha = std::max(v.target_alpha, v.alpha - step);
            }
            v.prev_alpha = std::max(0.0f, v.prev_alpha - step);
        }

        if (v.alpha == v.target_alpha && v.prev_alpha <= 0.0f) {
            v.transitioning = false;
            v.prev_resource.clear();
            if (v.remove_when_done) {
                it = sprite_visuals_.erase(it);
                continue;
            }
        }
        ++it;
    }
}

// ---------------------------------------------------------------------------
// 场景转场（背景切换）：检测背景变化 -> 回读旧/新背景到工作分辨率 -> 每帧 CPU 混合
// ---------------------------------------------------------------------------

RuntimeStage::~RuntimeStage() {
    reset_transition();
    release_display_texture();
    release_background_filter();
}

// 释放工作纹理与混合缓冲；display_texture 保留（下一帧/下一次转场还要续接它）。
void RuntimeStage::reset_transition() {
    transition_.active = false;
    transition_.elapsed = 0.0f;
    transition_.from_rgba.clear();
    transition_.from_rgba.shrink_to_fit();
    transition_.to_rgba.clear();
    transition_.to_rgba.shrink_to_fit();
    transition_.blend_rgba.clear();
    transition_.blend_rgba.shrink_to_fit();
    transition_.work_w = 0;
    transition_.work_h = 0;
    // work_texture 不删：转场一结束就 delete 会让 display_texture（仍指向它）悬空，
    // 下一次切背景就拿不到「最后一帧画面」当起始帧了。改成长期复用，仅在尺寸变化时
    // 重新分配，最终随 release_display_texture 释放。
}

// 释放混合用的 GL 纹理。只在析构时调用：display_texture 在转场结束后仍持有最后一帧
// 画面（= 纯新背景），供下一次切背景当起始帧续接（避免从黑或硬切跳变）。
void RuntimeStage::release_display_texture() {
    if (transition_.work_texture != 0) {
        glDeleteTextures(1, &transition_.work_texture);
        transition_.work_texture = 0;
    }
    transition_.display_texture = 0;
    transition_.display_w = 0;
    transition_.display_h = 0;
    transition_.work_tex_w = 0;
    transition_.work_tex_h = 0;
}

// 释放背景模糊/景深的工作纹理与缓冲（滤镜关闭或析构时）。转场用的工作纹理是
// transition_ 自己的，与本函数无关，互不影响。
void RuntimeStage::release_background_filter() {
    if (bg_filter_.work_texture != 0) {
        glDeleteTextures(1, &bg_filter_.work_texture);
        bg_filter_.work_texture = 0;
    }
    bg_filter_.active = false;
    bg_filter_.source_bg.clear();
    bg_filter_.work_w = 0;
    bg_filter_.work_h = 0;
    bg_filter_.work_tex_w = 0;
    bg_filter_.work_tex_h = 0;
    bg_filter_.last_radius = -1;
    bg_filter_.last_sigma = -1.0f;
    bg_filter_.last_dof = false;
    bg_filter_.last_focus = -1.0f;
}

// 推进转场进度。t 由演出确定性时钟驱动：只按上层传入的 dt 累加（上层已 clamp），
// 暂停/菜单/标题打开时 update 不被调用即停，掉帧不会多走，同状态同 t 可复现。
void RuntimeStage::update_transition(float dt_seconds) {
    if (!transition_.active) return;
    transition_.elapsed += std::max(0.0f, dt_seconds);
    if (transition_.elapsed >= transition_.duration) {
        reset_transition(); // 转场结束，下一帧起回到普通背景绘制路径（稳态零开销）
    }
}

// ---------------------------------------------------------------------------
// 逐字机与自动播放
// ---------------------------------------------------------------------------

bool RuntimeStage::typewriter_done() const {
    if (!state_) {
        return true;
    }
    return revealed_chars_ >= static_cast<float>(utf8_char_count(state_->text));
}

void RuntimeStage::update(float dt_seconds) {
    // 演出确定性时钟驱动场景转场进度：暂停/菜单/标题打开时上层不调 update 即停，
    // 掉帧不会多走（dt 已被上层 clamp），同状态同 t 可精确复现。界面隐藏也照常推进，
    // 与「立绘/背景呼吸动画在隐藏时仍走」保持一致。
    update_transition(dt_seconds);
    // 界面隐藏时只冻结文本推进，立绘/背景的呼吸动画仍由 draw 里的时间驱动。
    if (hud_hidden_) return;
    sync_state();
    sync_sprites();
    advance_sprite_visuals(dt_seconds);
    if (!state_) {
        return;
    }

    const float total = static_cast<float>(utf8_char_count(state_->text));
    if (revealed_chars_ < total) {
        if (chars_per_second_ <= 0.0f) {
            revealed_chars_ = total; // cps<=0 视为立即全显
        } else if (dt_seconds > 0.0f) {
            revealed_chars_ += chars_per_second_ * dt_seconds;
            if (revealed_chars_ > total) {
                revealed_chars_ = total;
            }
        }
    }

    if (auto_mode_ && !auto_requested_ && typewriter_done() &&
        state_->pending_choices.empty() && state_->waiting_for_advance) {
        auto_timer_ += std::max(0.0f, dt_seconds);
        if (auto_timer_ >= auto_delay_) {
            auto_requested_ = true;
            selected_choice_ = -2; // 请求上层 advance
        }
    }
}

namespace {

// 功能栏按钮的动作、文案、数量现在全部来自 UiLayout::hud_buttons（作者可配置）。
// 这里只保留「数据层动作 -> 渲染层 HudAction」的静态映射，顺序不再与按钮槽位绑定：
// 作者把「自动」挪到第 0 位，图标、文案与命中都跟着动作走。
HudAction to_hud_action(gal::ui::HudButtonAction action) {
    switch (action) {
        case gal::ui::HudButtonAction::QuickSave: return HudAction::QuickSave;
        case gal::ui::HudButtonAction::QuickLoad: return HudAction::QuickLoad;
        case gal::ui::HudButtonAction::Save:      return HudAction::Save;
        case gal::ui::HudButtonAction::Load:      return HudAction::Load;
        case gal::ui::HudButtonAction::Back:      return HudAction::Back;
        case gal::ui::HudButtonAction::Auto:      return HudAction::Auto;
        case gal::ui::HudButtonAction::Skip:      return HudAction::Skip;
        case gal::ui::HudButtonAction::Title:     return HudAction::Title;
        case gal::ui::HudButtonAction::Quit:      return HudAction::Quit;
        case gal::ui::HudButtonAction::Settings:  return HudAction::Settings;
        case gal::ui::HudButtonAction::Record:    return HudAction::Record;
        case gal::ui::HudButtonAction::Hide:      return HudAction::Hide;
        case gal::ui::HudButtonAction::None:      break;
    }
    return HudAction::Hide; // 占位按钮无有意义动作；命中仍消费点击但不触发宿主副作用
}

// draw_hud_icon 按 0..11 画 12 个固定图标（与内置默认按钮顺序一致）；这里把动作
// 映射回它原本的图标下标，使「改顺序 / 极简模式」后每个按钮仍显示正确的图标。
// None 占位落到 Hide（眼睛）图标，作为中性占位。
int hud_icon_index(gal::ui::HudButtonAction action) {
    return static_cast<int>(to_hud_action(action));
}

constexpr RailAction kRailActions[] = {
    RailAction::Close, RailAction::Voice, RailAction::Record, RailAction::Lock,
};
static_assert(sizeof(kRailActions) / sizeof(kRailActions[0]) == 4,
              "kRailActions 必须与 rail_button_label 的 4 项一一对应");

} // namespace

void RuntimeStage::set_hud_action_handler(HudActionHandler handler) {
    hud_handler_ = std::move(handler);
}

void RuntimeStage::set_rail_action_handler(RailActionHandler handler) {
    rail_handler_ = std::move(handler);
}

bool RuntimeStage::click_hud(ImVec2 local_point) {
    // 隐藏态下点任意处先恢复界面，但不推进对白。
    if (hud_hidden_) {
        hud_hidden_ = false;
        return true;
    }
    if (!has_layout_) return false;
    for (const HudHit& hit : hud_hits_) {
        if (!hit.rect.contains(local_point)) continue;
        const HudAction action = hit.action;
        if (hud_handler_) hud_handler_(action);
        // 「隐藏」由渲染层自己执行：它不需要上层知道，也不应依赖 host 状态。
        if (action == HudAction::Hide) {
            // 隐藏界面时必须同时停掉自动与跳过：否则玩家看 CG 的几秒里
            // 剧情会被静默推进（跳过甚至一次越过整章）。
            hud_hidden_ = true;
            auto_mode_ = false;
            skip_active_ = false;
        }
        return true;
    }
    // 右侧竖排快捷列：与功能栏同一种消费方式，命中即回调并吃掉点击。
    for (const RailHit& hit : rail_hits_) {
        if (!hit.rect.contains(local_point)) continue;
        if (rail_handler_) rail_handler_(hit.action);
        return true;
    }
    return false;
}

bool RuntimeStage::handle_click(ImVec2 local_point) {
    if (!state_ || !has_layout_) {
        return false;
    }
    // 界面隐藏时任何点击都只是"叫回界面"，不推进剧情。
    if (hud_hidden_) {
        hud_hidden_ = false;
        return true;
    }
    // 锁定：鼠标点击不再推进对白 / 选择选项（功能栏与右列仍走 click_hud；
    // 键盘推进由宿主自己决定，不在这里拦截）。返回 false 让宿主不触发 advance。
    if (locked_) {
        return false;
    }

    // 选项优先命中。
    for (std::size_t i = 0; i < choice_hits_.size(); ++i) {
        if (choice_hits_[i].contains(local_point)) {
            selected_choice_ = static_cast<int>(i);
            keyboard_selected_ = static_cast<int>(i); // 键盘导航从鼠标所选项继续
            return true;
        }
    }

    // 对话框：打字未完成时点击跳过打字；完成后点击请求 advance。
    const HitRect dialog{dialog_min_, dialog_max_};
    if (dialog.contains(local_point)) {
        if (!typewriter_done()) {
            revealed_chars_ = static_cast<float>(utf8_char_count(state_->text));
            auto_timer_ = 0.0f;
            auto_requested_ = false;
            if (selected_choice_ == -2) {
                selected_choice_ = -1;
            }
            return true; // 消费点击，但不推进剧情
        }
        if (state_->waiting_for_advance) {
            // 与自动模式统一：上层只识别 -2（请求 advance）或 >=0（选项）
            selected_choice_ = -2;
            auto_requested_ = true;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

void RuntimeStage::draw() {
    sync_state();    // 即使上层忘记调 update，也能显示当前进度
    sync_sprites();  // 同步立绘状态（新增 / 差分 / 隐藏）

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x <= 0.0f || avail.y <= 0.0f) {
        has_layout_ = false;
        return;
    }

    float stage_w = std::min(avail.x, avail.y * kStageAspect);
    if (stage_w <= 0.0f) {
        has_layout_ = false;
        return;
    }
    float stage_h = stage_w / kStageAspect;
    if (stage_h < kMinStageHeight) {
        stage_h = kMinStageHeight;
        stage_w = stage_h * kStageAspect;
    }

    const ImVec2 cursor_screen = ImGui::GetCursorScreenPos();
    const ImVec2 window_pos = ImGui::GetWindowPos();

    // 先提交 item 撑开内容边界，避免随后 SetCursorScreenPos 触发 ImGui 断言。
    ImGui::Dummy(ImVec2(avail.x, stage_h));

    const ImVec2 center_local(cursor_screen.x - window_pos.x + avail.x * 0.5f,
                              cursor_screen.y - window_pos.y + avail.y * 0.5f);
    stage_min_ = ImVec2(center_local.x - stage_w * 0.5f, center_local.y - stage_h * 0.5f);
    stage_max_ = ImVec2(center_local.x + stage_w * 0.5f, center_local.y + stage_h * 0.5f);
    const ImVec2 p_min(stage_min_.x + window_pos.x, stage_min_.y + window_pos.y);
    const ImVec2 p_max(stage_max_.x + window_pos.x, stage_max_.y + window_pos.y);
    has_layout_ = true;

    // 未注入时用内置默认布局。下方所有绘制都从这一份数据取几何与颜色，
    // 避免每条路径各写一次 ui_layout_ ? : 的三元表达式。
    const gal::ui::UiLayout& layout =
        ui_layout_ ? *ui_layout_ : default_layout_ref();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    // -----------------------------------------------------------------------
    // 场景转场：检测「本帧背景」与「上一帧背景」是否不同 → 触发一次转场。
    //   起始帧 = 上一帧实际显示的画面（转场中再次切背景则续接当前混合结果，避免跳变），
    //   目标   = 本帧要画的新背景；两者各回读到工作分辨率，转场期间每帧 CPU 混合。
    // 背景无变化时这里什么都不做（零开销），直接走下方普通背景绘制路径。
    // -----------------------------------------------------------------------
    const std::string& bg_resource = state_ ? state_->background_resource : std::string();
    if (bg_resource != last_drawn_background_) {
        if (!bg_resource.empty() && texture_lookup_) {
            const StageTexture to_tex = texture_lookup_(bg_resource);
            if (to_tex.valid()) {
                int work_w = 0, work_h = 0;
                scene_transition_work_size(stage_w, stage_h, work_w, work_h);
                transition_.from_rgba.clear();
                bool have_from = false;
                if (transition_.active && transition_.display_texture != 0) {
                    // 转场进行中再次切背景：从当前混合结果续接，过渡不中断。
                    have_from = read_texture_downsampled(
                        transition_.display_texture, transition_.display_w,
                        transition_.display_h, work_w, work_h, transition_.from_rgba);
                } else if (!last_drawn_background_.empty() && texture_lookup_) {
                    // 普通硬切：起始帧是上一帧的背景贴图。TextureManager 按路径缓存，
                    // 旧背景纹理此时仍在缓存里，可按 id 取回并回读。
                    const StageTexture from_tex = texture_lookup_(last_drawn_background_);
                    if (from_tex.valid()) {
                        have_from = read_texture_downsampled(
                            from_tex.gl_texture, from_tex.width, from_tex.height,
                            work_w, work_h, transition_.from_rgba);
                    }
                }
                if (have_from &&
                    read_texture_downsampled(to_tex.gl_texture, to_tex.width, to_tex.height,
                                             work_w, work_h, transition_.to_rgba)) {
                    transition_.work_w = work_w;
                    transition_.work_h = work_h;
                    transition_.blend_rgba.assign(size_t(work_w) * size_t(work_h) * 4u, 0);
                    // 工作纹理长期复用；仅当分配尺寸与本次工作分辨率不符时才重建。
                    if (transition_.work_tex_w != work_w || transition_.work_tex_h != work_h) {
                        if (transition_.work_texture != 0) {
                            glDeleteTextures(1, &transition_.work_texture);
                            transition_.work_texture = 0;
                        }
                        transition_.work_texture = create_rgba_texture(work_w, work_h);
                        transition_.work_tex_w = work_w;
                        transition_.work_tex_h = work_h;
                    }
                    if (transition_.work_texture != 0) {
                        transition_.active = true;
                        transition_.type = kSceneTransitionType;
                        transition_.duration = kSceneTransitionSeconds;
                        transition_.elapsed = 0.0f; // 由演出确定性时钟从 0 开始推进
                    }
                }
            }
        }
        last_drawn_background_ = bg_resource;
    }

    // 1) 背景：真实贴图优先（铺满舞台），查不到时回退到渐变/深灰。
    //    转场进行中改为画「旧背景 × 新背景按 t 混合」的结果，t 由演出确定性时钟驱动。
    bool background_is_real = false;
    if (transition_.active && transition_.work_texture != 0) {
        const float t = transition_.duration > 0.0f
                            ? transition_.elapsed / transition_.duration
                            : 1.0f;
        apply_transition(transition_.type,
                         transition_.from_rgba.data(), transition_.to_rgba.data(),
                         transition_.work_w, transition_.work_h, t,
                         transition_.blend_rgba.data());
        upload_rgba_texture(transition_.work_texture, transition_.work_w,
                            transition_.work_h, transition_.blend_rgba.data());
        transition_.display_texture = transition_.work_texture;
        transition_.display_w = transition_.work_w;
        transition_.display_h = transition_.work_h;
        const ImTextureID blend_id = static_cast<ImTextureID>(transition_.work_texture);
        dl->AddImage(blend_id, p_min, p_max, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                     grade_image_tint(filter_));
        background_is_real = true;
    }
    // 路线乙：背景模糊 / 景深（默认关闭）。打开后用真实背景贴图的 CPU 卷积结果
    // 替代占位渐变（背景静态：按 id+参数缓存，稳态零重算零回读）。转场进行中让位
    // 给转场混合（上面 background_is_real 已为 true），不与 transition_ 抢背景绘制。
    if (!filter_.blur_enabled && !filter_.dof_enabled && bg_filter_.active) {
        release_background_filter(); // 滤镜全关 -> 释放工作纹理，回到原占位渐变观感
    }
    if (!background_is_real &&
        (filter_.blur_enabled || filter_.dof_enabled) &&
        state_ && !state_->background_resource.empty() && texture_lookup_) {
        const StageTexture bg_tex = texture_lookup_(state_->background_resource);
        if (bg_tex.valid()) {
            const bool params_changed =
                bg_filter_.last_radius != filter_.blur_radius ||
                bg_filter_.last_sigma != filter_.blur_sigma ||
                bg_filter_.last_dof != filter_.dof_enabled ||
                bg_filter_.last_focus != filter_.dof_focus;
            if (!bg_filter_.active || bg_filter_.source_bg != state_->background_resource ||
                params_changed || filter_dirty_) {
                int work_w = 0, work_h = 0;
                scene_transition_work_size(stage_w, stage_h, work_w, work_h);
                std::vector<uint8_t> src;
                if (read_texture_downsampled(bg_tex.gl_texture, bg_tex.width,
                                             bg_tex.height, work_w, work_h, src)) {
                    std::vector<uint8_t> processed;
                    if (filter_.dof_enabled) {
                        gal::ui::depth_of_field_rgba(src.data(), work_w, work_h,
                                                     filter_.dof_focus, processed);
                    } else {
                        gal::ui::gaussian_blur_rgba(src.data(), work_w, work_h,
                                                    filter_.blur_radius,
                                                    filter_.blur_sigma, processed);
                    }
                    if (bg_filter_.work_tex_w != work_w ||
                        bg_filter_.work_tex_h != work_h) {
                        if (bg_filter_.work_texture != 0) {
                            glDeleteTextures(1, &bg_filter_.work_texture);
                            bg_filter_.work_texture = 0;
                        }
                        bg_filter_.work_texture = create_rgba_texture(work_w, work_h);
                        bg_filter_.work_tex_w = work_w;
                        bg_filter_.work_tex_h = work_h;
                    }
                    if (bg_filter_.work_texture != 0) {
                        upload_rgba_texture(bg_filter_.work_texture, work_w, work_h,
                                            processed.data());
                        bg_filter_.active = true;
                        bg_filter_.source_bg = state_->background_resource;
                        bg_filter_.work_w = work_w;
                        bg_filter_.work_h = work_h;
                        bg_filter_.last_radius = filter_.blur_radius;
                        bg_filter_.last_sigma = filter_.blur_sigma;
                        bg_filter_.last_dof = filter_.dof_enabled;
                        bg_filter_.last_focus = filter_.dof_focus;
                    }
                }
                filter_dirty_ = false;
            }
            if (bg_filter_.active && bg_filter_.work_texture != 0) {
                const ImTextureID tid =
                    static_cast<ImTextureID>(bg_filter_.work_texture);
                dl->AddImage(tid, p_min, p_max, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                             grade_image_tint(filter_));
                background_is_real = true;
            }
        }
    }
    // ★ 修复背景图不显示的严重 bug：此前背景图片只在「转场期间」(0.8s 工作纹理) 和
    //   「开模糊/景深时」(工作纹理) 两条路径被绘制；默认稳态（无转场、模糊/景深关闭）下
    //   background_is_real 保持 false，只画占位渐变 —— 真实的背景图片根本没有任何绘制路径！
    //   GAL_DEBUG_BGONLY=1 只画背景时输出的是纯蓝渐变占位（非教室图），坐实了这点。
    //   现补上普通背景绘制路径：有背景资源且纹理有效时，直接 AddImage 画真实背景贴图
    //   （与转场/模糊路径同样的 UV 翻转 + grade tint），仅当纹理无效才回退占位渐变。
    if (!background_is_real && state_ && !state_->background_resource.empty() && texture_lookup_) {
        const StageTexture bg_tex = texture_lookup_(state_->background_resource);
        if (bg_tex.valid() && bg_tex.gl_texture != 0) {
            const ImTextureID tid = static_cast<ImTextureID>(bg_tex.gl_texture);
            dl->AddImage(tid, p_min, p_max, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                         grade_image_tint(filter_));
            background_is_real = true;
        }
    }
    if (!background_is_real) {
        if (state_ && !state_->background_resource.empty()) {
            const ImU32* tint = find_tint(state_->background_resource);
            const Gradient g = tint ? gradient_from_tint(*tint)
                                    : gradient_from_hash(hash_id(state_->background_resource));
            // 色偏：渐变占位背景也按 grade 系数逐通道乘（路线甲，零回读）。
            dl->AddRectFilledMultiColor(p_min, p_max, grade_color(g.upper_left, filter_),
                                        grade_color(g.upper_right, filter_),
                                        grade_color(g.lower_right, filter_),
                                        grade_color(g.lower_left, filter_));
        } else {
            dl->AddRectFilled(p_min, p_max, grade_color(IM_COL32(38, 40, 46, 255), filter_));
        }
    }

    // ★ 诊断开关（临时）：GAL_DEBUG_BGONLY=1 时画完背景立即返回，跳过立绘/暗角/对白框，
    //   单独验证背景纹理渲染是否正确（隔离「背景本身画坏」还是「后续叠加画坏」）。
    //   仅诊断用，不影响正常路径；定位完成后可移除。
    if (const char* dbg = std::getenv("GAL_DEBUG_BGONLY");
        dbg != nullptr && dbg[0] != '\0' && std::strcmp(dbg, "0") != 0) {
        return;
    }

    // 暗角：顶部透明 -> 底部压暗，营造景深。
    dl->AddRectFilledMultiColor(p_min, p_max,
                                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                IM_COL32(8, 6, 18, 120), IM_COL32(8, 6, 18, 120));
    dl->AddRect(p_min, p_max, IM_COL32(210, 210, 230, 60), 4.0f, 0, 1.0f);

    // 2) 立绘：淡入 / 表情差分 crossfade。位置沿用 slot 的 x_ratio 与呼吸浮动。
    if (!sprite_visuals_.empty()) {
        const double t = ImGui::GetTime();
        const float bob_amp = stage_h * 0.007f;
        const float body_w = stage_w * 0.125f;
        const float body_h = stage_h * 0.46f;
        const float head_r = stage_w * 0.035f;
        const float body_bottom = p_min.y + stage_h * 0.78f;
        const float body_rounding = body_w * 0.22f;

        const auto alpha255 = [](float a) -> int {
            return static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
        };

        // 画单个资源：真实贴图优先（tint 携带 alpha，透明 PNG 保留通道），否则占位剪影。
        const auto draw_figure = [&](const std::string& resource_id, float cx, float bob, int a255) {
            if (a255 <= 0 || resource_id.empty()) {
                return;
            }
            if (texture_lookup_) {
                const StageTexture tex = texture_lookup_(resource_id);
                if (tex.valid() && tex.width > 0 && tex.height > 0) {
                    const float figure_h = stage_h * 0.88f;
                    const float figure_w = figure_h * static_cast<float>(tex.width) /
                                           static_cast<float>(tex.height);
                    const ImVec2 f_min(cx - figure_w * 0.5f, p_min.y + stage_h * 0.94f - figure_h + bob);
                    const ImVec2 f_max(cx + figure_w * 0.5f, p_min.y + stage_h * 0.94f + bob);
                    const ImTextureID tex_id = static_cast<ImTextureID>(tex.gl_texture);
                    // 色偏：立绘 tint 逐通道乘 grade 系数（保留 PNG alpha）。
                    ImU32 sprite_tint = grade_image_tint(filter_);
                    sprite_tint = (sprite_tint & 0x00FFFFFFu) |
                                  (static_cast<ImU32>(a255) << IM_COL32_A_SHIFT);
                    dl->AddImage(tex_id, f_min, f_max, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f),
                                 sprite_tint);
                    return;
                }
            }
            // 占位剪影：按状态 alpha 缩放填充与描边透明度。
            const ImU32* tint = find_tint(resource_id);
            const ImU32 fill = grade_color(
                tint ? with_alpha(*tint, a255 * 200 / 255)
                     : figure_color_from_hash(hash_id(resource_id), a255 * 175 / 255),
                filter_);
            const ImU32 edge = grade_color(
                with_alpha(scaled_rgb(fill, 1.18f), a255 * 215 / 255), filter_);

            const ImVec2 body_min(cx - body_w * 0.5f, body_bottom - body_h + bob);
            const ImVec2 body_max(cx + body_w * 0.5f, body_bottom + bob);
            dl->AddRectFilled(body_min, body_max, fill, body_rounding);
            dl->AddRect(body_min, body_max, edge, body_rounding, 0, 1.5f);

            const ImVec2 head_center(cx, body_min.y - head_r * 0.7f);
            dl->AddCircleFilled(head_center, head_r, fill);
            dl->AddCircle(head_center, head_r, edge, 0, 1.5f);
        };

        int index = 0;
        // ★ 诊断开关（临时）：GAL_DEBUG_NOSPRITES=1 时跳过立绘绘制，隔离「网格叠加来自立绘」
        //   还是「来自背景/暗角/对白框」。仅诊断用，定位完成后可移除。
        const bool debug_nosprites = [] {
            const char* e = std::getenv("GAL_DEBUG_NOSPRITES");
            return e != nullptr && e[0] != '\0' && std::strcmp(e, "0") != 0;
        }();
        for (const auto& entry : sprite_visuals_) {
            if (debug_nosprites) break;
            const std::string& slot = entry.first;
            const SpriteVisual& v = entry.second;
            if (v.alpha <= 0.0f && v.prev_alpha <= 0.0f) {
                ++index;
                continue;
            }

            float x_ratio = 0.5f;
            if (slot == "left") {
                x_ratio = 0.28f;
            } else if (slot == "right") {
                x_ratio = 0.72f;
            } else if (slot == "center") {
                x_ratio = 0.50f;
            } else {
                // 未知槽位按 slot 哈希稳定分布，避免全部重叠在中间。
                x_ratio = 0.20f + 0.20f * static_cast<float>(hash_id(slot) % 4);
            }

            const float cx = p_min.x + stage_w * x_ratio;
            const float bob = static_cast<float>(std::sin(t * 1.1 + index * 1.7)) * bob_amp;
            ++index;

            // 差分过渡：先画旧资源（淡出），再画新资源（淡入，叠在上层）。
            if (v.transitioning && !v.prev_resource.empty() && v.prev_alpha > 0.0f) {
                draw_figure(v.prev_resource, cx, bob, alpha255(v.prev_alpha));
            }
            if (v.alpha > 0.0f) {
                draw_figure(v.current_resource, cx, bob, alpha255(v.alpha));
            }
        }
    }

    // -----------------------------------------------------------------------
    // 全屏滤镜：暗角（路线甲，DrawList 径向叠层，零回读零上传）。
    // 作用于已画好的背景+立绘，压暗四角、中心不变；clip 在舞台矩形内，不影响
    // 对白文字（对白在其后绘制）。放在 hud_hidden_ 早退之前 -> 界面隐藏时暗角仍在。
    // 确定性：强度/内外圈由 filter_ 注入，环/段数固定，不含随机或跨帧累积。
    // -----------------------------------------------------------------------
    // ★ 诊断开关（临时）：GAL_DEBUG_NOVIGNETTE=1 跳过暗角，隔离「暗椭圆+网格是否来自暗角」。
    if (const char* nv = std::getenv("GAL_DEBUG_NOVIGNETTE");
        nv == nullptr || nv[0] == '\0' || std::strcmp(nv, "0") == 0) {
        add_vignette_overlay(dl, p_min, p_max, filter_);
    }

    // 「隐藏」把对话框/姓名/文字/选项/功能栏一起藏起来，只留画面，
    // 点击任意处恢复（见 click_hud / handle_click 的前置判断）。
    if (hud_hidden_) {
        hud_hits_.clear();
        rail_hits_.clear();
        choice_hits_.clear();
        ImGui::SetCursorScreenPos(
            ImVec2(cursor_screen.x, p_max.y + ImGui::GetStyle().ItemSpacing.y));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
        return;
    }

    // 3) 对话框：几何与配色来自 UiLayout（默认布局的数值等价于历史常量）。
    const gal::ui::UiElement& box =
        layout.element_or_default(gal::ui::ui_ids::kDialogueBox);
    const gal::ui::PixelRect box_rect = gal::ui::resolve_rect(box, stage_w, stage_h);
    const ImVec2 dialog_min_local(stage_min_.x + box_rect.x, stage_min_.y + box_rect.y);
    const ImVec2 dialog_max_local(stage_min_.x + box_rect.right(),
                                  stage_min_.y + box_rect.bottom());
    // 命中测试用窗口局部坐标，handle_click 直接和鼠标局部坐标比较。
    dialog_min_ = dialog_min_local;
    dialog_max_ = dialog_max_local;
    const ImVec2 d_min(dialog_min_local.x + window_pos.x, dialog_min_local.y + window_pos.y);
    const ImVec2 d_max(dialog_max_local.x + window_pos.x, dialog_max_local.y + window_pos.y);

    // -----------------------------------------------------------------------
    // 选项命中框：无条件按当前状态重算（不再依赖下方绘制分支的副作用累积）。
    // 新选项组在此重置出现动画时钟；绘制段复用同一 progress/rise，两端永远一致。
    // 命中矩形 = choice_hit_rects（含 rise 偏移的最终矩形）+ stage_min_，存窗口局部坐标。
    // -----------------------------------------------------------------------
    if (state_ && !state_->pending_choices.empty()) {
        const std::string appear_key = choices_appear_key(*state_);
        if (appear_key != last_choices_appear_key_) {
            last_choices_appear_key_ = appear_key;
            choices_appear_time_ = ImGui::GetTime();
        }
        const double since_appear = ImGui::GetTime() - choices_appear_time_;
        choice_progress_ = std::clamp(static_cast<float>(since_appear / 0.2), 0.0f, 1.0f);
        const gal::ui::UiElement& list_el =
            layout.element_or_default(gal::ui::ui_ids::kChoiceList);
        const std::vector<gal::ui::PixelRect> hits = gal::ui::choice_hit_rects(
            list_el, stage_w, stage_h, static_cast<int>(state_->pending_choices.size()),
            (1.0f - choice_progress_) * 12.0f);
        choice_hits_.clear();
        choice_hits_.reserve(hits.size());
        for (const gal::ui::PixelRect& rect : hits) {
            choice_hits_.push_back(
                {ImVec2(stage_min_.x + rect.x, stage_min_.y + rect.y),
                 ImVec2(stage_min_.x + rect.right(), stage_min_.y + rect.bottom())});
        }
    } else {
        // 没有选项时清空，避免残留上一组的命中（点了空白处却选中旧选项）。
        choice_hits_.clear();
        last_choices_appear_key_.clear();
        choice_progress_ = 1.0f;
    }

    // 颜色由 token/显式 RGBA + alpha + opacity 统一解析；
    // 历史常量里的 215/190 等 alpha 已折算进默认布局，这里不再重复乘。
    const ImU32 dialog_fill = gal::util::theme_to_imcol32(gal::ui::resolve_color(
        theme_, box.style.fill_token, box.style.fill_rgba, box.style.fill_alpha,
        box.style.opacity));
    const ImU32 dialog_border = gal::util::theme_to_imcol32(gal::ui::resolve_color(
        theme_, box.style.border_token, box.style.border_rgba, box.style.border_alpha,
        box.style.opacity));
    const float dialog_radius = gal::ui::stage_scale(box.style.radius_px, stage_h);
    const float dialog_border_w = gal::ui::stage_scale(box.style.border_width, stage_h);

    // 九宫格贴图底板：作者填了 image 且 texture_lookup_ 解析到有效纹理时，把底板按
    // 切片拆 9 格绘制（四角原样、四边单轴拉伸、中心双向拉伸）。几何来自共享的
    // nine_slice_rects，与设计器预览同一份，保证"预览切法 == 实机切法"。
    // 贴图画在纯色 fill 之上、描边之下；image_alpha<1 时与 fill 叠加成着色底板。
    // image 为空或纹理缺失时返回 false，回落到下面的纯色/渐变路径（零回归）。
    const auto draw_nine_slice = [&]() -> bool {
        if (box.style.image.empty() || texture_lookup_ == nullptr) return false;
        const StageTexture tex = texture_lookup_(box.style.image);
        if (!tex.valid() || tex.width <= 0 || tex.height <= 0) return false;
        const ImTextureID tex_id = static_cast<ImTextureID>(tex.gl_texture);
        const gal::ui::PixelRect box_px{d_min.x, d_min.y, box_rect.w, box_rect.h};
        gal::ui::NineSliceCell cells[gal::ui::kNineSliceCells];
        gal::ui::nine_slice_rects(box_px, static_cast<float>(tex.width),
                                  static_cast<float>(tex.height), box.style.slice_l,
                                  box.style.slice_r, box.style.slice_t, box.style.slice_b,
                                  stage_h, nullptr, cells);
        const int img_alpha =
            static_cast<int>(std::clamp(box.style.image_alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
        if (img_alpha <= 0) return false;
        const ImU32 tint = IM_COL32(255, 255, 255, img_alpha);
        const float tw = static_cast<float>(tex.width);
        const float th = static_cast<float>(tex.height);
        for (const gal::ui::NineSliceCell& cell : cells) {
            if (cell.dest.w <= 0.0f || cell.dest.h <= 0.0f) continue;
            // TextureManager 已做 Y 翻转：源顶部对应 v=1，故 v = 1 - y/h。
            const ImVec2 uv0(cell.src.x / tw, 1.0f - cell.src.y / th);
            const ImVec2 uv1((cell.src.x + cell.src.w) / tw,
                             1.0f - (cell.src.y + cell.src.h) / th);
            dl->AddImage(tex_id, ImVec2(cell.dest.x, cell.dest.y),
                         ImVec2(cell.dest.x + cell.dest.w, cell.dest.y + cell.dest.h), uv0, uv1,
                         tint);
        }
        return true;
    };

    // 视觉分层：投影 -> 底板 -> （九宫格贴图）-> 顶部高光 -> 描边。
    // 参考图里根本没有底板：默认 fill_alpha=0。此时一个图元都不画——
    // 旧代码即使填充全透明也会画渐变与顶部高光，结果在 CG 上留下一条淡色带。
    // flat 判定提到 fill 判断之外：九宫格贴图与描边都要用，且不再受 fill_alpha>0 限制
    // （否则作者只填 image、不动默认 fill_alpha=0 时贴图不显示，会以为功能坏了）。
    const bool flat_dialogue = dialog_radius <= 0.0f && dialog_border_w <= 0.0f;
    if (unpack(dialog_fill).a > 0) {
        // Summer Pockets 扁平样式（radius 与 border 都为 0）走竖向渐变分支：
        // 底部大块浅色渐变、顶透明底略亮，不画投影/高光/描边（参考截图）。
        // 作者把 radius/border 改回正值时走旧分支，观感完全回到改造前。
        if (flat_dialogue) {
            const Channels fc = unpack(dialog_fill);
            const ImU32 top = pack({fc.r, fc.g, fc.b, static_cast<int>(fc.a * 0.12f)});
            const ImU32 bottom = pack({std::min(fc.r * 108 / 100, 255),
                                       std::min(fc.g * 108 / 100, 255),
                                       std::min(fc.b * 108 / 100, 255), fc.a});
            dl->AddRectFilledMultiColor(d_min, d_max, top, top, bottom, bottom);
        } else {
            // 投影让底板从背景里"浮"起来；没有它，半透明深色框在暗背景上会糊成一片。
            dl->AddRectFilled(ImVec2(d_min.x + 1.0f, d_min.y + 6.0f),
                              ImVec2(d_max.x + 1.0f, d_max.y + 8.0f), IM_COL32(0, 0, 0, 60),
                              dialog_radius + 2.0f);
            dl->AddRectFilled(ImVec2(d_min.x, d_min.y + 2.0f), ImVec2(d_max.x, d_max.y + 3.0f),
                              IM_COL32(0, 0, 0, 90), dialog_radius);
            dl->AddRectFilled(d_min, d_max, dialog_fill, dialog_radius);

            // 顶部 40% 高度加一条"上亮下透"的渐变带：给纯色底板一点体积感。
            // 不直接用 AddRectFilledMultiColor 铺满，是因为它不支持圆角，四角会露出直角。
            {
                // inset 用 radius：0.6r 在 r>12 时不够，四角会露出直角缺口。
                const float inset = std::min(dialog_radius, (d_max.x - d_min.x) * 0.25f);
                const ImU32 hi = IM_COL32(255, 255, 255, 26);
                const ImU32 lo = IM_COL32(255, 255, 255, 0);
                dl->AddRectFilledMultiColor(ImVec2(d_min.x + inset, d_min.y + 1.0f),
                                            ImVec2(d_max.x - inset, d_min.y + (d_max.y - d_min.y) * 0.42f),
                                            hi, hi, lo, lo);
                dl->AddLine(ImVec2(d_min.x + inset, d_min.y + 1.0f),
                            ImVec2(d_max.x - inset, d_min.y + 1.0f), IM_COL32(255, 255, 255, 40),
                            1.0f);
            }
        }
    }

    // 九宫格贴图底板：作者填了 image 且纹理有效就绘制（与 fill_alpha 无关），画在纯色
    // 底板之上、描边之下。image 为空或纹理缺失时 draw_nine_slice 返回 false、一个图元
    // 都不画，观感与改造前完全一致（零回归）。image_alpha<1 时与下面的纯色叠加成着色底板。
    draw_nine_slice();

    // 描边压在底板/贴图之上。条件与改造前等价：fill.a>0 且非扁平（border_w>0）才画；
    // 扁平样式 border_w<=0，天然不画。
    if (unpack(dialog_fill).a > 0 && !flat_dialogue && dialog_border_w > 0.0f) {
        dl->AddRect(d_min, d_max, dialog_border, dialog_radius, 0, dialog_border_w);
    }

    // 姓名框：有自己的 fill/token（默认 BgSurface），不能复用对话框色。
    if (state_ && !state_->speaker.empty() &&
        layout.element_or_default(gal::ui::ui_ids::kNameBox).visible) {
        const gal::ui::UiElement& name_el =
            layout.element_or_default(gal::ui::ui_ids::kNameBox);
        const gal::ui::PixelRect name_rect =
            gal::ui::resolve_rect(name_el, stage_w, stage_h);
        const float name_pad_x = gal::ui::stage_scale(name_el.style.padding_x, stage_h);
        const float name_pad_y = gal::ui::stage_scale(name_el.style.padding_y, stage_h);
        const float name_font_size =
            name_el.font_size > 0.0f ? gal::ui::stage_scale(name_el.font_size, stage_h)
                                     : gal::ui::auto_font_size(name_el.id, stage_h);
        // w == 0 表示按内容自适应：保留下限与「文字宽 + 左右内边距」的历史语义。
        const float name_w =
            name_rect.w > 0.0f
                ? name_rect.w
                : std::max(stage_w * 0.12f,
                           font->CalcTextSizeA(name_font_size,
                                               std::numeric_limits<float>::max(), 0.0f,
                                               state_->speaker.c_str()).x +
                               name_pad_x * 2.0f);
        const ImVec2 n_min(stage_min_.x + name_rect.x + window_pos.x,
                           stage_min_.y + name_rect.y + window_pos.y);
        const ImVec2 n_max(n_min.x + name_w, n_min.y + name_rect.h);
        const ImU32 name_fill = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, name_el.style.fill_token, name_el.style.fill_rgba,
            name_el.style.fill_alpha, name_el.style.opacity));
        const ImU32 name_border = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, name_el.style.border_token, name_el.style.border_rgba,
            name_el.style.border_alpha, name_el.style.opacity));
        // 姓名色：优先用说话人的角色色（Character.color），作者在角色面板给角色配了颜色时
        // 姓名用该色渲染，提升说话人辨识度；未注入回调 / 该说话人无色 / 返回 0 时，
        // 回退到姓名框元素的主题/样式色（原有行为，零回归）。
        const ImU32 name_text_color = [&] {
            if (speaker_color_lookup_) {
                const ImU32 speaker_col = speaker_color_lookup_(state_->speaker);
                if (speaker_col != 0) {
                    // 角色色是 0xRRGGBB（alpha=FF）。with_alpha 第二参要 0..255 整数 alpha，
                    // 而 opacity 是 0..1 浮点——直接传会被强转成 0/1（近全透明，文字看不见）。
                    // 必须乘 255 再取整，与元素 opacity 淡出行为一致。
                    const int a = static_cast<int>(name_el.style.opacity * 255.0f + 0.5f);
                    return with_alpha(speaker_col, a);
                }
            }
            return gal::util::theme_to_imcol32(gal::ui::resolve_color(
                theme_, name_el.style.text_token, name_el.style.text_rgba,
                name_el.style.text_alpha, name_el.style.opacity));
        }();
        const float name_radius = gal::ui::stage_scale(name_el.style.radius_px, stage_h);
        const float name_border_w = gal::ui::stage_scale(name_el.style.border_width, stage_h);

        // Summer Pockets 扁平样式：无填充、无边框、无圆角时，不画底板/投影/
        // 左侧强调条，改为「点状引导线 + 末端蝴蝶」（参考截图形状）。
        // 作者把 radius/border 改回去或配了填充色时走旧分支。
        const bool flat_name = unpack(name_fill).a == 0 && name_border_w <= 0.0f &&
                               name_radius <= 0.0f;
        // 对齐与 padding_y 必须与设计器同源，否则作者调了"居中/上边距"实机无反应。
        const float speaker_w =
            font->CalcTextSizeA(name_font_size, std::numeric_limits<float>::max(), 0.0f,
                                state_->speaker.c_str()).x;
        const float name_text_x =
            gal::ui::aligned_text_x(name_el.text_align, n_min.x, name_w, speaker_w,
                                    name_pad_x);
        // 扁平样式下 rect.y 就是实测的字形顶（0.712H），不能再按框高居中，
        // 否则文字会被推低半个框高，跟参考图对不上。
        const float name_text_y =
            name_pad_y > 0.0f
                ? n_min.y + name_pad_y
                : (flat_name ? n_min.y : n_min.y + (name_rect.h - name_font_size) * 0.5f);
        if (!flat_name) {
            dl->AddRectFilled(ImVec2(n_min.x, n_min.y + 4.0f), ImVec2(n_max.x, n_max.y + 5.0f),
                              IM_COL32(0, 0, 0, 70), name_radius);
            dl->AddRectFilled(n_min, n_max, name_fill, name_radius);
            {
                const float inset = std::min(name_radius, (n_max.x - n_min.x) * 0.25f);
                const ImU32 hi = IM_COL32(255, 255, 255, 30);
                const ImU32 lo = IM_COL32(255, 255, 255, 0);
                dl->AddRectFilledMultiColor(ImVec2(n_min.x + inset, n_min.y + 1.0f),
                                            ImVec2(n_max.x - inset,
                                                   n_min.y + (n_max.y - n_min.y) * 0.5f),
                                            hi, hi, lo, lo);
            }
            // 左侧强调条：姓名框是"谁在说话"的最强信号，用主题强调色点一下比纯色块清楚。
            const ImU32 name_accent = gal::util::theme_to_imcol32(gal::ui::resolve_color(
                theme_, static_cast<int>(gal::ui::ThemeColor::AccentPrimary), 0u,
                name_el.style.text_alpha, name_el.style.opacity));
            // 条宽同时受圆角、内边距、框高约束：否则 radius=25 时条会压住姓名文字，
            // radius 接近框高时矩形纵向还会反转（ImGui 直接不画）。
            const float bar_w = std::max(
                3.0f, std::min({name_radius * 0.5f, name_pad_x * 0.4f, name_rect.h * 0.3f}));
            const float bar_inset_y = std::min(name_radius * 0.5f, name_rect.h * 0.25f);
            const float bar_x = n_min.x + bar_w * 0.55f;
            dl->AddRectFilled(ImVec2(bar_x, n_min.y + bar_inset_y),
                              ImVec2(bar_x + bar_w, n_max.y - bar_inset_y), name_accent,
                              bar_w * 0.5f);
            if (name_border_w > 0.0f) {
                dl->AddRect(n_min, n_max, name_border, name_radius, 0, name_border_w);
            }
        } else {
            // 点状引导线：从姓名右端 +8px 画到 0.455W，线在基线下方 6px。
            // 点直径 1.6px、点间隙 4.5px（1080 参考像素），末端停一只蝴蝶。
            const float line_y = name_text_y + name_font_size + ref_px(stage_h, 6.0f);
            const float start_x = name_text_x + speaker_w + ref_px(stage_h, 8.0f);
            const float end_x = stage_min_.x + stage_w * 0.455f + window_pos.x;
            const float dot_r = std::max(0.7f, ref_px(stage_h, 0.8f));
            const float dot_step = std::max(2.0f, ref_px(stage_h, 1.6f + 4.5f));
            const Channels name_ch = unpack(name_text_color);
            const ImU32 dot_col =
                with_alpha(name_text_color, static_cast<int>(name_ch.a * 0.55f + 0.5f));
            if (end_x > start_x + dot_step) {
                for (float x = start_x + dot_r; x < end_x - dot_r; x += dot_step) {
                    dl->AddCircleFilled(ImVec2(x, line_y), dot_r, dot_col, 6);
                }
                butterfly(dl, ImVec2(end_x, line_y), name_font_size * 1.1f,
                               with_alpha(name_text_color,
                                          static_cast<int>(name_ch.a * 0.70f + 0.5f)),
                               false);
            }
        }
        // 姓名文字走 add_text：作者配了描边/阴影时自动生效，默认等价普通 AddText。
        draw::add_text(dl, font, name_font_size, ImVec2(name_text_x, name_text_y),
                       name_text_color, state_->speaker,
                       text_fx_from_style(name_el.style, stage_h));
    }

    // 4) 对白文字：排版区、内边距、字号与行高全部由 kDialogueText 提供。
    //    元素被作者隐藏时整块跳过；这里不能用 return，否则会连带跳掉功能栏。
    if (state_ && !state_->text.empty() &&
        layout.element_or_default(gal::ui::ui_ids::kDialogueText).visible) {
        const std::size_t total_chars = utf8_char_count(state_->text);
        const std::size_t shown_chars = std::min<std::size_t>(
            total_chars, static_cast<std::size_t>(std::max(0.0f, revealed_chars_)));
        const std::size_t byte_end = utf8_byte_offset(state_->text, shown_chars);
        const std::string shown = state_->text.substr(0, byte_end);

        const gal::ui::UiElement& text_el =
            layout.element_or_default(gal::ui::ui_ids::kDialogueText);
        const gal::ui::PixelRect text_rect =
            gal::ui::resolve_rect(text_el, stage_w, stage_h);
        const float text_font_size =
            text_el.font_size > 0.0f ? gal::ui::stage_scale(text_el.font_size, stage_h)
                                     : gal::ui::auto_font_size(text_el.id, stage_h);
        const float pad_x = gal::ui::stage_scale(text_el.style.padding_x, stage_h);
        const float pad_y = gal::ui::stage_scale(text_el.style.padding_y, stage_h);
        const float line_height = text_font_size * text_el.line_spacing;
        // 宽度下限 1px：作者把排版区宽设成 0（自适应）时，负宽度会让 wrap_text
        // 每个字换一行，看起来像"文字竖排"，且不会有任何报错。
        const float text_wrap_w = std::max(text_rect.w - pad_x * 2.0f, 1.0f);
        const auto lines = wrap_text(shown, font, text_font_size, text_wrap_w);
        const ImU32 text_color = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, text_el.style.text_token, text_el.style.text_rgba,
            text_el.style.text_alpha, text_el.style.opacity));
        // 作者在 UiStyle 里配了描边/阴影时走 add_text_fx；默认（全 0）保留下面的
        // 参考图柔和投影，观感与改动前完全一致。
        const draw::TextFx text_fx = text_fx_from_style(text_el.style, stage_h);

        // text_align 在改造前根本没有实现（只有左对齐），设计器却提供了下拉框。
        // 逐行按对齐方式算起点，避免"预览居中、实机左对齐"的欺骗性控件。
        const float text_box_x = stage_min_.x + text_rect.x + window_pos.x;
        const float text_bottom = stage_min_.y + text_rect.bottom() + window_pos.y;
        float y = stage_min_.y + text_rect.y + pad_y + window_pos.y;
        for (const std::string& line : lines) {
            if (y + text_font_size > text_bottom - pad_y * 0.5f) {
                break; // 文字过多时不溢出排版区
            }
            const float line_w =
                font->CalcTextSizeA(text_font_size, std::numeric_limits<float>::max(), 0.0f,
                                    line.c_str()).x;
            // 传 text_rect.w（含内边距的整框宽）：aligned_text_x 内部会自己减 padding，
            // 传已经内缩过的 text_wrap_w 会再缩一次，居中/右对齐都会偏。
            const float line_x = gal::ui::aligned_text_x(text_el.text_align, text_box_x,
                                                         text_rect.w, line_w, pad_x);
            // 柔和投影：参考图是 2px 半径软阴影，不是 1px 硬描边。
            // 用「一次远偏移 + 三次近偏移」近似，避免 4 向描边那种脏边。
            // 作者配了描边/阴影时改走 add_text_fx（8 向描边 + 偏移阴影），跳过这套默认投影。
            if (text_fx.has_effect()) {
                draw::add_text_fx(dl, font, text_font_size, ImVec2(line_x, y), text_color, line,
                                  text_fx);
            } else {
                const float s2 = std::max(1.0f, ref_px(stage_h, 2.0f));
                const float s1 = std::max(0.7f, ref_px(stage_h, 1.0f));
                dl->AddText(font, text_font_size, ImVec2(line_x, y + s2), kDialogueShadowFar,
                            line.c_str(), line.c_str() + line.size());
                dl->AddText(font, text_font_size, ImVec2(line_x + s1, y + s1),
                            kDialogueShadowNear, line.c_str(), line.c_str() + line.size());
                dl->AddText(font, text_font_size, ImVec2(line_x - s1, y + s1),
                            kDialogueShadowNear, line.c_str(), line.c_str() + line.size());
                dl->AddText(font, text_font_size, ImVec2(line_x, y + s1), kDialogueShadowNear,
                            line.c_str(), line.c_str() + line.size());
                dl->AddText(font, text_font_size, ImVec2(line_x, y), text_color, line.c_str(),
                            line.c_str() + line.size());
            }
            y += line_height;
        }
    }

    // 5) 打字完成且等待推进时，右下角闪烁倒三角提示。
    if (state_ && state_->waiting_for_advance && typewriter_done() &&
        state_->pending_choices.empty() &&
        layout.element_or_default(gal::ui::ui_ids::kAdvanceHint).visible) {
        const gal::ui::UiElement& hint_el =
            layout.element_or_default(gal::ui::ui_ids::kAdvanceHint);
        const gal::ui::PixelRect hint_rect =
            gal::ui::resolve_rect(hint_el, stage_w, stage_h);
        const float blink = 0.55f + 0.45f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.0f);
        // 三角形大小直接取解算后的像素高度：resolve_rect 已经乘过阶段高，
        // 再套一次 scale_px 会在 1080p 下放大 1.5 倍（审计发现的重复缩放）。
        const float size = gal::ui::advance_tip_size(hint_el, stage_w, stage_h);
        const ImU32 tip_base =
            gal::util::theme_to_imcol32(gal::ui::resolve_color(
                theme_, hint_el.style.text_token, hint_el.style.text_rgba,
                hint_el.style.text_alpha, hint_el.style.opacity));
        const ImU32 tip_color = with_alpha(tip_base, static_cast<int>(90.0f + 150.0f * blink));
        // anchor=Center：rect 的中心就是三角形尖端的锚点。
        // 轻微上下浮动 + 圆形底托：静止的三角容易被当成装饰，动起来才像"等你点击"。
        const float bob = std::sin(static_cast<float>(ImGui::GetTime()) * 3.2f) * 1.5f;
        const ImVec2 tip(stage_min_.x + hint_rect.x + hint_rect.w * 0.5f + window_pos.x,
                         stage_min_.y + hint_rect.y + hint_rect.h * 0.5f + window_pos.y + bob);
        // 扁平样式（参考图）：这里是一只轻轻呼吸的小蝴蝶，不是三角形——
        // 圆底托 + 三角是旧胶囊时代的"等待点击"，会在浅色画面上显得很重。
        const float hint_radius = gal::ui::stage_scale(hint_el.style.radius_px, stage_h);
        const float hint_border = gal::ui::stage_scale(hint_el.style.border_width, stage_h);
        const bool flat_hint = unpack(gal::util::theme_to_imcol32(gal::ui::resolve_color(
                                  theme_, hint_el.style.fill_token, hint_el.style.fill_rgba,
                                  hint_el.style.fill_alpha, hint_el.style.opacity))).a == 0 &&
                              hint_radius <= 0.0f && hint_border <= 0.0f;
        if (flat_hint) {
            butterfly(dl, tip, size * 0.9f, tip_color, false);
        } else {
            // 底盘半径略小于三角外接尺寸：1.5 倍会超出对话框下沿（审查 2-2）。
            dl->AddCircleFilled(tip, size * 0.95f, IM_COL32(0, 0, 0, 46), 24);
            dl->AddCircle(tip, size * 0.95f, with_alpha(tip_color, 46), 24, 1.0f);
            dl->AddTriangleFilled(ImVec2(tip.x - size, tip.y - size * 0.6f),
                                  ImVec2(tip.x + size, tip.y - size * 0.6f),
                                  ImVec2(tip.x, tip.y + size * 0.8f), tip_color);
        }
    }

    // 6) 选项 UI：对话框上方垂直堆叠，DrawList 手绘 + 手动命中 + 键盘导航动效。
    // 命中框已在对话框段按 choice_hit_rects 重算（含 rise 偏移），这里只负责绘制，
    // 并复用同一 progress/rise，保证"画出来的按钮"与"能点中的矩形"逐帧一致。
    if (state_ && !state_->pending_choices.empty()) {
        const float progress = choice_progress_;
        const float rise = (1.0f - progress) * 12.0f;
        const auto fade = [&](ImU32 c) {
            Channels ch = unpack(c);
            ch.a = std::clamp(static_cast<int>(ch.a * progress + 0.5f), 0, 255);
            return pack(ch);
        };

        const std::size_t count = state_->pending_choices.size();
        const gal::ui::UiElement& list_el =
            layout.element_or_default(gal::ui::ui_ids::kChoiceList);
        // 按钮几何全部由 choice_item_rect 派生，运行时不再重算堆叠公式，
        // 保证绘制、命中与编辑器预览三处永远一致。
        const float button_radius = gal::ui::stage_scale(list_el.style.radius_px, stage_h);
        const float pad_x = gal::ui::stage_scale(list_el.style.padding_x, stage_h);
        const float label_font_size =
            list_el.font_size > 0.0f ? gal::ui::stage_scale(list_el.font_size, stage_h)
                                     : gal::ui::auto_font_size(list_el.id, stage_h);
        const float button_border_w =
            std::max(gal::ui::stage_scale(list_el.style.border_width, stage_h), 1.0f);
        // 常态色走 fill_*；悬停/键盘选中优先 hover_token，
        // 没配 hover token 时用常态色提亮，保留「总有可辨识高亮」的旧行为。
        const ImU32 button_fill = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, list_el.style.fill_token, list_el.style.fill_rgba,
            list_el.style.fill_alpha, list_el.style.opacity));
        // 自定义悬停色（token=-1 但 rgba 非全透明）此前被运行时忽略，
        // 导致"设计器里有悬停色、实机没有"。判定条件与设计器保持一致。
        const bool has_custom_hover = list_el.style.hover_token >= 0 ||
                                      (list_el.style.hover_rgba & 0xFFu) != 0u;
        const ImU32 button_hover =
            has_custom_hover
                ? gal::util::theme_to_imcol32(gal::ui::resolve_color(
                      theme_, list_el.style.hover_token, list_el.style.hover_rgba,
                      list_el.style.fill_alpha, list_el.style.opacity))
                : scaled_rgb(button_fill, 1.15f);
        const ImU32 button_border = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, list_el.style.border_token, list_el.style.border_rgba,
            list_el.style.border_alpha, list_el.style.opacity));
        const ImU32 button_text = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, list_el.style.text_token, list_el.style.text_rgba,
            list_el.style.text_alpha, list_el.style.opacity));
        // 选项文字的描边/阴影（作者主动开启；默认无效果，等价普通 AddText）。
        const draw::TextFx choice_fx = text_fx_from_style(list_el.style, stage_h);
        // 扁平（Summer Pockets 绶带）或经典（圆角 + 描边）由数据显式声明，
        // 渲染层不再用 radius/border 的数值反推作者意图。
        const bool flat_choice = gal::ui::is_flat(list_el.style.variant);
        // 底部操作提示仍贴着对话框上沿；选项组自身位置由 list 的 rect 决定。
        const float group_bottom = dialog_min_local.y - stage_h * 0.055f;
        // 不依赖 IMGUI_DEFINE_MATH_OPERATORS，手动换算窗口局部坐标。
        const ImVec2 mouse_local(ImGui::GetIO().MousePos.x - window_pos.x,
                                 ImGui::GetIO().MousePos.y - window_pos.y);
        const bool mouse_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);

        for (std::size_t i = 0; i < count; ++i) {
            const gal::ui::PixelRect item = gal::ui::choice_item_rect(
                list_el, stage_w, stage_h, static_cast<int>(i), static_cast<int>(count));
            // rise 仍作用在 y 上：选项组淡入时整体从下方 12px 上浮。
            const ImVec2 bmin_local(stage_min_.x + item.x, stage_min_.y + item.y + rise);
            const ImVec2 bmax_local(bmin_local.x + item.w, bmin_local.y + item.h);
            // 命中矩形来自 choice_hits_（对话框段重算），与这里的绘制矩形同源。
            const HitRect& hit = choice_hits_[i];

            const ImVec2 bmin(bmin_local.x + window_pos.x, bmin_local.y + window_pos.y);
            const ImVec2 bmax(bmax_local.x + window_pos.x, bmax_local.y + window_pos.y);
            const bool hovered = hit.contains(mouse_local);
            const bool focused = hovered || (static_cast<int>(i) == keyboard_selected_);
            const bool pressed = hovered && mouse_down;

            // 按下态：以按钮中心缩放 0.98（仅视觉，命中仍用原矩形）。
            ImVec2 dbmin = bmin, dbmax = bmax;
            if (pressed) {
                const float cx = (bmin.x + bmax.x) * 0.5f;
                const float cy = (bmin.y + bmax.y) * 0.5f;
                const float hw = (bmax.x - bmin.x) * 0.49f;
                const float hh = (bmax.y - bmin.y) * 0.49f;
                dbmin = ImVec2(cx - hw, cy - hh);
                dbmax = ImVec2(cx + hw, cy + hh);
            }

            const std::string& label = state_->pending_choices[i].text;
            const float label_w = font->CalcTextSizeA(label_font_size, std::numeric_limits<float>::max(),
                                                      0.0f, label.c_str()).x;
            const float text_y = dbmin.y + (item.h - label_font_size) * 0.5f;

            if (flat_choice) {
                // Summer Pockets 绶带：竖向三段渐变 + 左右 6% 宽度淡出，
                // 顶/底各 1px 亮暗边，两端各一只蝴蝶（均为参考图采样值）。
                // 文字不再加投影重影，字号按数据再乘 0.92（实测参考约 22–24px）。
                const float bright = focused ? 1.15f : 1.0f;
                const float flat_font = label_font_size * 0.92f;
                const float flat_label_w =
                    font->CalcTextSizeA(flat_font, std::numeric_limits<float>::max(), 0.0f,
                                        label.c_str()).x;
                const float flat_text_y = bmin.y + (item.h - flat_font) * 0.5f;

                // 把「出现动画 alpha」与「水平端点衰减」合并成一次乘算。
                const auto shade = [&](ImU32 c, float k) {
                    Channels ch = unpack(c);
                    ch.a = std::clamp(static_cast<int>(ch.a * progress * k + 0.5f), 0, 255);
                    return pack(ch);
                };
                const ImU32 top = scaled_rgb(kChoiceTopColor, bright);
                const ImU32 mid = scaled_rgb(kChoiceMidColor, bright);
                const ImU32 bottom = scaled_rgb(kChoiceBottomColor, bright);
                const float edge_w = (bmax.x - bmin.x) * 0.06f;
                const float ymid = bmin.y + (bmax.y - bmin.y) * 0.5f;
                // 一段矩形：上下两色 + 左右两端各自 alpha 系数（0=完全淡出）。
                const auto band = [&](float xa, float xb, float ya, float yb, ImU32 ct, ImU32 cb,
                                      float ka, float kb) {
                    dl->AddRectFilledMultiColor(ImVec2(xa, ya), ImVec2(xb, yb), shade(ct, ka),
                                                shade(ct, kb), shade(cb, kb), shade(cb, ka));
                };
                const float xs[4] = {bmin.x, bmin.x + edge_w, bmax.x - edge_w, bmax.x};
                band(xs[0], xs[1], bmin.y, ymid, top, mid, 0.0f, 1.0f);
                band(xs[1], xs[2], bmin.y, ymid, top, mid, 1.0f, 1.0f);
                band(xs[2], xs[3], bmin.y, ymid, top, mid, 1.0f, 0.0f);
                band(xs[0], xs[1], ymid, bmax.y, mid, bottom, 0.0f, 1.0f);
                band(xs[1], xs[2], ymid, bmax.y, mid, bottom, 1.0f, 1.0f);
                band(xs[2], xs[3], ymid, bmax.y, mid, bottom, 1.0f, 0.0f);

                // 顶部亮边 / 底部暗边：同样两端淡出，避免出现硬切角。
                const float eh = std::max(1.0f, ref_px(stage_h, 1.0f));
                const ImU32 edge_top = scaled_rgb(kChoiceEdgeTopColor, bright);
                const ImU32 edge_bottom = scaled_rgb(kChoiceEdgeBottomColor, bright);
                band(xs[0], xs[1], bmin.y, bmin.y + eh, edge_top, edge_top, 0.0f, 1.0f);
                band(xs[1], xs[2], bmin.y, bmin.y + eh, edge_top, edge_top, 1.0f, 1.0f);
                band(xs[2], xs[3], bmin.y, bmin.y + eh, edge_top, edge_top, 1.0f, 0.0f);
                band(xs[0], xs[1], bmax.y - eh, bmax.y, edge_bottom, edge_bottom, 0.0f, 1.0f);
                band(xs[1], xs[2], bmax.y - eh, bmax.y, edge_bottom, edge_bottom, 1.0f, 1.0f);
                band(xs[2], xs[3], bmax.y - eh, bmax.y, edge_bottom, edge_bottom, 1.0f, 0.0f);

                // 两侧蝴蝶：尺寸 = 条带高 × 0.75，中心距端点 1.35 × 条带高。
                const float wing = item.h * 0.75f;
                const ImU32 wing_col =
                    shade(scaled_rgb(kChoiceButterflyColor, focused ? 1.25f : 1.0f), 1.0f);
                const float cy = (bmin.y + bmax.y) * 0.5f;
                butterfly(dl, ImVec2(bmin.x + item.h * 1.35f, cy), wing, wing_col, false);
                butterfly(dl, ImVec2(bmax.x - item.h * 1.35f, cy), wing, wing_col, true);

                // 文字居中（尊重作者改过的对齐；padding 兜底防贴边）。
                const float flat_pad = std::max(pad_x, stage_w * 0.02f);
                const float label_x = gal::ui::aligned_text_x(
                    list_el.text_align, bmin.x, item.w, flat_label_w, flat_pad);
                // 长选项文案裁到绶带横向范围内，不越出左右（蝴蝶在裁剪区外已画完）。
                dl->PushClipRect(ImVec2(bmin.x, bmin.y), ImVec2(bmax.x, bmax.y), true);
                draw::add_text(dl, font, flat_font, ImVec2(label_x, flat_text_y),
                               shade(button_text, 1.0f), label, choice_fx);
                dl->PopClipRect();
            } else {
                const ImU32 fill = fade(focused ? button_hover : button_fill);
                const ImU32 border = fade(focused
                                              ? with_alpha(scaled_rgb(button_border, 1.10f), 255)
                                              : button_border);
                // 投影让按钮"离底板更近"，悬停时才有可点感。
                dl->AddRectFilled(ImVec2(dbmin.x, dbmin.y + 3.0f),
                                  ImVec2(dbmax.x, dbmax.y + 3.0f), IM_COL32(0, 0, 0, 60),
                                  button_radius);
                dl->AddRectFilled(dbmin, dbmax, fill, button_radius);
                dl->AddRect(dbmin, dbmax, border, button_radius, 0,
                            focused ? button_border_w + 1.0f : button_border_w);

                // 悬停 / 键盘选中：左侧 3px 强调色竖条。
                if (focused) {
                    dl->AddRectFilled(ImVec2(dbmin.x, dbmin.y + 4.0f),
                                      ImVec2(dbmin.x + 3.0f, dbmax.y - 4.0f),
                                      fade(button_border), 1.5f);
                }

                const std::string prefix = std::to_string(i + 1) + ". ";
                const float prefix_w = font->CalcTextSizeA(label_font_size, std::numeric_limits<float>::max(),
                                                           0.0f, prefix.c_str()).x;
                // 序号与文本作为一个整体按 text_align 摆放：
                //   Center -> 序号贴左、文本居中（保持旧观感）
                //   Left   -> "1. 文本" 从左边距开始
                //   Right  -> 整体贴右
                const float group_w = prefix_w + label_w;
                float prefix_x = dbmin.x + pad_x;
                if (list_el.text_align == gal::ui::UiTextAlign::Center) {
                    prefix_x = dbmin.x + pad_x;
                } else if (list_el.text_align == gal::ui::UiTextAlign::Right) {
                    prefix_x = dbmax.x - pad_x - group_w;
                }
                draw::add_text(dl, font, label_font_size, ImVec2(prefix_x, text_y),
                               fade(button_text), prefix, choice_fx);
                const float label_x =
                    list_el.text_align == gal::ui::UiTextAlign::Center
                        ? std::max(prefix_x + prefix_w + pad_x,
                                   dbmin.x + (dbmax.x - dbmin.x - label_w) * 0.5f)
                        : prefix_x + prefix_w;
                draw::add_text(dl, font, label_font_size, ImVec2(label_x, text_y),
                               fade(button_text), label, choice_fx);
            }
        }

        // 参考图里没有操作提示：只在玩家用过上下键后的 2 秒内出现，
        // 最后 0.4 秒淡出，避免常驻干扰画面。
        const double now = ImGui::GetTime();
        if (now < choice_hint_until_) {
            const float remain = static_cast<float>(choice_hint_until_ - now);
            const float hint_alpha = std::clamp(remain / 0.4f, 0.0f, 1.0f);
            const std::string hint = "↑↓ 选择 · Enter 确认";
            const float hint_font_size = std::clamp(stage_h * 0.024f, 10.0f, 15.0f);
            const float hint_w =
                font->CalcTextSizeA(hint_font_size, std::numeric_limits<float>::max(), 0.0f,
                                    hint.c_str()).x;
            dl->AddText(font, hint_font_size,
                        ImVec2(center_local.x - hint_w * 0.5f + window_pos.x,
                               group_bottom + stage_h * 0.006f + rise + window_pos.y),
                        with_alpha(IM_COL32(180, 190, 205, 255),
                                   static_cast<int>(210.0f * hint_alpha * progress + 0.5f)),
                        hint.c_str(), hint.c_str() + hint.size());
        }
    }

    // 命中矩形每帧无条件清空（与 choice_hits_ 同一模式）：把 hud.quickbar
    // 设成 visible=false 后，若把 clear 放进 if(visible) 内部，上一帧的矩形会残留，
    // 点击空白处仍会触发已隐藏按钮的动作（幽灵命中）。
    hud_hits_.clear();

    // 7) 游戏内功能栏：显式按钮，鼠标可点。
    // 行业惯例是"菜单栏必须可见"——只留快捷键，玩家在第一次进游戏时根本不知道能存档。
    // 几何与配色来自 UiLayout 的 hud.quickbar；按钮数量、文案与动作来自
    // layout.hud_buttons（作者可配置，未配置时回退内置默认 12 项）。
    if (layout.element_or_default(gal::ui::ui_ids::kHudQuickbar).visible) {
        const gal::ui::UiElement& bar =
            layout.element_or_default(gal::ui::ui_ids::kHudQuickbar);
        const gal::ui::PixelRect bar_rect = gal::ui::resolve_rect(bar, stage_w, stage_h);
        const ImVec2 b_min(stage_min_.x + bar_rect.x + window_pos.x,
                           stage_min_.y + bar_rect.y + window_pos.y);
        const ImVec2 b_max(b_min.x + bar_rect.w, b_min.y + bar_rect.h);
        const float bar_radius = gal::ui::stage_scale(bar.style.radius_px, stage_h);

        const ImU32 bar_fill = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, bar.style.fill_token, bar.style.fill_rgba, bar.style.fill_alpha,
            bar.style.opacity));
        const ImU32 bar_border = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, bar.style.border_token, bar.style.border_rgba, bar.style.border_alpha,
            bar.style.opacity));
        const ImU32 bar_text = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, bar.style.text_token, bar.style.text_rgba, bar.style.text_alpha,
            bar.style.opacity));
        const ImU32 bar_hover = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, bar.style.hover_token, bar.style.hover_rgba, bar.style.fill_alpha,
            bar.style.opacity));
        const ImU32 bar_accent = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, static_cast<int>(gal::ui::ThemeColor::AccentPrimary), 0u, 1.0f,
            bar.style.opacity));
        const float bar_border_w = gal::ui::stage_scale(bar.style.border_width, stage_h);
        // 功能栏文字的描边/阴影。默认无效果时各处沿用既有的 1px 硬投影（零回归）。
        const draw::TextFx bar_fx = text_fx_from_style(bar.style, stage_h);

        // Summer Pockets 扁平样式：无填充、无边框、无圆角时不画胶囊底板，
        // 改为"图标 + 图标下方小字"的裸排布（参考截图底部功能栏）。
        // 作者配回填充色/描边/圆角时走旧胶囊分支。
        const bool flat_hud = unpack(bar_fill).a == 0 && bar_border_w <= 0.0f &&
                              bar_radius <= 0.0f;
        if (!flat_hud) {
            dl->AddRectFilled(ImVec2(b_min.x, b_min.y + 4.0f), ImVec2(b_max.x, b_max.y + 5.0f),
                              IM_COL32(0, 0, 0, 70), bar_radius);
            dl->AddRectFilled(b_min, b_max, bar_fill, bar_radius);
            if (bar_border_w > 0.0f) {
                dl->AddRect(b_min, b_max, bar_border, bar_radius, 0, bar_border_w);
            }
        }

        const float bar_font = bar.font_size > 0.0f
                                   ? gal::ui::stage_scale(bar.font_size, stage_h)
                                   : gal::ui::auto_font_size(bar.id, stage_h);
        const ImVec2 mouse_local(ImGui::GetIO().MousePos.x - window_pos.x,
                                 ImGui::GetIO().MousePos.y - window_pos.y);
        const float btn_radius = std::max(bar_radius * 0.55f, 3.0f);

        // 未注入回调时（例如舞台预览面板）不显示 hover、不设手型光标：
        // 让"不可点"在视觉上也是诚实的，而不是看起来能点、点了没反应。
        const bool interactive = static_cast<bool>(hud_handler_);
        // 按钮数量 / 文案 / 动作全部来自 layout.hud_buttons（作者可配置）；
        // 未配置时 hud_button_count(layout) 回退内置默认 12 项。
        const int count = gal::ui::hud_button_count(layout);

        // 运行时隐藏「返回」（引擎无历史回退，画出来只是个点了没反应的灰格）：
        // 先扫描出运行时真正要画的按钮下标，再让这些按钮重新均分整条栏（不给 Back
        // 留空格）。skip 集合与等分 count（draw_count）必须一致，否则矩形会错位。
        // 设计器「界面设计」预览不走这里（仍显示完整 12 项，供作者配置）。
        // draw_indices 容量取固定上限（按钮数由数据决定，内置默认 12 项，64 富余）。
        // 不能用 hud_button_count() 做数组长度——它是运行时函数，不是编译期常量。
        int draw_indices[64];
        int draw_count = 0;
        for (int i = 0; i < count; ++i) {
            if (gal::ui::hud_button_runtime_hidden(gal::ui::hud_button_action(layout, i)))
                continue;
            draw_indices[draw_count++] = i;
        }

        // 命中框与绘制矩形同源：按「运行时实际显示」的按钮算矩形（已剔除 Back、
        // 重新等分）。命中列表再过滤掉占位/禁用项。命中不再依赖副作用累积。
        const std::vector<gal::ui::PixelRect> hit_rects =
            gal::ui::hud_hit_rects(bar, stage_w, stage_h, draw_count);

        for (int di = 0; di < draw_count; ++di) {
            const int i = draw_indices[di];
            const gal::ui::HudButtonAction hud_button =
                gal::ui::hud_button_action(layout, i);
            const HudAction action = to_hud_action(hud_button);
            const char* label = gal::ui::hud_button_label(layout, i);
            // 用 di（显示序号）+ draw_count 取等分矩形：Back 被剔除后其余按钮重新均分。
            const gal::ui::PixelRect item =
                gal::ui::hud_button_rect(bar, stage_w, stage_h, di, draw_count);
            if (item.w <= 0.0f) continue;
            // 命中用窗口局部坐标（click_hud 直接比较）；绘制要加 window_pos ——
            // 之前只给胶囊底加了 window_pos，按钮在非 (0,0) 宿主里会整体偏移被裁掉。
            const ImVec2 local_min(stage_min_.x + item.x, stage_min_.y + item.y);
            const ImVec2 local_max(local_min.x + item.w, local_min.y + item.h);
            const ImVec2 screen_min(local_min.x + window_pos.x, local_min.y + window_pos.y);
            const ImVec2 screen_max(screen_min.x + item.w, screen_min.y + item.h);
            // 占位（None）按钮不可点、不注册命中：点了不该有任何反应，
            // 更不能因为它映射到 Hide 而误把界面藏起来。
            // （Back 已在 draw_indices 里被整体跳过，不会走到这里。）
            const bool disabled = hud_button == gal::ui::HudButtonAction::None;
            if (!disabled && di < static_cast<int>(hit_rects.size())) {
                const gal::ui::PixelRect& hit = hit_rects[di];
                hud_hits_.push_back({HitRect{ImVec2(stage_min_.x + hit.x, stage_min_.y + hit.y),
                                             ImVec2(stage_min_.x + hit.right(),
                                                    stage_min_.y + hit.bottom())},
                                     action});
            }

            // （「返回」已在 draw_indices 阶段整体跳过，运行时不再绘制、不留空格。）
            const bool hovered = interactive && !disabled &&
                                 mouse_local.x >= local_min.x && mouse_local.x <= local_max.x &&
                                 mouse_local.y >= local_min.y && mouse_local.y <= local_max.y;
            const bool active = (action == HudAction::Auto && auto_mode_) ||
                                (action == HudAction::Skip && skip_active_);

            if (flat_hud) {
                // 扁平样式：悬停只给一层极淡的底色反馈，激活用强调色 + 底部横线。
                if (hovered) {
                    const ImU32 hover_col = unpack(bar_hover).a > 0
                                                ? with_alpha(bar_hover, 48)
                                                : with_alpha(bar_text, 36);
                    dl->AddRectFilled(screen_min, screen_max, hover_col, 4.0f);
                }
                // 图标带在上、标签贴底（参考图：图标 0.948..0.976H、标签 0.982..0.992H）。
                // 标签字号直接取 bar_font——旧的 ×0.62 是字偏大的根因。
                const float icon_size = item.h * 0.40f;
                const float icon_cy = screen_min.y + item.h * 0.38f;
                const int bar_text_alpha = unpack(bar_text).a;
                const ImU32 base_col =
                    active ? bar_accent
                           : with_alpha(bar_text, static_cast<int>(
                                                      bar_text_alpha * (hovered ? 1.0f : 0.92f)));
                const ImU32 icon_col = disabled ? scaled_rgb(base_col, 0.45f) : base_col;
                draw_hud_icon(dl, hud_icon_index(hud_button),
                              ImVec2((screen_min.x + screen_max.x) * 0.5f, icon_cy),
                              icon_size, icon_col);
                const float flat_text_w =
                    font->CalcTextSizeA(bar_font, std::numeric_limits<float>::max(), 0.0f,
                                        label).x;
                const ImVec2 flat_pos(
                    (screen_min.x + screen_max.x - flat_text_w) * 0.5f,
                    screen_max.y - bar_font - gal::ui::stage_scale(2.0f, stage_h));
                const ImU32 flat_text_col =
                    disabled ? scaled_rgb(bar_text, 0.45f) : (active ? bar_accent : bar_text);
                // 文案裁剪保护：作者调大 font_size / 加长文案 / 缩窄 bar_w 时，
                // 文字可能横向溢出压到邻格。裁到本格矩形内（与对白文字的显式 break 保护一致），
                // 而不是任其溢出。图标不受影响（在裁剪区外单独画）。
                dl->PushClipRect(ImVec2(screen_min.x, screen_min.y),
                                 ImVec2(screen_max.x, screen_max.y), true);
                if (bar_fx.has_effect()) {
                    // 作者配了描边/阴影：走统一特效路径，不再叠默认 1px 硬投影。
                    draw::add_text_fx(dl, font, bar_font, flat_pos, flat_text_col,
                                      label, bar_fx);
                } else {
                    dl->AddText(font, bar_font, ImVec2(flat_pos.x + 1.0f, flat_pos.y + 1.0f),
                                IM_COL32(0, 0, 0, 110), label, nullptr);
                    dl->AddText(font, bar_font, flat_pos, flat_text_col,
                                label, nullptr);
                }
                dl->PopClipRect();
                if (active) {
                    const float cx = (screen_min.x + screen_max.x) * 0.5f;
                    dl->AddRectFilled(ImVec2(cx - item.w * 0.25f, screen_max.y),
                                      ImVec2(cx + item.w * 0.25f, screen_max.y + 2.0f),
                                      bar_accent, 1.0f);
                }
                if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                continue;
            }

            if (hovered) {
                dl->AddRectFilled(screen_min, screen_max, bar_hover, btn_radius);
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
            if (active) {
                // 激活态：强调色文字 + 底部小圆点，和 hover 的底色区分开。
                dl->AddCircleFilled(ImVec2((screen_min.x + screen_max.x) * 0.5f,
                                           screen_max.y - 4.0f),
                                    2.5f, bar_accent, 12);
            }

            const float text_w =
                font->CalcTextSizeA(bar_font, std::numeric_limits<float>::max(), 0.0f, label).x;
            const ImVec2 text_pos((screen_min.x + screen_max.x - text_w) * 0.5f,
                                  screen_min.y + (item.h - bar_font) * 0.5f);
            if (bar_fx.has_effect()) {
                draw::add_text_fx(dl, font, bar_font, text_pos,
                                  disabled ? scaled_rgb(bar_text, 0.45f)
                                           : (active ? bar_accent : bar_text),
                                  label, bar_fx);
            } else {
                dl->AddText(font, bar_font, ImVec2(text_pos.x + 1.0f, text_pos.y + 1.0f),
                            IM_COL32(0, 0, 0, 100), label, nullptr);
                dl->AddText(font, bar_font, text_pos,
                            disabled ? scaled_rgb(bar_text, 0.45f)
                                     : (active ? bar_accent : bar_text),
                            label, nullptr);
            }
        }
    }

    // 8) 右侧竖排快捷列：4 项纵向等分、文字右对齐、图标在文字左侧。
    // 与功能栏同构：几何来自 rail_button_rect，命中区就是格子本身。
    // 同样无条件清空：hud.rail 设 visible=false 后不能残留上一帧命中。
    rail_hits_.clear();
    if (layout.element_or_default(gal::ui::ui_ids::kHudRail).visible) {
        const gal::ui::UiElement& rail =
            layout.element_or_default(gal::ui::ui_ids::kHudRail);
        const gal::ui::PixelRect rail_rect = gal::ui::resolve_rect(rail, stage_w, stage_h);
        const ImVec2 r_min(stage_min_.x + rail_rect.x + window_pos.x,
                           stage_min_.y + rail_rect.y + window_pos.y);
        const ImVec2 r_max(r_min.x + rail_rect.w, r_min.y + rail_rect.h);
        const float rail_radius = gal::ui::stage_scale(rail.style.radius_px, stage_h);
        const float rail_border_w = gal::ui::stage_scale(rail.style.border_width, stage_h);

        const ImU32 rail_fill = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, rail.style.fill_token, rail.style.fill_rgba, rail.style.fill_alpha,
            rail.style.opacity));
        const ImU32 rail_border = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, rail.style.border_token, rail.style.border_rgba, rail.style.border_alpha,
            rail.style.opacity));
        const ImU32 rail_text = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, rail.style.text_token, rail.style.text_rgba, rail.style.text_alpha,
            rail.style.opacity));
        const ImU32 rail_hover = gal::util::theme_to_imcol32(gal::ui::resolve_color(
            theme_, rail.style.hover_token, rail.style.hover_rgba, rail.style.fill_alpha,
            rail.style.opacity));

        // 作者配回填充/边框/圆角时走旧胶囊分支，否则保持裸图标 + 文字。
        const bool flat_rail = unpack(rail_fill).a == 0 && rail_border_w <= 0.0f &&
                               rail_radius <= 0.0f;
        if (!flat_rail) {
            dl->AddRectFilled(ImVec2(r_min.x, r_min.y + 4.0f),
                              ImVec2(r_max.x, r_max.y + 5.0f), IM_COL32(0, 0, 0, 70),
                              rail_radius);
            dl->AddRectFilled(r_min, r_max, rail_fill, rail_radius);
            if (rail_border_w > 0.0f) {
                dl->AddRect(r_min, r_max, rail_border, rail_radius, 0, rail_border_w);
            }
        }

        const float rail_font = rail.font_size > 0.0f
                                    ? gal::ui::stage_scale(rail.font_size, stage_h)
                                    : gal::ui::auto_font_size(rail.id, stage_h);
        const float rail_pad_x = gal::ui::stage_scale(rail.style.padding_x, stage_h);
        const ImVec2 mouse_local(ImGui::GetIO().MousePos.x - window_pos.x,
                                 ImGui::GetIO().MousePos.y - window_pos.y);
        const bool interactive = static_cast<bool>(rail_handler_);
        const int count = gal::ui::rail_button_count();
        // 命中框与绘制矩形同源：rail_hit_rects 一次性算出 4 格（含禁用的语音项），
        // 命中列表再过滤掉 Voice。与功能栏同一套做法，不依赖绘制分支的副作用累积。
        const std::vector<gal::ui::PixelRect> hit_rects =
            gal::ui::rail_hit_rects(rail, stage_w, stage_h);

        for (int i = 0; i < count; ++i) {
            if (i >= static_cast<int>(sizeof(kRailActions) / sizeof(kRailActions[0]))) break;
            const gal::ui::PixelRect item =
                gal::ui::rail_button_rect(rail, stage_w, stage_h, i, count);
            if (item.w <= 0.0f || item.h <= 0.0f) continue;
            const ImVec2 local_min(stage_min_.x + item.x, stage_min_.y + item.y);
            const ImVec2 local_max(local_min.x + item.w, local_min.y + item.h);
            const ImVec2 screen_min(local_min.x + window_pos.x, local_min.y + window_pos.y);
            const ImVec2 screen_max(screen_min.x + item.w, screen_min.y + item.h);
            const RailAction action = kRailActions[i];
            // 语音（Voice）尚未接音频：点了几无反应却呈现为可点，是"假可点"。
            // 参照 HUD Back 的禁用观感——降亮度、不 hover 高亮、不设手型光标，
            // 并且不注册命中。枚举值与等分布局都不动。
            const bool disabled = action == RailAction::Voice;
            if (!disabled && i < static_cast<int>(hit_rects.size())) {
                const gal::ui::PixelRect& hit = hit_rects[i];
                rail_hits_.push_back(
                    {HitRect{ImVec2(stage_min_.x + hit.x, stage_min_.y + hit.y),
                             ImVec2(stage_min_.x + hit.right(), stage_min_.y + hit.bottom())},
                     action});
            }

            const bool hovered = interactive && !disabled &&
                                 mouse_local.x >= local_min.x &&
                                 mouse_local.x <= local_max.x && mouse_local.y >= local_min.y &&
                                 mouse_local.y <= local_max.y;
            if (!flat_rail && hovered) {
                const ImU32 hover_col = unpack(rail_hover).a > 0
                                            ? with_alpha(rail_hover, 48)
                                            : with_alpha(rail_text, 36);
                dl->AddRectFilled(screen_min, screen_max, hover_col, rail_radius * 0.55f);
            }

            // 非悬停 78% 亮度、悬停 100%（参考图右列常态偏灰）。
            // 锁定态用强调色常亮：否则玩家不知道"点了不推进"是因为锁了。
            const bool rail_active = (action == RailAction::Lock && locked_);
            // 禁用项 45% 亮度（与 HUD Back 的禁用观感一致）；常态 78%、悬停 100%。
            const ImU32 col = disabled
                                  ? scaled_rgb(rail_text, 0.45f)
                                  : rail_active
                                        ? gal::util::theme_to_imcol32(gal::ui::resolve_color(
                                              theme_, static_cast<int>(gal::ui::ThemeColor::AccentPrimary),
                                              0u, 1.0f, rail.style.opacity))
                                        : (hovered ? rail_text : scaled_rgb(rail_text, 0.78f));
            const char* label = gal::ui::rail_button_label(i);
            const float text_w =
                font->CalcTextSizeA(rail_font, std::numeric_limits<float>::max(), 0.0f,
                                    label).x;
            const float text_x =
                gal::ui::aligned_text_x(rail.text_align, screen_min.x, item.w, text_w,
                                        rail_pad_x);
            const float text_y = screen_min.y + (item.h - rail_font) * 0.5f;
            const float icon_size = item.h * 0.55f;
            const float icon_gap = ref_px(stage_h, 6.0f);
            const ImVec2 icon_center(text_x - icon_gap - icon_size * 0.5f,
                                     (screen_min.y + screen_max.y) * 0.5f);
            draw_rail_icon(dl, i, icon_center, icon_size, col);
            draw::add_text(dl, font, rail_font, ImVec2(text_x, text_y), col,
                           gal::ui::rail_button_label(i), text_fx_from_style(rail.style, stage_h));
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    }

    // 收尾：光标推进到舞台下方，保证窗口后续内容排版正确。
    ImGui::SetCursorScreenPos(ImVec2(cursor_screen.x, p_max.y + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
}

} // namespace gal::game
