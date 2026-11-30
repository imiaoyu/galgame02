#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雪粒子 —— 播放器实时渲染用（ImDrawList 渲染层）
//
// 粒子公式 / 静态参数 / evaluate 全部在 snow_model.h（零依赖核心头），
// 本文件只负责「把整片雪画到 ImDrawList 上」。落地版与 poc/particle_snow/snow.cpp
// 共用同一份 snow_model.h，保证「实机雪 == 离线 PNG 雪」，不再人肉同步两份公式。
//
// 时间语义：draw 的 time_sec 必须来自**演出确定性时钟**（暂停不前进、跳转跟随、
// 读档复位），而不是 wall-clock 或逐帧累加的帧时长。同 t → 同画面。
//
// 用法（在已有 ImGui 帧里）：
//     gal::game::SnowParticles::draw(ImGui::GetForegroundDrawList(),
//                                    stage_min, stage_max, time_sec);
// stage_min/stage_max 必须是 RuntimeStage 实际渲染的舞台矩形（屏幕像素坐标），
// 由 RuntimeStage::stage_rect() 提供，**不要**在调用方按 DisplaySize 另算一遍。
// 无跨帧累积状态，draw 是纯函数。
// ---------------------------------------------------------------------------

#include "gal/game/snow_model.h"

#include "imgui.h"

#include <utility>

namespace gal::game {

class SnowParticles {
public:
    // 以下常量由 snow_model 提供，这里别名保留旧调用点的可读性。
    static constexpr int   kNumLayers    = snow_model::kNumLayers;
    static constexpr int   kPerLayer     = snow_model::kPerLayer;
    static constexpr int   kNumParticles = snow_model::kNumParticles;
    static constexpr float kDesignWidth  = snow_model::kDesignWidth;
    static constexpr float kDesignHeight = snow_model::kDesignHeight;
    static constexpr std::uint32_t kSeed = snow_model::kSeed;

    using ScreenPos = snow_model::ScreenPos;
    using Particle  = snow_model::Particle;

    // 复现性自检：同一 t 算两遍应完全一致（供测试/自检调用）。
    static bool self_check(float t) {
        const std::vector<Particle>& ps = snow_model::particles();
        for (int i = 0; i < kNumParticles; ++i) {
            const ScreenPos a = snow_model::evaluate(ps[i], t);
            const ScreenPos b = snow_model::evaluate(ps[i], t);
            if (a.x != b.x || a.y != b.y || a.size != b.size || a.alpha != b.alpha) {
                return false;
            }
        }
        return true;
    }

    // 逐粒子回调（设计空间坐标）：遍历顺序与 PoC render_frame 一致。
    template <typename Fn>
    static void each_particle(float time_sec, Fn&& emit) {
        snow_model::each_particle(time_sec, std::forward<Fn>(emit));
    }

    // 把整片雪画到 DrawList 上。
    //   draw_list : 目标绘制列表（建议 GetForegroundDrawList，盖在舞台与 UI 之上）
    //   stage_min/stage_max : 舞台矩形在屏幕上的像素坐标（来自 RuntimeStage::stage_rect）
    //   time_sec : 演出确定性时钟（秒），同值 → 同画面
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
};

} // namespace gal::game
