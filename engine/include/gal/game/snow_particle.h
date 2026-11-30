#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雪粒子 —— 播放器实时渲染用（ImDrawList 渲染层）
//
// 粒子公式 / 静态参数 / evaluate 全部在 snow_model.h（零依赖核心头），
// 本文件只负责「把整片雪画到 ImDrawList 上」。落地版与 poc/particle_snow/snow.cpp
// 共用同一份 snow_model.h，保证「实机雪 == 离线 PNG 雪」，不再人肉同步两份公式。
//
// ★ 柔和径向渐变纹理 sprite（本轮）：每片雪不再用多层同心圆 / 分形线段拼，
//   而是**启动时（首次 draw）程序生成一张柔和水滴纹理**（径向渐变：中心白 alpha 高、
//   边缘透明，gaussian-like falloff，像失焦光斑 / bokeh），缓存为一张 GL 纹理，
//   之后每片雪用 AddImage 贴这同一张纹理（1 个 quad / 片）。每片雪的**位置 / 大小 /
//   alpha 仍全部来自 evaluate(p,t) 的解析式**（f(t,seed) 纯函数，无跨帧累积状态），
//   纹理本身是固定的一张图、不随 t 变 → 同 t → 同画面，可复现。
//
// 时间语义：draw 的 time_sec 必须来自**演出确定性时钟**（暂停不前进、跳转跟随、
// 读档复位），而不是 wall-clock 或逐帧累加的帧时长。同 t → 同画面。
//
// 用法（在已有 ImGui 帧里）：
//     gal::game::SnowParticles::draw(ImGui::GetForegroundDrawList(),
//                                    stage_min, stage_max, time_sec);
// stage_min/stage_max 必须是 RuntimeStage 实际渲染的舞台矩形（屏幕像素坐标），
// 由 RuntimeStage::stage_rect() 提供，**不要**在调用方按 DisplaySize 另算一遍。
//
// ★ 纯图元柔和雪 sprite（本轮，修复「几何碎片」bug）：此前每片雪用一张程序生成的
//   GL 纹理 + AddImage 贴图。但真机截图显示雪花变成了「方块 / 三角 / 各种字的几何碎片」
//   —— 根因是 GL 纹理路径不可靠：若 build_soft_dot_texture() 在 GL context 状态不对时
//   返回一个**无效/垃圾纹理名**（非 0，故不会触发退回圆点），AddImage 就拿坏纹理采样，
//   采到 font atlas / 乱数据 → 渲染成几何碎片。另外极小雪 radius<1 退化成 AddRectFilled
//   方块，也贡献了几何观感。
//   现改为**纯 ImDrawList 图元**：每片雪画若干层同心圆（半径/alpha 从外到内递增），
//   叠加出径向渐变的柔和圆点观感。全程只用顶点图元（AddCircleFilled），**零纹理依赖**，
//   不可能采到 font atlas/乱数据 → 彻底消除几何碎片。确定性数学（evaluate）一行未改，
//   每片雪的位置/大小/alpha 仍是 f(t,seed) 解析式，同 t → 同画面，可复现。
//   代价：每片雪 4 个图元（vs 纹理 1 quad），420 片 ≈ 1680 图元/帧，仍很轻。
//
// GL 依赖：已移除。不再 include SDL_opengl、不再生成 GL 纹理。draw() 纯 ImDrawList
// 图元，任何环境下观感一致（不再有 GL 纹理生成失败退回的问题），仍确定性可复现。
// ---------------------------------------------------------------------------

#include "gal/game/snow_model.h"

#include "imgui.h"

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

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
    // 绘制方式（纹理 sprite）不影响这里——evaluate 的确定性数学一行未改。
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
    // -----------------------------------------------------------------------
    // 柔和圆点（纯图元，径向渐变）：不再用 GL 纹理，改用多层同心圆叠加。
    //
    // 每片雪画 kSoftLayers 层 AddCircleFilled：从最外层（半径最大、alpha 最低）到
    // 最内层（半径最小、alpha 最高），叠加出中心实、边缘柔和透明的径向渐变，
    // 观感接近柔和水滴/失焦光斑（gaussian falloff）。全程只有顶点图元，
    // **不依赖任何纹理 ID** → 不可能采到 font atlas/乱数据 → 不会出现几何碎片。
    //
    // 层数 kSoftLayers=6（比早期 4 层更平滑）：外→内 半径比例递减，
    // 每层基 alpha 按高斯曲线递增（最外层仅 0.06，边缘几乎无台阶 → 消除早期 4 层
    // 最低外层 0.22 造成的「环状光晕」硬边界）。因 AddCircleFilled 是不透明叠加
    // （后画盖前画），由外向内画得到平滑渐变。中心合成 alpha ≈ 0.80，边缘趋 0。
    // -----------------------------------------------------------------------
    static constexpr int   kSoftLayers = 6;
    static constexpr float kSoftRadius[kSoftLayers] = {1.00f, 0.85f, 0.68f, 0.50f, 0.32f, 0.16f};
    static constexpr float kSoftAlpha[kSoftLayers]  = {0.06f, 0.10f, 0.16f, 0.24f, 0.34f, 0.45f};

    // 把一片雪画成「柔和径向渐变圆点」（多层同心圆，由外向内）。
    //   cx,cy : 雪花中心（屏幕像素）   r : 外层半径（屏幕像素）
    //   alpha : 整体不透明度 0..255（各层再乘自身的渐变权重）
    static void draw_soft_dot(ImDrawList* dl, float cx, float cy, float r, int alpha) {
        for (int i = 0; i < kSoftLayers; ++i) {
            const float rr = r * kSoftRadius[i];
            if (rr < 0.5f) break; // 层太小就不画，避免亚像素噪音
            const int a = int(float(alpha) * kSoftAlpha[i] + 0.5f);
            if (a <= 0) continue;
            dl->AddCircleFilled(ImVec2(cx, cy), rr,
                                IM_COL32(255, 255, 255, a), 24);
        }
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

        // 柔和圆点用纯图元（多层同心圆），无纹理依赖，任何环境观感一致。
        each_particle(time_sec, [&](const ScreenPos& s) {
            const float px = stage_min.x + s.x * sx;
            const float py = stage_min.y + s.y * sy;
            const float radius = s.size * sx; // 近大远小，随舞台等比缩放
            const int alpha = int(s.alpha * 255.0f + 0.5f);
            if (alpha <= 0) return;

            // 一律画柔和径向渐变圆点（多层同心圆叠加）。极小雪 draw_soft_dot 内部
            // 会因各层 rr<0.5 提前 break，最内层退化成 ~1px 实心圆点——不再是方块。
            if (radius >= 0.5f) {
                draw_soft_dot(draw_list, px, py, radius, alpha);
            } else {
                // 亚像素雪：画 1px 微圆点，保持可见又不突兀
                draw_list->AddCircleFilled(ImVec2(px, py), 0.75f,
                                           IM_COL32(255, 255, 255, alpha), 8);
            }
        });
    }
};

} // namespace gal::game
