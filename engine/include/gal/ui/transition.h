// =============================================================================
// gal/ui/transition.h — 场景转场模块（header-only / 确定性 / 零依赖）
//
// 目的：把 galgame 常见场景转场（场景 A -> 场景 B）的算法做成可复用、
//       可单测的纯函数模块，供播放器 / 编辑器将来调用。
//       算法源自已 PoC 验证的 poc/transition_poc/transition.cpp，重构干净。
//
// ★ 核心契约（确定性）
//   转场帧是 (srcA, srcB, w, h, t, seed) 的【纯解析函数】：
//     - 无跨帧累积状态（不持有 any mutable 全局）；
//     - 无随机（溶解掩码由 seed 用固定整数哈希逐像素派生，可复现）；
//     - t 与 seed 一旦确定，输出逐字节唯一确定。
//   因此存档读档 / 回看跳转 / 快进都能精确复现同一过渡画面。
//
// ★ 设计约束
//   - 不依赖图像格式：输入输出都是裸 RGBA8 指针（width*height*4，行主序、
//     上到下、每像素 R,G,B,A 各 8-bit）。不依赖 ImGui / SDL / Skia。
//   - 纯 C++17，header-only，不链任何图形库 → 播放器、编辑器、单测都能用。
//   - t 越界自动 clamp（<0 视为 0，>1 视为 1）。
//   - shake 的位移是 t 的解析正弦函数；t=0/t=1 位移归零（端点稳定）。
//
// 编译：header-only，无需单独编译单元；被 include 即可用。
// 自测：见 poc/transition_module_test.cpp。
// =============================================================================

#ifndef GAL_UI_TRANSITION_H_
#define GAL_UI_TRANSITION_H_

#include <cstdint>
#include <cmath>
#include <cstring>
#include <vector>

namespace gal {
namespace ui {

// ---------------------------------------------------------------------------
// 1) 转场类型枚举 + 默认种子
// ---------------------------------------------------------------------------
enum class TransitionType {
    Fade,         // 淡入淡出：A 渐隐到黑 -> B 从黑渐显（经典黑场过渡）
    Dissolve,     // 溶解：按固定噪声掩码逐像素混合（颗粒感过渡）
    WipeLR,       // 擦除：B 从左到右推开 A（左边界随 t 右移）
    WipeCenter,   // 中心擦除：B 从画面中心向两边扩展
    Flash,        // 闪白：t=0.5 附近叠白闪一下
    Shake,        // 震动：B 整体位移抖动（端点归零）
};

// 默认种子：溶解掩码等由 seed 派生的确定性参数都用它。
inline constexpr uint32_t kDefaultSeed = 20261130u;

// ---------------------------------------------------------------------------
// 2) 内部小工具（匿名 namespace，不污染外部、不导出符号）
// ---------------------------------------------------------------------------
namespace transition_detail {

// 标量 clamp 到 [lo, hi]
inline float clamp01(float v) {
    if (v < 0.f) return 0.f;
    if (v > 1.f) return 1.f;
    return v;
}

// 浮点 -> uint8：四舍五入并 clamp 到 0..255。
// 统一用这个（而不是 +0.5 后直接强转），避免 255+0.5 溢出回绕成 0，
// 保证端点（权重精确 0/1）严格等于纯 A / 纯 B。
inline uint8_t to_byte(float v) {
    v = (v < 0.f) ? 0.f : (v > 255.f) ? 255.f : v;
    return uint8_t(std::lround(v));
}

inline void blend_pixel(uint8_t* out, const uint8_t* a, const uint8_t* b, float alpha) {
    for (int c = 0; c < 3; ++c)
        out[c] = to_byte(float(a[c]) * alpha + float(b[c]) * (1.f - alpha));
    out[3] = 255;
}

// 整数哈希（固定、无状态、可复现）→ [0,1) 浮点。
// 用 splitmix 风格的位混淆；同 seed 同坐标永远得到同一值，这是溶解确定性关键。
inline float hash01(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 0x9E3779B1u ^ y * 0x85EBCA77u ^ seed * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    h ^= h >> 15;
    // 取高 24 位映射到 [0,1)
    return float(h >> 8) / float(1u << 24);
}

} // namespace transition_detail

// ---------------------------------------------------------------------------
// 3) 溶解掩码派生（确定性）
//    给定 (x, y, seed) 返回该像素固定的 [0,1) 阈值。
//    由 apply_transition 内部调用；也可单独暴露给需要预览掩码的调用方。
//    不缓存、不生成数组 —— 逐像素解析求值，天然确定且省内存。
// ---------------------------------------------------------------------------
inline float dissolve_mask_at(int x, int y, uint32_t seed) {
    return transition_detail::hash01(uint32_t(x), uint32_t(y), seed);
}

// ---------------------------------------------------------------------------
// 4) 转场核心：apply_transition
//
//    把场景 srcA、srcB 按 type、进度 t(0..1) 混合，写进 dst（RGBA8）。
//    dst 必须已分配 w*h*4 字节；允许 dst 与 srcA 或 srcB 是同一块缓冲
//    （逐像素读写自身，先算后写，不会读到被覆盖的数据）。
//    t 自动 clamp 到 [0,1]；seed 仅影响 dissolve（其余转场忽略，可传默认值）。
// ---------------------------------------------------------------------------
inline void apply_transition(TransitionType type,
                             const uint8_t* srcA, const uint8_t* srcB,
                             int w, int h, float t,
                             uint8_t* dst,
                             uint32_t seed = kDefaultSeed) {
    using namespace transition_detail;
    const float tt = clamp01(t);
    const size_t n = size_t(w) * size_t(h);

    switch (type) {

    // (1) 淡入淡出 fade：A 渐隐到黑 -> B 从黑渐显
    //     t<0.5: 显示 A，亮度 = 1 - 2t（A -> 黑）
    //     t>=0.5: 显示 B，亮度 = 2t - 1（黑 -> B）
    case TransitionType::Fade: {
        const uint8_t* base = (tt < 0.5f) ? srcA : srcB;
        float lum = (tt < 0.5f) ? (1.f - 2.f * tt) : (2.f * tt - 1.f);
        for (size_t i = 0; i < n; ++i) {
            uint8_t* o = &dst[i * 4];
            const uint8_t* s = &base[i * 4];
            for (int c = 0; c < 3; ++c) o[c] = to_byte(float(s[c]) * lum);
            o[3] = 255;
        }
        break;
    }

    // (2) 溶解 dissolve：阈值随 t 上升，mask < t 的像素显示 B，否则 A。
    //     掩码由 seed 逐像素派生（固定），同 t 永远同一画面。
    case TransitionType::Dissolve: {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                float m = dissolve_mask_at(x, y, seed);
                float alpha = (m < tt) ? 0.f : 1.f; // alpha 是 A 的权重
                blend_pixel(&dst[i * 4], &srcA[i * 4], &srcB[i * 4], alpha);
            }
        }
        break;
    }

    // (3) 擦除 wipe（左→右）：x < edge 处显示 B，x > edge 显示 A，边界柔和。
    //     柔和宽度用 sin(pi*t) 包络：中段边界柔和过渡；端点 t=0/1 时宽度归零，
    //     直接整帧拷贝纯 A / 纯 B（避开 soft=0 的除零 → inf/NaN）。
    case TransitionType::WipeLR: {
        const float kPi = 3.14159265f;
        float soft = 8.f * std::sin(tt * kPi);
        if (tt <= 0.f) { std::memcpy(dst, srcA, n * 4); break; }
        if (tt >= 1.f) { std::memcpy(dst, srcB, n * 4); break; }
        float edge = tt * float(w);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                float alpha = clamp01((float(x) - edge) / soft + 0.5f);
                blend_pixel(&dst[i * 4], &srcA[i * 4], &srcB[i * 4], alpha);
            }
        }
        break;
    }

    // (4) 中心擦除 wipe_center：中间是 B，两侧是 A，从中心向两边扩展。
    //     柔和宽度同样用 sin(pi*t) 包络；端点 t=0/1 整帧拷贝纯 A / 纯 B。
    case TransitionType::WipeCenter: {
        const float kPi = 3.14159265f;
        float soft = 8.f * std::sin(tt * kPi);
        if (tt <= 0.f) { std::memcpy(dst, srcA, n * 4); break; }
        if (tt >= 1.f) { std::memcpy(dst, srcB, n * 4); break; }
        float half = (tt * 0.5f) * float(w); // 从中心向两边扩展的半宽
        float cx = float(w) * 0.5f;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                float dist = std::fabs(float(x) - cx);
                float alpha = clamp01((dist - half) / soft + 0.5f);
                blend_pixel(&dst[i * 4], &srcA[i * 4], &srcB[i * 4], alpha);
            }
        }
        break;
    }

    // (5) 闪白 flash：t<0.5 基于 A，t>=0.5 基于 B；t=0.5 附近叠白（三角包络）。
    //     端点 t=0/1 时 flashAmt=0 → 纯 A / 纯 B。
    case TransitionType::Flash: {
        const uint8_t* base = (tt < 0.5f) ? srcA : srcB;
        float amt = clamp01(1.f - std::fabs(tt - 0.5f) / 0.3f);
        amt = amt * amt; // 锐化峰值
        for (size_t i = 0; i < n; ++i) {
            uint8_t* o = &dst[i * 4];
            const uint8_t* s = &base[i * 4];
            for (int c = 0; c < 3; ++c)
                o[c] = to_byte(float(s[c]) * (1.f - amt) + 255.f * amt);
            o[3] = 255;
        }
        break;
    }

    // (6) 震动 shake：B 整体按 t 的解析正弦位移抖动，并从 A 交叉淡化到 B。
    //     位移包络 sin(pi*t) 在 t=0/1 归零；淡化权重 step=t 在 t=0 取 A、t=1 取 B，
    //     因此端点稳定：t=0 纯 A、t=1 纯 B（中段有位移 + 淡化）。
    case TransitionType::Shake: {
        const float kPi = 3.14159265f;
        float env = std::sin(tt * kPi);        // 0..1..0
        float amp = 22.f * env;                // 最大 ~22px
        int dx = int(std::lround(amp * std::sin(tt * 60.f)));
        int dy = int(std::lround(amp * 0.6f * std::sin(tt * 47.f + 1.3f)));
        float step = tt;                       // A->B 交叉淡化权重（B 的权重）
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y) * w + x;
                uint8_t* o = &dst[i * 4];
                int sx = x - dx, sy = y - dy;  // 从 B 采样偏移位置
                uint8_t bsample[3];
                if (sx < 0 || sx >= w || sy < 0 || sy >= h) {
                    bsample[0] = bsample[1] = bsample[2] = 0; // 越界补黑边
                } else {
                    const uint8_t* s = &srcB[(size_t(sy) * w + sx) * 4];
                    bsample[0] = s[0]; bsample[1] = s[1]; bsample[2] = s[2];
                }
                const uint8_t* a = &srcA[i * 4];
                for (int c = 0; c < 3; ++c)
                    o[c] = to_byte(float(bsample[c]) * step + float(a[c]) * (1.f - step));
                o[3] = 255;
            }
        }
        break;
    }

    default:
        // 未知类型：退化为直接拷贝 A（安全、确定）
        std::memcpy(dst, srcA, n * 4);
        break;
    }
}

// ---------------------------------------------------------------------------
// 5) 便捷辅助：compose_frame
//    把 A/B 按 type / t / seed 生成一帧，自动分配输出缓冲并返回。
//    方便一次性调用（内部仍走 apply_transition，保证与手动调用一致）。
// ---------------------------------------------------------------------------
inline std::vector<uint8_t> compose_frame(TransitionType type,
                                          const uint8_t* srcA, const uint8_t* srcB,
                                          int w, int h, float t,
                                          uint32_t seed = kDefaultSeed) {
    std::vector<uint8_t> dst(size_t(w) * size_t(h) * 4, 0);
    apply_transition(type, srcA, srcB, w, h, t, dst.data(), seed);
    return dst;
}

} // namespace ui
} // namespace gal

#endif // GAL_UI_TRANSITION_H_
