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
#include <vector>

#include "gal/game/rain_model.h"   // 雨的确定性核心模型（SnowBlossom 改进）

namespace gal::game {

class RainParticles {
public:
    static constexpr int   kNumLayers    = 3;
    static constexpr int   kPerLayer     = 120;      // 每层雨丝数（雨比雪密）
    static constexpr int   kNumParticles = kNumLayers * kPerLayer;
    static constexpr float kDesignWidth  = 640.0f;   // 设计空间（16:9，与雪一致）
    static constexpr float kDesignHeight = 360.0f;

    // Raindrop / 静态参数表 / 位置&可见性（evaluate_rain）全部来自
    // gal::game::rain_model（零依赖核心头）——这里不再各自维护一份，避免两处数学漂移。
    // SnowBlossom 改进（gaussian 分布 / border 缓冲 / start 错开生成）落在 rain_model.h。
    using Raindrop = rain_model::Raindrop;   // 保留旧名字的可读性别名

    // 逐滴雨回调（设计空间坐标）：遍历顺序与 rain_model::raindrops() 一致
    // （SnowBlossom：按 start_delay 升序）。t < start_delay 的雨滴尚未出现，跳过。
    // 位置/可见性全部来自 rain_model::evaluate_rain（border 缓冲 + start 错开 + 风斜）。
    template <typename Fn>
    static void each_raindrop(float time_sec, float wind, Fn&& emit) {
        for (const rain_model::Raindrop& r : raindrops()) {
            float x = 0.0f, y = 0.0f;
            bool visible = false;
            rain_model::evaluate_rain(r, time_sec, wind, x, y, visible);
            if (!visible) continue;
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

        for (const rain_model::Raindrop& r : raindrops()) {
            // 位置/可见性来自 rain_model（border 缓冲 + start 错开 + 风斜）
            float x = 0.0f, y = 0.0f;
            bool visible = false;
            rain_model::evaluate_rain(r, time_sec, wind, x, y, visible);
            if (!visible) continue;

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
    // 静态参数表直接复用零依赖核心模型（SnowBlossom 改进：gaussian 分布 +
    // border 缓冲 + start 错开生成），与 rain_model.h 保持同一份确定性数学。
    static const std::vector<rain_model::Raindrop>& raindrops() {
        return rain_model::raindrops();
    }
};

} // namespace gal::game
