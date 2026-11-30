#pragma once

// ---------------------------------------------------------------------------
// 确定性雪粒子「核心模型」（零依赖）——落地版与 PoC 的唯一公式来源。
//
// 粒子位置**不是**逐帧累积的状态，而是时间 t 的解析函数：
//     y = (y0 + speed * t) % height                     —— 循环下落
//     x = x0 + wind*t + drift*sin(φ) + drift2*sin(φ2)
//                + gust*(sin(φ3) + 0.5*sin(φ4))         —— 多频率风/湍流漂移 + 环绕
//     size / alpha = 静态值 × 形状/生命周期调制          —— 边缘羽化 + 出生淡入
// 因此同 t 结果可复现（存档读档 / 回看跳转都能精确还原同一片雪）。
//
// ★ 去假升级（本轮）：每片雪不再是「均匀白圆点 + 单一正弦漂移」：
//   1) 多频率叠加漂移（主正弦 + 二次慢摆 + 阵风/湍流），路径更自然不规则；
//   2) 整体风向（wind）让所有雪有一致的水平偏移趋势，更像真实雪景；
//   3) 形状/大小不规则（size_mod / shape_ax/ay / wob 由 seed 派生），渲染层
//      据此画**旋转椭圆 + 边缘羽化**，不再是完美硬边圆；
//   4) 生命周期淡入（出生/循环回顶时略淡）+ alpha 微呼吸，避免底部突兀弹回。
//   以上全部是 f(t, seed) 的纯函数——固定 seed 派生静态参数，位置/大小/alpha
//   是 t 的解析式，无跨帧累积状态。
//
// 设计空间沿用 PoC 的 640x360（16:9），与播放器舞台（kStageAspect = 16/9）
// 同比例；映射到实际像素时按舞台矩形等比缩放即可（见各渲染层）。
//
// ★ 零依赖约束：本头文件**不得** include imgui / SDL / 任何第三方库。
//   原因：poc/particle_snow 是独立 CMake 工程、不链引擎，也要 include 这一份，
//   以保证「实机雪 == 离线 PNG 雪」。渲染层（ImDrawList / 软件光栅化）各自实现。
//
// 兼容性：Particle 前段字段（x0/y0/speed/drift/freq/phase/size/alpha/layer）与
//   原版区间**逐行一致**，make_particles 的 rng 抽取顺序在前段不变；新字段
//   （drift2/freq2/phase2/gust/size_mod/shape_*/wob）全部由粒子索引确定性哈希
//   派生（不额外抽 rng），故前段参数与原版完全相同——只是每片雪多了一套
//   「形状/湍流」个性。
// ---------------------------------------------------------------------------

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace gal::game {
namespace snow_model {

inline constexpr int      kNumLayers    = 3;
inline constexpr int      kPerLayer     = 140;      // 每层粒子数
inline constexpr int      kNumParticles = kNumLayers * kPerLayer;
inline constexpr float    kDesignWidth  = 640.0f;   // PoC 设计空间（16:9）
inline constexpr float    kDesignHeight = 360.0f;
inline constexpr std::uint32_t kSeed    = 20261130u; // 与 PoC 同种子

// 整体风向 / 风力：所有雪共有的水平漂移趋势（像素/秒），纯常数 → 确定性。
// 正值 = 向右吹。配合下面的阵风（gust）叠加出「整体偏移 + 不规则摆动」。
inline constexpr float kWindSpeed = 10.0f;

// 单个粒子的静态参数：固定种子派生 → 参数固定 → 任意 t 可复现。
struct Particle {
    // —— 前段：与原版逐行一致（区间 / rng 抽取顺序都不变）——
    float x0 = 0.0f, y0 = 0.0f;   // 初始位置（设计空间像素）
    float speed = 0.0f;           // 下落速度（像素/秒）
    float drift = 0.0f;           // 主水平摆动幅度（像素）
    float freq  = 0.0f;           // 主水平摆动角频率（rad/s）
    float phase = 0.0f;           // 主水平摆动初相（rad）
    float size  = 0.0f;           // 基准半径（设计空间像素）
    float alpha = 0.0f;           // 基准不透明度 0..1
    int   layer = 0;              // 0=远 1=中 2=近
    // —— 新增：多频率漂移 / 湍流 / 形状个性（由粒子索引哈希派生，确定性）——
    float drift2 = 0.0f;          // 二次慢摆幅度（像素）
    float freq2  = 0.0f;          // 二次慢摆角频率（rad/s，比 freq 慢/不齐）
    float phase2 = 0.0f;          // 二次慢摆初相（rad）
    float gust   = 0.0f;          // 阵风/湍流幅度（像素）
    float size_mod = 1.0f;        // 大小调制（0.75~1.3，放大小的离散差异）
    float shape_ax = 1.0f;        // 椭圆半长轴比（相对 size）
    float shape_ay = 1.0f;        // 椭圆半短轴比（相对 size）
    float wob    = 0.0f;          // 形状不规则度（半径脉动幅度，0~0.22）
};

// 单个粒子在时间 t 的屏幕位置 + 渲染所需的大小/形状/透明度（设计空间坐标）。
// shape_ax/shape_ay 是椭圆两半轴（相对 size 的比例已乘进 size），rot 是旋转角。
struct ScreenPos {
    float x = 0.0f, y = 0.0f, size = 0.0f, alpha = 0.0f;
    float shape_ax = 1.0f, shape_ay = 1.0f, rot = 0.0f;
};

// 每粒子确定性哈希（不用 rng，避免打乱前段抽取顺序）：把索引散成 32bit。
inline std::uint32_t hash_index(int i) {
    std::uint32_t x = std::uint32_t(i) * 2654435761u; // Knuth 乘法散列
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    return x;
}
// 把哈希映射到 [0,1)
inline float hash01(std::uint32_t h) {
    return float(h & 0x00FFFFFFu) / float(0x01000000u);
}
// 把哈希映射到 [lo,hi)
inline float hash_range(std::uint32_t h, float lo, float hi) {
    return lo + (hi - lo) * hash01(h);
}

// 用固定种子派生静态参数（前段数值区间与原 PoC make_particles 逐行一致；
// 新增的湍流/形状个性由 hash_index(i) 派生，确定性、且不干扰前段 rng 流）。
inline std::vector<Particle> make_particles() {
    std::mt19937 rng(kSeed);
    auto u = [&](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    std::vector<Particle> out(kNumParticles);
    int i = 0;
    for (int L = 0; L < kNumLayers; ++L) {
        for (int k = 0; k < kPerLayer; ++k, ++i) {
            Particle& p = out[i];
            p.layer = L;
            p.x0 = u(0.0f, kDesignWidth);
            p.y0 = u(0.0f, kDesignHeight);
            // 近大远小 / 近快远慢：按层给不同区间
            switch (L) {
                case 0: // 远景：小、慢、淡
                    p.speed = u(18.0f,  35.0f);
                    p.size  = u(0.8f,   1.6f);
                    p.alpha = u(0.30f,  0.50f);
                    p.drift = u(4.0f,   10.0f);
                    p.freq  = u(0.6f,   1.2f);
                    break;
                case 1: // 中景
                    p.speed = u(40.0f,  70.0f);
                    p.size  = u(1.6f,   2.6f);
                    p.alpha = u(0.50f,  0.75f);
                    p.drift = u(8.0f,   18.0f);
                    p.freq  = u(0.9f,   1.8f);
                    break;
                default: // 近景：大、快、实
                    p.speed = u(80.0f, 130.0f);
                    p.size  = u(2.6f,   4.2f);
                    p.alpha = u(0.75f,  0.95f);
                    p.drift = u(14.0f,  30.0f);
                    p.freq  = u(1.2f,   2.4f);
                    break;
            }
            p.phase = u(0.0f, 6.2831853f);

            // —— 新增个性：全部由粒子索引确定性哈希派生（不抽 rng）——
            const std::uint32_t h = hash_index(i);
            p.drift2    = p.drift * hash_range(h, 0.30f, 0.60f);       // 慢摆幅度
            p.freq2     = p.freq  * hash_range(h >> 7,  0.37f, 0.61f); // 慢摆频率(不同步)
            p.phase2    = hash_range(h >> 11, 0.0f, 6.2831853f);
            p.gust      = p.drift * hash_range(h >> 17, 0.35f, 0.85f); // 阵风/湍流
            p.size_mod  = hash_range(h >> 3, 0.75f, 1.30f);            // 大小离散差异
            p.shape_ax  = hash_range(h >> 9, 1.00f, 1.28f);            // 椭圆拉长
            p.shape_ay  = hash_range(h >> 13, 0.74f, 1.00f);           // 椭圆压扁
            p.wob       = hash_range(h >> 19, 0.06f, 0.22f);           // 不规则脉动
        }
    }
    return out;
}

// 进程内共享的静态参数表（惰性构造一次；纯只读）。
inline const std::vector<Particle>& particles() {
    static const std::vector<Particle> ps = make_particles();
    return ps;
}

// ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态。
//   size / alpha 也随 t 轻微脉动（形状不规则 + 生命周期淡入），仍是 t 的纯函数。
inline ScreenPos evaluate(const Particle& p, float t) {
    ScreenPos s;
    // 循环下落
    s.y = std::fmod(p.y0 + p.speed * t, kDesignHeight);
    if (s.y < 0.0f) s.y += kDesignHeight;

    // 水平：整体风向 + 主摆动 + 二次慢摆 + 阵风/湍流（多频率叠加，不再是单一 sin）
    const float ph1 = t * p.freq  + p.phase;
    const float ph2 = t * p.freq2 + p.phase2;
    const float ph3 = t * (p.freq * 1.73f + 0.31f) + p.phase2 * 1.7f; // 阵风高频
    const float ph4 = t * (p.freq2 * 2.11f + 0.13f) + p.phase;        // 湍流低频
    float x = p.x0 + kWindSpeed * t
            + p.drift  * std::sin(ph1)
            + p.drift2 * std::sin(ph2)
            + p.gust   * (std::sin(ph3) + 0.5f * std::sin(ph4));
    x = std::fmod(x, kDesignWidth);                                  // 水平环绕
    if (x < 0.0f) x += kDesignWidth;
    s.x = x;

    // 大小：基准 × size_mod × 形状脉动（rot 随时间缓慢自转，形状不僵直）
    const float pulse = 1.0f + p.wob * std::sin(t * (p.freq * 0.9f + 0.4f) + p.phase2);
    s.size = p.size * p.size_mod * pulse;
    // 椭圆两半轴：ax 随脉动轻微变化，ay 用反向脉动，制造不规则非圆轮廓
    s.shape_ax = p.shape_ax * pulse;
    s.shape_ay = p.shape_ay * (2.0f - pulse); // ax 变大时 ay 变小，面积近似守恒
    s.rot = p.phase + t * (p.freq2 * 0.4f);   // 确定性慢自转

    // 透明度：基准 × 微呼吸 × 生命周期淡入（出生/循环回顶时略淡，避免底部突兀弹回）
    float a = p.alpha * (1.0f + 0.08f * std::sin(t * (p.freq + 0.7f) + p.phase));
    const float fade = 28.0f; // 顶部/底部淡入淡出带（设计空间像素）
    float life = 1.0f;
    if (s.y < fade)        life = s.y / fade;                        // 出生淡入
    else if (s.y > kDesignHeight - fade)                               // 落底淡出
        life = (kDesignHeight - s.y) / fade;
    a *= life;
    if (a < 0.0f) a = 0.0f;
    if (a > 1.0f) a = 1.0f;
    s.alpha = a;
    return s;
}

// 远 → 近遍历（近景后画覆盖远景，制造景深，与 PoC render_frame 同序）。
// 渲染层用它驱动自己的光栅化，保证走同一份公式与同一遍历顺序。
template <typename Fn>
inline void each_particle(float time_sec, Fn&& emit) {
    const std::vector<Particle>& ps = particles();
    for (int L = 0; L < kNumLayers; ++L) {
        for (int i = 0; i < kNumParticles; ++i) {
            const Particle& p = ps[i];
            if (p.layer != L) continue;
            emit(evaluate(p, time_sec));
        }
    }
}

} // namespace snow_model
} // namespace gal::game
