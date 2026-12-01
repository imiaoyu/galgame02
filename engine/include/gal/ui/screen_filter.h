// =============================================================================
// gal/ui/screen_filter.h — 全屏滤镜后处理模块（header-only / 确定性 / 零依赖）
//
// 目的：把已 PoC 验证的滤镜算法（poc/filter_poc/filter.cpp，纯 CPU 等价算法）
//       重构为可复用、可单测的纯函数模块，供 RuntimeStage 施加到舞台画面。
//       生产环境最终形态是 FBO + 片元着色器（GPU）；本模块先以 CPU 等价算法
//       把滤镜的数学/参数与视觉调对（GPU shader 是同样算法的并行版）。
//
// ★ 核心契约（确定性）
//   所有滤镜是 output = filter(input, params) 的纯函数：
//     - 无跨帧累积状态、无随机；同输入同参数 -> 逐字节唯一确定输出。
//     - 参数（强度/系数/核）由宿主一次性注入（ScreenFilterSettings），
//       draw 每帧只读，不随时间/帧号漂移 -> 存档读档 / 回看可复现同一画面。
//
// ★ 两条落地路线（见 runtime_stage.cpp 的接入）
//   路线甲（便宜，零回读）：暗角用 DrawList 径向叠层；色偏用背景/立绘 tint
//     逐通道乘（AddImage 的 tint_col 就是硬件逐通道乘）。本模块只提供数学
//     （vignette_factor / 归一化 tint），叠层与 tint 的 ImGui 发射在 runtime_stage。
//   路线乙（需回读）：模糊 / 景深对背景纹理做 CPU 卷积（gaussian_blur_rgba /
//     depth_of_field_rgba），复用场景转场那套「回读 -> CPU 处理 -> 上传工作纹理」。
//
// ★ 设计约束
//   - 纯 C++17，header-only，不依赖 ImGui / SDL / Skia / 图像格式；
//     输入输出都是裸 RGBA8（width*height*4，行主序、上到下）。
//   - 模糊/景深把结果写到独立输出缓冲，不改输入（可安全重复调用）。
// =============================================================================

#ifndef GAL_UI_SCREEN_FILTER_H_
#define GAL_UI_SCREEN_FILTER_H_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gal {
namespace ui {

// ---------------------------------------------------------------------------
// 滤镜参数（确定性来源：宿主注入，draw 每帧只读）。
//   默认值 = 「极轻微 / 关闭」，不改变现有观感；按需打开。
// ---------------------------------------------------------------------------
struct ScreenFilterSettings {
    // 暗角 vignette（路线甲）。四角压暗，中心不变。
    // ★ 默认关闭。根因已定位：add_vignette_overlay 用 PrimWriteVtx 自绘径向渐变，但本版
    //   ImGui 的 PrimWriteVtx/PrimReserve 不会为 PushTextureID 切换出独立 draw command，
    //   顶点仍落在上一个 AddImage（背景图）的命令里 -> 采样背景图 texel 铺满整个渐变，
    //   把背景/立绘冲淡成青色椭圆+网格线条。PushTextureID(字体图集)+GetFontTexUvWhitePixel
    //   UV 两轮修复均无效（VIG_ON.png 复测仍冲淡）。故默认关闭，画面恢复正常；
    //   暗角待改用预渲染径向渐变纹理（AddImage 一次绘制）后再启用。
    bool  vignette_enabled = false;
    float vignette_strength = 0.50f;  // 0=关闭，1=角点全黑；默认温和值
    float vignette_inner   = 0.35f;   // 内圈起点（中心不变区，PoC 一致）
    float vignette_outer   = 0.95f;   // 外圈终点（角点最暗，PoC 一致）

    // 色偏 color grade（路线甲）。逐通道乘系数，1.0=不变。
    bool  grade_enabled = false;
    float grade_r = 1.0f;
    float grade_g = 1.0f;
    float grade_b = 1.0f;
    //   暖色档（PoC 暖黄）：grade_r=1.18 grade_g=1.02 grade_b=0.80
    //   冷色档：        grade_r=0.85 grade_g=0.95 grade_b=1.15

    // 背景模糊（路线乙）。对背景纹理做高斯模糊。
    bool  blur_enabled = false;
    int   blur_radius  = 3;           // 高斯核半径（像素，工作分辨率下）
    float blur_sigma   = 2.0f;

    // 背景景深 DOF（路线乙）。上部清晰、下部模糊（焦点偏上）。
    bool  dof_enabled  = false;
    float dof_focus    = 0.18f;       // 焦点归一化 y（0 顶 -> 1 底），PoC 一致
};

// ---------------------------------------------------------------------------
// 暗角：smoothstep 软过渡 + 距离压暗（与 PoC vignette() 同一公式）。
//   d_norm：像素到画面中心的距离 / 半对角线（0 中心 -> ~1 角）。
//   返回亮度乘子（1=不变，越小越暗）。
// ---------------------------------------------------------------------------
inline float filter_smoothstep(float edge0, float edge1, float x) {
    float t = std::min(1.0f, std::max(0.0f, (x - edge0) / (edge1 - edge0)));
    return t * t * (3.0f - 2.0f * t);
}

inline float vignette_factor(float d_norm, float strength,
                             float inner, float outer) {
    const float ss = filter_smoothstep(inner, outer, d_norm);
    return 1.0f - strength * ss;
}

// ---------------------------------------------------------------------------
// 色偏 color grade：把 (r,g,b) 逐通道乘系数并 clamp 到 0..255。
//   另提供 normalized_grade：因为 GPU/ImGui 的 tint 乘子被 cap 到 1.0，
//   无法直接乘 >1；把 (kr,kg,kb) 按最大分量归一到 <=1，保持 R:G:B 相对比例
//   （整体略压暗但色相偏移正确），即可用 tint_col 做硬件逐通道乘。
// ---------------------------------------------------------------------------
inline void grade_pixel(float& r, float& g, float& b,
                        float kr, float kg, float kb) {
    r = std::min(255.0f, std::max(0.0f, r * kr));
    g = std::min(255.0f, std::max(0.0f, g * kg));
    b = std::min(255.0f, std::max(0.0f, b * kb));
}

inline void normalized_grade(float kr, float kg, float kb,
                             float& nr, float& ng, float& nb) {
    const float m = std::max(kr, std::max(kg, kb));
    if (m <= 0.0f) { nr = ng = nb = 1.0f; return; }
    nr = kr / m; ng = kg / m; nb = kb / m;
}

// ---------------------------------------------------------------------------
// 高斯核（PoC make_gauss_kernel）：归一化，保证模糊后整体亮度不变。
// ---------------------------------------------------------------------------
inline std::vector<float> make_gauss_kernel(int radius, float sigma) {
    const int size = 2 * radius + 1;
    std::vector<float> k(size);
    float sum = 0.0f;
    for (int i = -radius; i <= radius; ++i) {
        const float v = std::exp(-(float(i) * float(i)) / (2.0f * sigma * sigma));
        k[i + radius] = v;
        sum += v;
    }
    for (float& v : k) v /= sum;
    return k;
}

// 单方向卷积（横向或纵向），float RGB 中间缓冲。
inline void convolve_axis(const std::vector<float>& src, std::vector<float>& dst,
                          int w, int h, bool horizontal,
                          const std::vector<float>& kernel) {
    const int radius = int(kernel.size()) / 2;
    dst.assign(src.size(), 0.0f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float acc[3] = {0.0f, 0.0f, 0.0f};
            for (int t = -radius; t <= radius; ++t) {
                const float wt = kernel[t + radius];
                const int sx = horizontal ? std::min(w - 1, std::max(0, x + t)) : x;
                const int sy = horizontal ? y : std::min(h - 1, std::max(0, y + t));
                const float* p = &src[(size_t(sy) * w + sx) * 3];
                acc[0] += p[0] * wt; acc[1] += p[1] * wt; acc[2] += p[2] * wt;
            }
            float* d = &dst[(size_t(y) * w + x) * 3];
            d[0] = acc[0]; d[1] = acc[1]; d[2] = acc[2];
        }
    }
}

inline uint8_t filter_clamp255(float v) {
    if (v < 0.0f) return 0;
    if (v > 255.0f) return 255;
    return uint8_t(v + 0.5f);
}

// ---------------------------------------------------------------------------
// 高斯模糊（映射 PoC gaussian_blur_rgba）：可分离两趟卷积，O(N*k)。
//   in：RGBA8（w*h*4，行主序）；out：模糊结果（同尺寸 RGBA8）。不改 in。
// ---------------------------------------------------------------------------
inline void gaussian_blur_rgba(const uint8_t* in, int w, int h,
                               int radius, float sigma,
                               std::vector<uint8_t>& out) {
    std::vector<float> a(size_t(w) * h * 3), b;
    for (size_t i = 0, j = 0; i < size_t(w) * h * 4; i += 4, j += 3) {
        a[j + 0] = in[i + 0]; a[j + 1] = in[i + 1]; a[j + 2] = in[i + 2];
    }
    const std::vector<float> k = make_gauss_kernel(radius, sigma);
    convolve_axis(a, b, w, h, /*horizontal=*/true,  k);
    convolve_axis(b, a, w, h, /*horizontal=*/false, k);
    out.assign(size_t(w) * h * 4, 0);
    for (size_t i = 0, j = 0; i < out.size(); i += 4, j += 3) {
        out[i + 0] = filter_clamp255(b[j + 0]);
        out[i + 1] = filter_clamp255(b[j + 1]);
        out[i + 2] = filter_clamp255(b[j + 2]);
        out[i + 3] = 255;
    }
}

// ---------------------------------------------------------------------------
// 景深 DOF（映射 PoC depth_of_field）：预计算 3 档模糊，按 y 平滑权重混合，
//   焦点 focus 在画面偏上（顶部清晰、底部重模糊）。权重和恒为 1，亮度不漂移。
// ---------------------------------------------------------------------------
inline void depth_of_field_rgba(const uint8_t* sharp, int w, int h, float focus,
                                std::vector<uint8_t>& out) {
    std::vector<uint8_t> blurA, blurB, blurC;
    gaussian_blur_rgba(sharp, w, h, 2, 1.4f, blurA);
    gaussian_blur_rgba(sharp, w, h, 5, 3.0f, blurB);
    gaussian_blur_rgba(sharp, w, h, 9, 5.0f, blurC);
    out.assign(size_t(w) * h * 4, 0);
    for (int y = 0; y < h; ++y) {
        float d = (float(y) / float(h - 1) - focus) / (1.0f - focus);
        d = std::min(1.0f, std::max(0.0f, d));
        const float wB = std::min(1.0f, d * 2.0f);
        const float wC = std::max(0.0f, (d - 0.5f) * 2.0f);
        const float wSharp = 1.0f - wB;
        const float wHeavy = wB * wC;
        const float wRemain = wB - wHeavy;
        const float wA   = wRemain * 0.6f;
        const float wMid = wRemain * 0.4f;
        for (int x = 0; x < w; ++x) {
            const size_t i = (size_t(y) * w + x) * 4;
            for (int c = 0; c < 3; ++c) {
                const float s = sharp[i + c], a = blurA[i + c];
                const float b = blurB[i + c], cc = blurC[i + c];
                out[i + c] = filter_clamp255(s * wSharp + a * wA + b * wMid + cc * wHeavy);
            }
            out[i + 3] = 255;
        }
    }
}

} // namespace ui
} // namespace gal

#endif // GAL_UI_SCREEN_FILTER_H_