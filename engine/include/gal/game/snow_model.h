#pragma once

// ---------------------------------------------------------------------------
// 确定性雪粒子「核心模型」（零依赖）——落地版与 PoC 的唯一公式来源。
//
// 粒子位置**不是**逐帧累积的状态，而是时间 t 的解析函数：
//     y = (y0 + speed * t) % height          —— 循环下落
//     x = (x0 + drift * sin(t*freq + phase)) % width —— 正弦漂移 + 水平环绕
// 因此同 t 结果可复现（存档读档 / 回看跳转都能精确还原同一片雪）。
//
// 设计空间沿用 PoC 的 640x360（16:9），与播放器舞台（kStageAspect = 16/9）
// 同比例；映射到实际像素时按舞台矩形等比缩放即可（见各渲染层）。
//
// ★ 零依赖约束：本头文件**不得** include imgui / SDL / 任何第三方库。
//   原因：poc/particle_snow 是独立 CMake 工程、不链引擎，也要 include 这一份，
//   以保证「实机雪 == 离线 PNG 雪」。渲染层（ImDrawList / 软件光栅化）各自实现。
//
// 数值区间 / kSeed 与原 PoC 逐行一致，保证与离线 PNG 是同一片雪。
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

// 单个粒子的静态参数：固定种子派生 → 参数固定 → 任意 t 可复现。
struct Particle {
    float x0 = 0.0f, y0 = 0.0f;   // 初始位置（设计空间像素）
    float speed = 0.0f;           // 下落速度（像素/秒）
    float drift = 0.0f;           // 水平摆动幅度（像素）
    float freq  = 0.0f;           // 水平摆动角频率（rad/s）
    float phase = 0.0f;           // 水平摆动初相（rad）
    float size  = 0.0f;           // 半径（设计空间像素）
    float alpha = 0.0f;           // 不透明度 0..1
    int   layer = 0;              // 0=远 1=中 2=近
};

// 单个粒子在时间 t 的屏幕位置（设计空间坐标）。
struct ScreenPos {
    float x = 0.0f, y = 0.0f, size = 0.0f, alpha = 0.0f;
};

// 用固定种子派生静态参数（数值区间与原 PoC make_particles 逐行一致）。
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
inline ScreenPos evaluate(const Particle& p, float t) {
    ScreenPos s;
    s.y = std::fmod(p.y0 + p.speed * t, kDesignHeight);          // 循环下落
    if (s.y < 0.0f) s.y += kDesignHeight;
    s.x = p.x0 + p.drift * std::sin(t * p.freq + p.phase);       // 正弦漂移
    s.x = std::fmod(s.x, kDesignWidth);                          // 水平环绕
    if (s.x < 0.0f) s.x += kDesignWidth;
    s.size  = p.size;
    s.alpha = p.alpha;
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
