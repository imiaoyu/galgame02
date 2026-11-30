#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雨粒子「核心模型」（零依赖）——和雪共用同一套框架。
//
// 位置是时间 t 的解析函数，无跨帧累积状态，同 t → 同画面可复现
// （存档读档 / 回看跳转可精确还原同一滴雨）。
//
// ★ SnowBlossom 改进（本轮）：参照 Ren'Py SnowBlossom（视觉小说天气黄金标准）
//   把雨从「均匀竖条、硬环绕、开局齐发」升级为更真实的三点：
//   1) **gaussian 分布**：起始 x 用高斯分布（中间密、边缘疏），取代均匀分布，
//      雨幕中心更浓、两侧渐疏，更像真实雨幕（不再是规则均匀）。
//   2) **border 边框缓冲**：雨丝超出屏幕后继续飞一段 border 才回收
//      （y > height + border 才算离屏、y < -border 才算回顶），
//      消除「落底瞬间弹回顶部」的突兀感。
//   3) **start 错开生成**：每滴雨一个 start_delay（0~kStartDelay 秒，错开排序），
//      t < start_delay 时该雨滴尚未出现 → 开局雨幕从无到有错落织成，不再齐发。
//   层内 speed 叠加轻微高斯抖动（近快远慢的分层保留），雨速/长度分层不变。
//
// ★ 零依赖 + 确定性：gaussian / border / start_delay 全部由**固定 seed 的 rng**
//   派生（mt19937 + normal_distribution），参数定下来后是静态常量；位置/可见性
//   是 t 的解析纯函数——所有改动都是 f(t, seed)，无跨帧累积状态。
//
// ★ 下雨 vs 下雪的视觉差异：
//   - 雨滴下落**远快于雪**（真实雨速 ~9m/s vs 雪 ~1m/s）
//   - 雨丝沿风向**斜向**下落（风越大越斜，非垂直）
//   - 雨丝是**拉长的竖条**（沿速度方向拉伸的细长线段，非圆点/分形）
//   - 雨丝半透明、偏白/偏蓝，密度比雪高
//
// ★ 零依赖约束：本头文件**不得** include imgui / SDL / 任何第三方库。
//   原因：gal_engine_tests 只链 gal_core（不含 imgui），也要 include 这一份。
//   绘制（ImDrawList 细长雨丝）在 rain_particle.h / player_app.cpp，和 draw_snow 并列。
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

// ★ SnowBlossom：屏幕上下边框缓冲（设计空间像素）。雨丝超出屏幕 [0, height] 后
//   继续飞一段 border 才回收（y > height + border 离屏、y < -border 回顶），
//   避免落底瞬间弹回顶部。
inline constexpr float kRainBorder = 40.0f;

// ★ SnowBlossom：开局错开生成的最大延迟（秒）。每滴雨的 start_delay ∈ [0, 此值]
//   （错开排序），t < start_delay 时该雨滴尚未出现。
inline constexpr float kStartDelay = 2.0f;

// 单滴雨的静态参数：固定种子派生 → 参数固定 → 任意 t 可复现。
struct Raindrop {
    float x0 = 0.0f, y0 = 0.0f;   // 初始位置（设计空间像素；x0 为高斯分布）
    float speed = 0.0f;           // 下落速度（像素/秒，远快于雪）
    float length = 0.0f;          // 雨丝长度（设计空间像素，沿速度方向）
    float wind = 0.0f;            // 风倾斜（雨丝水平偏移/竖直下落）
    float alpha = 0.0f;           // 基准不透明度 0..1
    float start_delay = 0.0f;     // ★ SnowBlossom：错开生成延迟（秒），t 小于此未出现
    int   layer = 0;              // 0=远 1=中 2=近
};

// ★ SnowBlossom：高斯分布（确定性）。mu=(a+b)/2，sigma=(b-a)/6（正负 3σ 覆盖 [a,b]），
//   结果 clamp 到 [a,b]。由固定 seed 的 rng 派生 → 参数固定 → 可复现。
//   对比 Ren'Py 的 random.gauss：让粒子在中间密、边缘疏，比均匀分布更自然。
inline float gaussian(std::mt19937& rng, float a, float b) {
    std::normal_distribution<float> dist((a + b) * 0.5f, (b - a) / 6.0f);
    float v = dist(rng);
    if (v < a) v = a;
    if (v > b) v = b;
    return v;
}

// 用固定种子派生静态参数（和雪共用 kSeed ^ 常数，避免和雪完全同步；
// 雨的区间不同：快、细、密）。
//   ★ SnowBlossom：起始 x 用 gaussian（中间密边缘疏）；层内 speed 叠加轻微高斯
//   抖动（近快远慢的分层保留）；start_delay 错开排序。
inline std::vector<Raindrop> make_raindrops() {
    std::mt19937 rng(20261130u ^ 0x59595959u);
    auto u = [&](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    auto g = [&](float lo, float hi) {
        return gaussian(rng, lo, hi);
    };
    // 先按层收集 start_delay，再整体错开排序（SnowBlossom 的 starts 排序思路）
    std::vector<Raindrop> out(kNumParticles);
    int i = 0;
    for (int L = 0; L < kNumLayers; ++L) {
        for (int k = 0; k < kPerLayer; ++k, ++i) {
            Raindrop& r = out[i];
            r.layer = L;
            r.x0 = g(0.0f, kDesignWidth);          // ★ gaussian：中间密、边缘疏
            r.y0 = u(0.0f, kDesignHeight);
            // 雨速远快于雪（真实雨速 ~9m/s vs 雪 ~1m/s）；层内叠加轻微高斯抖动
            switch (L) {
                case 0:  // 远景：细、慢、淡
                    r.speed = g(600.0f, 900.0f);
                    r.length = u(18.0f, 28.0f);
                    r.alpha = u(0.25f, 0.40f);
                    break;
                case 1:  // 中景
                    r.speed = g(900.0f, 1300.0f);
                    r.length = u(28.0f, 40.0f);
                    r.alpha = u(0.40f, 0.60f);
                    break;
                default:  // 近景：长、快、实
                    r.speed = g(1300.0f, 1800.0f);
                    r.length = u(40.0f, 60.0f);
                    r.alpha = u(0.55f, 0.80f);
                    break;
            }
            r.wind = u(0.05f, 0.20f);  // 风倾斜（雨丝斜向比例）
            r.start_delay = u(0.0f, kStartDelay); // ★ 错开生成（稍后整体排序）
        }
    }
    // ★ SnowBlossom 的 starts 排序：按 start_delay 升序，开局先出现 delay 小的雨，
    //   雨幕从无到有错落织成（顺序不影响确定性——参数已定，只调存储顺序）。
    std::sort(out.begin(), out.end(),
              [](const Raindrop& a, const Raindrop& b) {
                  return a.start_delay < b.start_delay;
              });
    return out;
}

// 进程内共享的静态参数表（惰性构造一次；纯只读）。
inline const std::vector<Raindrop>& raindrops() {
    static const std::vector<Raindrop> rs = make_raindrops();
    return rs;
}

// ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态。
//   返回雨丝顶端 (x,y)（设计空间），底端 = 顶端 + (wind*len, len)。
//   visible : t < start_delay 时该雨滴尚未出现（false → 绘制层跳过）。
//   ★ border 缓冲：雨丝在 [-border, height + border] 内循环，超出 +border 才回收，
//     避免落底瞬间弹回顶部。
inline void evaluate_rain(const Raindrop& r, float t, float wind,
                          float& x, float& y, bool& visible) {
    // ★ SnowBlossom：错开生成——开局雨幕错落织成，不再齐发
    visible = (t >= r.start_delay);
    if (!visible) {
        x = r.x0;
        y = -kRainBorder;   // 尚未入场，停在屏幕上方边框外（不可见）
        return;
    }
    // ★ border 缓冲循环：把下落量 wrap 到 [-border, height + border]
    const float span = kDesignHeight + 2.0f * kRainBorder;
    y = r.y0 + r.speed * t;
    y = std::fmod(y + kRainBorder, span) - kRainBorder;   // 落底后继续飞 border 才回顶
    if (y < -kRainBorder) y += span;                      // fmod 可能给出负值，校正
    // 沿风向倾斜：x 随 y 的下落量偏移 wind 比例（风越大越斜）
    const float fall = y - r.y0;
    x = r.x0 + wind * fall;
    x = std::fmod(x, kDesignWidth);
    if (x < 0.0f) x += kDesignWidth;
}

// 便捷重载：不关心可见性时使用（visible 恒按 t>=start_delay 计算，只是不返回）。
inline void evaluate_rain(const Raindrop& r, float t, float wind,
                          float& x, float& y) {
    bool vis = true;
    evaluate_rain(r, t, wind, x, y, vis);
}

} // namespace rain_model
} // namespace gal::game
