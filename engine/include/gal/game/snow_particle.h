#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雪粒子 —— 播放器实时渲染用
//
// 复用 poc/particle_snow/snow.cpp 已验证的确定性公式：粒子位置**不是**逐帧
// 累积的状态，而是时间 t 的解析函数
//     y = (y0 + speed * t) % height          —— 循环下落
//     x = (x0 + drift * sin(t*freq + phase)) % width —— 正弦漂移 + 水平环绕
// 因此同 t 结果可复现（存档读档 / 回看跳转都能精确还原同一片雪）。
//
// 设计空间沿用 PoC 的 640x360（16:9），与播放器舞台（RuntimeStage 的
// kStageAspect = 16/9）同比例，映射到实际像素时按舞台矩形等比缩放即可。
//
// 用法（在已有 ImGui 帧里）：
//     gal::game::SnowParticles::instance().draw(ImGui::GetForegroundDrawList(),
//                                               stage_min, stage_max, time_sec);
// 无跨帧累积状态，draw 是纯函数；粒子静态参数只在首次用到时由固定种子派生一次。
// ---------------------------------------------------------------------------

#include "imgui.h"

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace gal::game {

class SnowParticles {
public:
    static constexpr int   kNumLayers      = 3;
    static constexpr int   kPerLayer       = 140;              // 每层粒子数
    static constexpr int   kNumParticles   = kNumLayers * kPerLayer;
    static constexpr float kDesignWidth    = 640.0f;            // PoC 设计空间
    static constexpr float kDesignHeight   = 360.0f;
    static constexpr std::uint32_t kSeed   = 20261130u;         // 与 PoC 同种子

    // 单个粒子在时间 t 的屏幕位置（设计空间坐标）。纯函数，无副作用。
    struct ScreenPos {
        float x = 0.0f, y = 0.0f, size = 0.0f, alpha = 0.0f;
    };

    // 复现性自检：同一 t 算两遍应完全一致（供测试/自检调用）。
    static bool self_check(float t) {
        const std::vector<Particle>& ps = particles();
        for (int i = 0; i < kNumParticles; ++i) {
            const ScreenPos a = evaluate(ps[i], t);
            const ScreenPos b = evaluate(ps[i], t);
            if (a.x != b.x || a.y != b.y || a.size != b.size || a.alpha != b.alpha) {
                return false;
            }
        }
        return true;
    }

    // 逐粒子回调（设计空间坐标）：核心计算的唯一定义点。
    // draw() 用它驱动 ImDrawList；测试/可视化可直接给回调栅格化，保证走同一份公式。
    template <typename Fn>
    static void each_particle(float time_sec, Fn&& emit) {
        const std::vector<Particle>& ps = particles();
        // 远 → 近遍历，近景后画覆盖远景，制造景深（与 PoC render_frame 同序）
        for (int L = 0; L < kNumLayers; ++L) {
            for (int i = 0; i < kNumParticles; ++i) {
                const Particle& p = ps[i];
                if (p.layer != L) continue;
                emit(evaluate(p, time_sec));
            }
        }
    }

    // 把整片雪画到 DrawList 上。
    //   draw_list : 目标绘制列表（建议 GetForegroundDrawList，盖在舞台与 UI 之上）
    //   stage_min/stage_max : 舞台矩形在屏幕上的像素坐标（16:9 letterbox）
    //   time_sec : 演出时钟（秒），同值 → 同画面
    static void draw(ImDrawList* draw_list, const ImVec2& stage_min,
                     const ImVec2& stage_max, float time_sec) {
        if (draw_list == nullptr) return;
        const float stage_w = stage_max.x - stage_min.x;
        const float stage_h = stage_max.y - stage_min.y;
        if (stage_w <= 1.0f || stage_h <= 1.0f) return;

        // 设计空间 → 舞台像素的等比缩放（两者同为 16:9，x/y 缩放一致）
        const float sx = stage_w / kDesignWidth;
        const float sy = stage_h / kDesignHeight;

        each_particle(time_sec, [&](const ScreenPos& s) {
            const float px = stage_min.x + s.x * sx;
            const float py = stage_min.y + s.y * sy;
            const float radius = s.size * sx; // 近大远小随舞台等比缩放
            const int alpha = int(s.alpha * 255.0f + 0.5f);
            if (alpha <= 0) return;
            const ImU32 col = IM_COL32(255, 255, 255, alpha);
            if (radius >= 1.0f) {
                draw_list->AddCircleFilled(ImVec2(px, py), radius, col);
            } else {
                // 极小粒子退化为 1~2px 方块，避免半径 <1 被裁成不可见
                const float half = radius >= 0.5f ? 1.0f : 0.5f;
                draw_list->AddRectFilled(ImVec2(px - half, py - half),
                                         ImVec2(px + half, py + half), col);
            }
        });
    }

private:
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

    // 用固定种子派生静态参数：种子固定 → 参数固定 → 任意 t 可复现。
    // 数值区间与 PoC make_particles 完全一致，保证与离线 PNG 同一套雪。
    static const std::vector<Particle>& particles() {
        static const std::vector<Particle> ps = [] {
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
        }();
        return ps;
    }

    // ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态（与 PoC evaluate 一致）。
    static ScreenPos evaluate(const Particle& p, float t) {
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
};

} // namespace gal::game
