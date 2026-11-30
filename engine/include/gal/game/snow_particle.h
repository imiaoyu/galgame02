#pragma once

// ---------------------------------------------------------------------------
// 确定性（deterministic）下雪粒子 —— 播放器实时渲染用（ImDrawList 渲染层）
//
// 粒子公式 / 静态参数 / evaluate / 分形雪花几何 全部在 snow_model.h（零依赖核心头），
// 本文件只负责「把整片雪画到 ImDrawList 上」。落地版与 poc/particle_snow/snow.cpp
// 共用同一份 snow_model.h，保证「实机雪 == 离线 PNG 雪」，不再人肉同步两份公式。
//
// ★ 分形雪花升级（本轮）：每片雪不再画「柔和白圆盘」，而是**程序化六瓣分形雪花**——
//   中心芯 + 6 条主辐射枝 + 每枝两段侧分叉 + 极淡外圈光晕。每片雪的枝长比例 / 分叉
//   起点 / 分叉长度 / 分叉张开角 / 芯半径由 seed 派生（形状各不相同），整体旋转随 t
//   缓慢自转——但仍是 f(t, seed) 的纯函数，无跨帧累积状态，同 t → 同画面可复现。
//
// 时间语义：draw 的 time_sec 必须来自**演出确定性时钟**（暂停不前进、跳转跟随、
// 读档复位），而不是 wall-clock 或逐帧累加的帧时长。同 t → 同画面。
//
// 用法（在已有 ImGui 帧里）：
//     gal::game::SnowParticles::draw(ImGui::GetForegroundDrawList(),
//                                    stage_min, stage_max, time_sec);
// stage_min/stage_max 必须是 RuntimeStage 实际渲染的舞台矩形（屏幕像素坐标），
// 由 RuntimeStage::stage_rect() 提供，**不要**在调用方按 DisplaySize 另算一遍。
// ---------------------------------------------------------------------------

#include "gal/game/snow_model.h"

#include "imgui.h"

#include <cmath>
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
    // 雪花几何（flake）是 seed 的静态参数、不随 t 变；位置/大小/alpha/rot 是 t 的
    // 解析式，逐字段比对即可覆盖「同 t 可复现」。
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
    // ★ 把一片雪画成「程序化六瓣分形雪花」（取代旧的柔和白圆盘）。
    //
    // 结构：中心实心芯 + 6 条主辐射枝 + 每枝两段侧分叉 + 极淡外圈光晕。所有几何来自
    // snow_model 的归一化线段规格（make_snowflake_strokes，主枝长=1），这里只负责
    // ① 把局部端点按 (cx, cy, size, rot) 旋转缩放到屏幕像素；② 用 AddLine 描边、
    // AddCircleFilled 画芯与光晕。线宽随字号缩放，alpha 分层（主枝实、分叉淡、光晕极淡）
    // 让硬线看起来柔和。无状态、纯函数：同 (t, seed) → 同一串 DrawList 命令 → 可复现。
    //
    //   cx,cy : 雪花中心（屏幕像素）
    //   size  : 主枝长（屏幕像素，由调用方按基准半径 × 形状比例算好）
    //   rot   : 整体旋转角（rad，evaluate 给出的确定性慢自转）
    //   flake : 该片雪的归一化几何（seed 派生，每片枝长/分叉/角度不同）
    //   alpha : 基准不透明度 0..255
    //   detail: 0=只画主枝（远景简化） 1=主枝+第一段分叉 2=完整（主枝+两段分叉）
    static void draw_snowflake(ImDrawList* dl, float cx, float cy, float size,
                               float rot, const snow_model::SnowflakeShape& flake,
                               int alpha, int detail) {
        // 极淡光晕：外圈一个软圆垫底，柔化整片雪的硬线条（半径略大于主枝长）
        const float glow_r = size * 1.2f;
        const int   glow_a = int(float(alpha) * 0.14f + 0.5f);
        if (glow_a > 0)
            dl->AddCircleFilled(ImVec2(cx, cy), glow_r,
                                IM_COL32(255, 255, 255, glow_a), 16);

        // 展开 30 段描边（6 瓣 × [主枝 + 2 段分叉 × 2 侧]），按 detail 裁剪，
        // 局部坐标 → 屏幕像素（旋转 rot + 缩放 size + 平移中心）。
        snow_model::FlakeStroke strokes[snow_model::kFlakeArms * 5];
        snow_model::make_snowflake_strokes(flake, strokes);
        const float cr = std::cos(rot), sr = std::sin(rot);
        for (const snow_model::FlakeStroke& st : strokes) {
            // detail 0：只画主枝（st.a==1.0）；1：主枝+第一段分叉（a>=0.7）；
            // 2：全部（含末端第二段分叉 a==0.6）。
            if (detail == 0 && st.a < 1.0f) continue;
            if (detail == 1 && st.a < 0.7f) continue;
            const float x0 = cx + (st.x0 * cr - st.y0 * sr) * size;
            const float y0 = cy + (st.x0 * sr + st.y0 * cr) * size;
            const float x1 = cx + (st.x1 * cr - st.y1 * sr) * size;
            const float y1 = cy + (st.x1 * sr + st.y1 * cr) * size;
            // 线宽随字号缩放 + 按 stroke 层级递减：主枝最粗，分叉更细。
            const float w = size * (st.a >= 1.0f ? 0.17f
                                  : st.a >= 0.7f ? 0.12f : 0.08f);
            const int   a = int(float(alpha) * st.a + 0.5f);
            if (a <= 0) continue;
            dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1),
                        IM_COL32(255, 255, 255, a), w);
        }

        // 中心芯：实心小圆（六瓣辐射的“结”），撑起雪花的视觉重心。
        const float core_r = size * flake.core_r;
        const int   core_a = int(float(alpha) * 0.95f + 0.5f);
        if (core_r > 0.3f && core_a > 0)
            dl->AddCircleFilled(ImVec2(cx, cy), core_r,
                                IM_COL32(255, 255, 255, core_a), 10);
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

        // 三层景深决定雪花细节层级：远景小→只画主枝（省顶点、更朦胧），
        // 中景→主枝+第一段分叉，近景大→完整分形结构（两段分叉）。层级是 layer 的
        // 静态函数，与 t 无关，不影响确定性。
        static constexpr int kLayerDetail[snow_model::kNumLayers] = { 0, 1, 2 };

        const std::vector<Particle>& ps = snow_model::particles();
        int idx = 0; // 与 make_particles 的填充顺序一致（层优先，层内递增）
        each_particle(time_sec, [&](const ScreenPos& s) {
            const Particle& p = ps[idx++];
            const float px = stage_min.x + s.x * sx;
            const float py = stage_min.y + s.y * sy;
            // 主枝长：基准半径 × 椭圆比例（近大远小 + 形状个性），随舞台等比缩放。
            const float size = s.size * sx * 0.5f * (s.shape_ax + s.shape_ay);
            const int alpha = int(s.alpha * 255.0f + 0.5f);
            if (alpha <= 0) return;

            const int detail = kLayerDetail[p.layer];
            if (size >= 2.0f) {
                // 完整/分层分形雪花
                draw_snowflake(draw_list, px, py, size, s.rot, p.flake, alpha, detail);
            } else if (size >= 1.2f) {
                // 偏小：简化成主枝雪花（detail 0）+ 芯，仍保有六瓣辨识度
                draw_snowflake(draw_list, px, py, size, s.rot, p.flake, alpha, 0);
            } else if (size >= 0.7f) {
                // 很小：退化为柔和圆点（保留柔化，避免线段糊成一团）
                draw_list->AddCircleFilled(ImVec2(px, py), size,
                                           IM_COL32(255, 255, 255, alpha), 8);
            } else {
                // 极小粒子退化为 1~2px 方块，避免半径 <1 被裁成不可见
                const float half = size >= 0.5f ? 1.0f : 0.5f;
                draw_list->AddRectFilled(ImVec2(px - half, py - half),
                                         ImVec2(px + half, py + half),
                                         IM_COL32(255, 255, 255, alpha));
            }
        });
    }
};

} // namespace gal::game
