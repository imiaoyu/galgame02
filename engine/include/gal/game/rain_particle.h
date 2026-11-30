#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雨粒子 —— 播放器实时渲染用（ImDrawList 渲染层）
//
// 和下雪（snow_particle.h / snow_model.h）共用同一套确定性框架：位置是时间 t 的
// 解析函数，无跨帧累积状态，同 t → 同画面可复现（存档读档 / 回看跳转可精确还原）。
//
// ★ 下雨 vs 下雪的视觉差异：
//   - 雨滴下落**远快于雪**（真实雨速 ~9m/s vs 雪 ~1m/s）
//   - 雨丝沿风向**斜向**下落（风越大越斜，非垂直）
//   - 雨丝是**拉长的竖条**（沿速度方向拉伸的细长线段，非圆点/分形）
//   - 雨丝半透明、偏白/偏蓝，密度比雪高
//
// 用法（在已有 ImGui 帧里）：
//     gal::game::RainParticles::draw(ImGui::GetForegroundDrawList(),
//                                    stage_min, stage_max, time_sec, wind);
// stage_min/stage_max 必须是 RuntimeStage 实际渲染的舞台矩形（屏幕像素坐标），
// 由 RuntimeStage::stage_rect() 提供，**不要**在调用方按 DisplaySize 另算一遍。
// time_sec 必须来自演出确定性时钟（暂停不前进、跳转跟随、读档复位）。
// wind 是风倾斜系数（0=垂直，>0 向右斜），决定雨丝的倾斜程度。
// ---------------------------------------------------------------------------

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace gal::game {

class RainParticles {
public:
    static constexpr int   kNumLayers    = 3;
    static constexpr int   kPerLayer     = 120;      // 每层雨丝数（雨比雪密）
    static constexpr int   kNumParticles = kNumLayers * kPerLayer;
    static constexpr float kDesignWidth  = 640.0f;   // 设计空间（16:9，与雪一致）
    static constexpr float kDesignHeight = 360.0f;

    struct Raindrop {
        float x0 = 0.0f, y0 = 0.0f;   // 初始位置（设计空间像素）
        float speed = 0.0f;           // 下落速度（像素/秒，远快于雪）
        float length = 0.0f;          // 雨丝长度（设计空间像素，沿速度方向）
        float wind = 0.0f;            // 风倾斜（雨丝水平偏移/竖直下落）
        float alpha = 0.0f;           // 基准不透明度 0..1
        int   layer = 0;              // 0=远 1=中 2=近
    };

    // 单滴雨在时间 t 的位置（设计空间坐标）：确定性 f(t, seed) 纯函数。
    // y 循环下落（落底回顶），x 随风向倾斜（风越大越斜）。
    struct ScreenPos {
        float x = 0.0f, y = 0.0f;
    };

    // 用固定种子派生静态参数（和雪共用 kSeed ^ 常数，避免和雪完全同步；
    // 雨的区间不同：快、细、密）。
    static const std::vector<Raindrop>& raindrops() {
        static const std::vector<Raindrop> rs = make_raindrops();
        return rs;
    }

    // 逐滴雨回调（设计空间坐标）：遍历顺序远→近，与雪一致。
    template <typename Fn>
    static void each_raindrop(float time_sec, float wind, Fn&& emit) {
        const std::vector<Raindrop>& rs = raindrops();
        for (const Raindrop& r : rs) {
            // 循环下落（落底回顶）
            float y = std::fmod(r.y0 + r.speed * time_sec, kDesignHeight);
            if (y < 0.0f) y += kDesignHeight;
            // 沿风向倾斜：x 随 y 的下落量偏移 wind 比例（风越大越斜）
            const float fall = y - r.y0;
            float x = r.x0 + wind * fall;
            x = std::fmod(x, kDesignWidth);
            if (x < 0.0f) x += kDesignWidth;
            emit(x, y, r);
        }
    }

    // 把整个雨画到 DrawList 上。
    //   draw_list : 目标绘制列表（建议 GetForegroundDrawList，盖在舞台之上）
    //   stage_min/stage_max : 舞台矩形在屏幕上的像素坐标（来自 RuntimeStage::stage_rect）
    //   time_sec : 演出确定性时钟（秒），同值 → 同画面
    //   wind : 风倾斜系数（0=垂直，>0 向右斜）
    static void draw(ImDrawList* draw_list, const ImVec2& stage_min,
                     const ImVec2& stage_max, float time_sec, float wind) {
        if (draw_list == nullptr) return;
        const float stage_w = stage_max.x - stage_min.x;
        const float stage_h = stage_max.y - stage_min.y;
        if (stage_w <= 1.0f || stage_h <= 1.0f) return;

        // 设计空间 → 舞台像素的等比缩放
        const float sx = stage_w / kDesignWidth;
        const float sy = stage_h / kDesignHeight;

        for (const Raindrop& r : raindrops()) {
            // 循环下落（落底回顶）
            float y = std::fmod(r.y0 + r.speed * time_sec, kDesignHeight);
            if (y < 0.0f) y += kDesignHeight;
            // 沿风向倾斜：x 随 y 的下落量偏移 wind 比例（风越大越斜）
            const float fall = y - r.y0;
            float x = r.x0 + wind * fall;
            x = std::fmod(x, kDesignWidth);
            if (x < 0.0f) x += kDesignWidth;

            // 设计空间 → 舞台像素
            const float px = stage_min.x + x * sx;
            const float py = stage_min.y + y * sy;
            // 雨丝长度（沿速度方向，风越大越斜）：竖直分量 = length * sy，
            // 水平分量 = 竖直分量 × wind（风越大越斜）。
            const float len_y = r.length * sy;
            const float len_x = len_y * wind * 0.15f;  // 轻微倾斜（风大更斜）
            const int   a = int(r.alpha * 255.0f + 0.5f);
            if (a <= 0) continue;
            // 雨丝：细长竖条（略斜），半透明偏白
            draw_list->AddLine(ImVec2(px, py), ImVec2(px + len_x, py + len_y),
                               IM_COL32(210, 225, 255, a), 1.5f);
        }
    }

private:
    // 用固定种子派生静态参数（和雪共用 kSeed ^ 常数，避免和雪完全同步；
    // 雨的区间不同：快、细、密）。
    static std::vector<Raindrop> make_raindrops() {
        std::mt19937 rng(20261130u ^ 0x59595959u);  // 不同种子，避免和雪完全同步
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
};

} // namespace gal::game
