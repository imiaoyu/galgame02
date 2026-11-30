#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雨粒子「核心模型」（零依赖）——和雪共用同一套框架。
//
// 位置是时间 t 的解析函数，无跨帧累积状态，同 t → 同画面可复现
// （存档读档 / 回看跳转可精确还原同一滴雨）。
//
// ★ 下雨 vs 下雪的视觉差异：
//   - 雨滴下落**远快于雪**（真实雨速 ~9m/s vs 雪 ~1m/s）
//   - 雨丝沿风向**斜向**下落（风越大越斜，非垂直）
//   - 雨丝是**拉长的竖条**（沿速度方向拉伸的细长线段，非圆点/分形）
//   - 雨丝半透明、偏白/偏蓝，密度比雪高
//
// ★ 零依赖约束：本头文件**不得** include imgui / SDL / 任何第三方库。
//   原因：gal_engine_tests 只链 gal_core（不含 imgui），也要 include 这一份。
//   绘制（ImDrawList 细长雨丝）在 player_app.cpp，和 draw_snow 并列。
//
// 设计空间沿用雪的 640x360（16:9），与播放器舞台（kStageAspect = 16/9）
// 同比例；映射到实际像素时按舞台矩形等比缩放即可（见绘制层）。
// ---------------------------------------------------------------------------

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace gal::game {
namespace rain_model {

inline constexpr int   kNumLayers    = 3;
inline constexpr int   kPerLayer     = 120;      // 每层雨丝数（雨比雪密）
inline constexpr int   kNumParticles = kNumLayers * kPerLayer;
inline constexpr float kDesignWidth  = 640.0f;   // 设计空间（16:9，与雪一致）
inline constexpr float kDesignHeight = 360.0f;

// 单滴雨的静态参数：固定种子派生 → 参数固定 → 任意 t 可复现。
struct Raindrop {
    float x0 = 0.0f, y0 = 0.0f;   // 初始位置（设计空间像素）
    float speed = 0.0f;           // 下落速度（像素/秒，远快于雪）
    float length = 0.0f;          // 雨丝长度（设计空间像素，沿速度方向）
    float wind = 0.0f;            // 风倾斜（雨丝水平偏移/竖直下落）
    float alpha = 0.0f;           // 基准不透明度 0..1
    int   layer = 0;              // 0=远 1=中 2=近
};

// 用固定种子派生静态参数（和雪共用 kSeed ^ 常数，避免和雪完全同步；
// 雨的区间不同：快、细、密）。
inline std::vector<Raindrop> make_raindrops() {
    std::mt19937 rng(20261130u ^ 0x59595959u);
    auto u = [&](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    std::vector<Raindrop> out(kNumParticles);
    int i = 0;
    for (int L = 0; L < kNumLayers; ++L) {
        for (int k = 0; k < kPerLayer; ++k, ++i) {
            Raindrop& r = out[i];
            r.layer = L;
            r.x0 = u(0.0f, kDesignWidth);
            r.y0 = u(0.0f, kDesignHeight);
            // 雨速远快于雪（真实雨速 ~9m/s vs 雪 ~1m/s）
            switch (L) {
                case 0:  // 远景：细、慢、淡
                    r.speed = u(600.0f, 900.0f);
                    r.length = u(18.0f, 28.0f);
                    r.alpha = u(0.25f, 0.40f);
                    break;
                case 1:  // 中景
                    r.speed = u(900.0f, 1300.0f);
                    r.length = u(28.0f, 40.0f);
                    r.alpha = u(0.40f, 0.60f);
                    break;
                default:  // 近景：长、快、实
                    r.speed = u(1300.0f, 1800.0f);
                    r.length = u(40.0f, 60.0f);
                    r.alpha = u(0.55f, 0.80f);
                    break;
            }
            r.wind = u(0.05f, 0.20f);  // 风倾斜（雨丝斜向比例）
        }
    }
    return out;
}

// 进程内共享的静态参数表（惰性构造一次；纯只读）。
inline const std::vector<Raindrop>& raindrops() {
    static const std::vector<Raindrop> rs = make_raindrops();
    return rs;
}

// ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态。
//   返回雨丝顶端 (x,y)（设计空间），底端 = 顶端 + (wind*len, len)。
inline void evaluate_rain(const Raindrop& r, float t, float wind,
                          float& x, float& y) {
    // 循环下落（落底回顶）
    y = std::fmod(r.y0 + r.speed * t, kDesignHeight);
    if (y < 0.0f) y += kDesignHeight;
    // 沿风向倾斜：x 随 y 的下落量偏移 wind 比例（风越大越斜）
    const float fall = y - r.y0;
    x = r.x0 + wind * fall;
    x = std::fmod(x, kDesignWidth);
    if (x < 0.0f) x += kDesignWidth;
}

} // namespace rain_model
} // namespace gal::game
