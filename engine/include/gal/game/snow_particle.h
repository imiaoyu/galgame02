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
// GL 依赖：纹理生成走 glGenTextures/glTexImage2D（与 texture_manager.cpp 同一套
// SDL_opengl.h 原型）。draw() 在 player/editor 的主线程 ImGui 帧内被调用，此刻
// GL context 已 current（sdl_imgui_host 在主线程 CreateContext + RenderDrawData），
// 故首次 draw 时惰性生成一次即可。纹理生成失败（取不到 context / id==0）时，
// 自动退回旧的 AddCircleFilled 柔和圆点，保证任何环境下都不崩、仍可复现。
// ---------------------------------------------------------------------------

#include "gal/game/snow_model.h"

#include "imgui.h"

#include <SDL3/SDL_opengl.h> // gl* 原型（仅声明，不引 SDL 其它功能）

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
    // 柔和水滴纹理（径向渐变）：程序生成一次、缓存复用。
    //
    // 64x64 RGBA：RGB 恒为白，alpha 从中心 255 平滑衰减到边缘 0（gaussian-like）。
    // 用平滑下降曲线而非硬边，配合 AddImage 的 col alpha 相乘，得到边缘柔和、
    // 中心实的「模糊圆点 / bokeh」观感。纹理是**固定的一张图**（不随 t/seed 变），
    // 因此不影响确定性——每片雪的个体差异只来自 evaluate 给的位置/大小/alpha。
    // -----------------------------------------------------------------------
    static constexpr int kTexSize = 64;

    static unsigned int build_soft_dot_texture() {
        // 生成径向渐变像素数据：中心 alpha 高、边缘 0，平滑 falloff。
        std::vector<std::uint8_t> px(size_t(kTexSize) * kTexSize * 4);
        const float half = float(kTexSize) * 0.5f;
        for (int y = 0; y < kTexSize; ++y) {
            for (int x = 0; x < kTexSize; ++x) {
                // 归一化到中心的距离 0..1（像素中心对齐）
                const float dx = (float(x) + 0.5f - half) / half;
                const float dy = (float(y) + 0.5f - half) / half;
                float d = std::sqrt(dx * dx + dy * dy);
                if (d > 1.0f) d = 1.0f;
                // gaussian-like falloff：中心实、边缘柔和透明（柔和水滴/失焦光斑）
                const float a = std::exp(-4.5f * d * d);
                std::uint8_t* o = &px[(size_t(y) * kTexSize + x) * 4];
                o[0] = 255; o[1] = 255; o[2] = 255;
                o[3] = std::uint8_t(a * 255.0f + 0.5f);
            }
        }
        unsigned int tex = 0;
        glGenTextures(1, &tex);
        if (tex == 0) return 0; // 取不到 GL 纹理名（无 context 等）→ 调用方退回圆点
        glBindTexture(GL_TEXTURE_2D, tex);
        // 纹理对称（径向渐变），无需上下翻转；上传 RGBA 数据
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kTexSize, kTexSize, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0); // 恢复状态，避免干扰其他 GL 使用者
        return tex;
    }

    // 首次 draw 时惰性生成一次、之后复用（进程内只此一张）。
    // 返回 0 表示纹理不可用 → draw 退回 AddCircleFilled 柔和圆点。
    static unsigned int soft_dot_texture() {
        static const unsigned int kTex = build_soft_dot_texture();
        return kTex;
    }

    // 把一片雪画成「柔和径向渐变纹理 sprite」（1 个 quad，AddImage）。
    //   cx,cy : 雪花中心（屏幕像素）   r : 半径（屏幕像素）
    //   alpha : 不透明度 0..255（与纹理自身 alpha 渐变相乘 → 最终柔和度）
    static void draw_soft_sprite(ImDrawList* dl, unsigned int tex,
                                 float cx, float cy, float r, int alpha) {
        // 纹理铺满 [cx-r, cx+r] × [cy-r, cy+r] 的正方形 quad；UV 全图 0..1。
        const ImVec2 tmin(cx - r, cy - r);
        const ImVec2 tmax(cx + r, cy + r);
        dl->AddImage(static_cast<ImTextureID>(static_cast<std::intptr_t>(tex)),
                     tmin, tmax,
                     ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                     IM_COL32(255, 255, 255, alpha));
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

        // 柔和水滴纹理：首次调用惰性生成一次，之后整个进程复用同一张。
        const unsigned int tex = soft_dot_texture();

        each_particle(time_sec, [&](const ScreenPos& s) {
            const float px = stage_min.x + s.x * sx;
            const float py = stage_min.y + s.y * sy;
            const float radius = s.size * sx; // 近大远小，随舞台等比缩放
            const int alpha = int(s.alpha * 255.0f + 0.5f);
            if (alpha <= 0) return;

            if (radius >= 1.0f) {
                if (tex != 0) {
                    // 柔和径向渐变 sprite：1 quad / 片（纹理 alpha × col alpha）
                    draw_soft_sprite(draw_list, tex, px, py, radius, alpha);
                } else {
                    // 纹理不可用（无 GL context）→ 退回柔和圆点，观感接近、仍可复现
                    draw_list->AddCircleFilled(ImVec2(px, py), radius,
                                               IM_COL32(255, 255, 255, alpha), 16);
                }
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
