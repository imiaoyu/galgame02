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
    // 覆盖全部输出字段：位置 / 大小 / 透明度 / 椭圆形状 / 旋转角（逐字段比对）。
    static bool self_check(float t) {
        const std::vector<Particle>& ps = snow_model::particles();
        for (int i = 0; i < kNumParticles; ++i) {
            const ScreenPos a = snow_model::evaluate(ps[i], t);
            const ScreenPos b = snow_model::evaluate(ps[i], t);
            if (a.x != b.x || a.y != b.y || a.size != b.size || a.alpha != b.alpha
                || a.shape_ax != b.shape_ax || a.shape_ay != b.shape_ay
                || a.rot != b.rot) {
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

private:
    // 把一片雪画成「柔和羽化的旋转椭圆」。
    // 真雪花边缘柔和渐隐、形状不规则，不是硬边实心圆。做法：把椭圆当成凸多边形
    // 分 **3 层同心** 填充（外层 alpha 低、内层 alpha 高），叠加出径向渐隐的软边，
    // 近似一个预生成的径向渐变雪点纹理——但**无需纹理资源、无需绑定 GL 纹理**，
    // 且每层顶点完全由 (cx, cy, size, shape_ax, shape_ay, rot) 算出 → 确定性可复现。
    //
    //   kLayers[i] = { 半径比例, alpha 比例 }：外圈大而淡（羽化晕），内核小而实。
    //   3 层叠加后中心不透明度接近基准 alpha，边缘平滑过渡到 0，硬边消失。
    struct FeatherLayer { float radius_scale; float alpha_scale; };
    static constexpr FeatherLayer kFeatherLayers[3] = {
        { 1.00f, 0.30f },   // 外晕：最淡，负责柔化边缘
        { 0.66f, 0.55f },   // 中层
        { 0.36f, 1.00f },   // 内核：最实，撑起雪点的“芯”
    };

    // 用凸多边形填充一个旋转椭圆（cx,cy 中心；rx,ry 两半轴；rot 旋转角；seg 段数）。
    static void add_soft_ellipse(ImDrawList* dl, float cx, float cy, float rx, float ry,
                                 float rot, int seg, ImU32 col) {
        ImVec2 pts[16];
        const float cr = std::cos(rot), sr = std::sin(rot);
        for (int s = 0; s < seg; ++s) {
            const float a = float(s) * (6.2831853f / float(seg));
            const float lx = std::cos(a) * rx;   // 椭圆局部坐标
            const float ly = std::sin(a) * ry;
            pts[s].x = cx + lx * cr - ly * sr;   // 旋转到屏幕坐标
            pts[s].y = cy + lx * sr + ly * cr;
        }
        dl->AddConvexPolyFilled(pts, seg, col);
    }

public:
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
            const float radius = s.size * sx; // 基准半径随舞台等比缩放（近大远小）
            const int alpha = int(s.alpha * 255.0f + 0.5f);
            if (alpha <= 0) return;

            if (radius >= 2.0f) {
                // 柔和羽化椭圆：逐层缩放半径、按比例衰减 alpha，叠加出软边渐隐。
                const float rx0 = radius * s.shape_ax;       // 椭圆半长轴
                const float ry0 = radius * s.shape_ay;       // 椭圆半短轴
                constexpr int kSeg = 12;                     // 段数固定 → 确定性
                for (const FeatherLayer& L : kFeatherLayers) {
                    const int la = int(float(alpha) * L.alpha_scale + 0.5f);
                    if (la <= 0) continue;
                    add_soft_ellipse(draw_list, px, py,
                                     rx0 * L.radius_scale, ry0 * L.radius_scale,
                                     s.rot, kSeg, IM_COL32(255, 255, 255, la));
                }
            } else if (radius >= 1.0f) {
                // 中等偏小：单层柔和圆（羽化收益变小，省顶点）
                draw_list->AddCircleFilled(ImVec2(px, py), radius,
                                           IM_COL32(255, 255, 255, alpha), 8);
            } else {
                // 极小粒子退化为 1~2px 方块，避免半径 <1 被裁成不可见
                const float half = radius >= 0.5f ? 1.0f : 0.5f;
                draw_list->AddRectFilled(ImVec2(px - half, py - half),
                                         ImVec2(px + half, py + half),
                                         IM_COL32(255, 255, 255, alpha));
            }
        });
    }
};

} // namespace gal::game
