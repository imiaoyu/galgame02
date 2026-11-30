// =============================================================================
// 确定性（deterministic）下雪粒子 PoC
//
// 核心思想：雪粒子的位置**不是**逐帧累积更新的状态，而是时间 t 的解析函数：
//     (x, y, size, alpha) = f(t, particle_seed)
// 任意时刻 t 直接算出每个粒子的位置，与是否逐帧播放无关，
// 因此存档读档 / 回看跳转 / 快进都能精确复现同一画面。
//
// 本程序：
//   1) 用固定随机种子生成 N 个粒子的静态参数（x0/y0/speed/drift/freq/phase/层）
//   2) 对给定 t 计算每个粒子的 (x, y, size, alpha)，软件光栅化到 RGBA8 帧缓冲
//   3) 把帧缓冲写成 PNG（自带最小 PNG 编码器，不依赖任何第三方库）
//   4) 对 t=0/1/2 各写一张 PNG；并做一次可复现性自检：
//      同一 t 计算两遍，逐字节比较位置数组，必须完全一致
//
// 编译：见 README.md（MSVC: cl /std:c++17 /utf-8 /O2 snow.cpp）
// =============================================================================

#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>

// ---------------------------------------------------------------------------
// 确定性雪粒子核心模型（零依赖）：Particle / make_particles / particles /
// evaluate / ScreenPos 全部来自这份共享头，与落地版 snow_particle.h 共用同一份
// 公式——改一处两边同步，保证「实机雪 == 离线 PNG 雪」，不再人肉保持两份一致。
// 相对路径让本 PoC 仍可脱离主工程单独编译（cl /std:c++17 /utf-8 /O2 snow.cpp），
// 而 snow_model.h 本身不 include imgui / 任何第三方库，所以 PoC 不必链引擎。
// ---------------------------------------------------------------------------
#include "../../include/gal/game/snow_model.h"

using gal::game::snow_model::Particle;
using gal::game::snow_model::ScreenPos;
using gal::game::snow_model::evaluate;
using gal::game::snow_model::make_particles;
using gal::game::snow_model::kNumParticles;

// ---------------------------------------------------------------------------
// 1) PNG 写出：共享的最小编码器（poc/common/min_png.h，header-only、零第三方依赖）
// ---------------------------------------------------------------------------
#include "../common/min_png.h"

// ---------------------------------------------------------------------------
// 2) 确定性雪粒子模型：见上方 include 的 snow_model.h（共享核心头）。
//    设计空间常量 kDesignWidth/kDesignHeight、Particle、ScreenPos、evaluate、
//    make_particles 全部来自那里；本文件只保留 PoC 自己的软件光栅化渲染层。
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 3) 极简软件光栅化：把背景渐变 + 雪粒画到 RGBA8 帧缓冲
// ---------------------------------------------------------------------------
namespace {

using gal::game::snow_model::kDesignHeight;
using gal::game::snow_model::kDesignWidth;
using gal::game::snow_model::kNumLayers;
using gal::game::snow_model::SnowflakeShape;
using gal::game::snow_model::FlakeStroke;
using gal::game::snow_model::kFlakeArms;
using gal::game::snow_model::make_snowflake_strokes;

// 画一个边缘柔和的实心圆（对应 ImDrawList::AddCircleFilled，用于中心芯/光晕/极小雪）。
static void draw_soft_dot(std::vector<uint8_t>& fb, int kWidth, int kHeight,
                          float cx, float cy, float radius, int a) {
    if (a <= 0 || radius <= 0.0f) return;
    const float soft = radius + 0.75f;               // 软边过渡带
    int R = int(soft + 1.0f);
    int minx = int(cx) - R, maxx = int(cx) + R;
    int miny = int(cy) - R, maxy = int(cy) + R;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= kWidth)  maxx = kWidth - 1;
    if (maxy >= kHeight) maxy = kHeight - 1;
    for (int py = miny; py <= maxy; ++py) {
        for (int px = minx; px <= maxx; ++px) {
            float d = std::sqrt((float(px) + 0.5f - cx) * (float(px) + 0.5f - cx)
                              + (float(py) + 0.5f - cy) * (float(py) + 0.5f - cy));
            if (d >= soft) continue;
            float u = d / soft;
            float fall = 1.0f - u * u * (3.0f - 2.0f * u); // 中心实、边缘渐隐
            int aa = int(float(a) * fall);
            if (aa <= 0) continue;
            uint8_t* p = &fb[(size_t(py) * kWidth + px) * 4];
            p[0] = uint8_t((255 * aa + p[0] * (255 - aa)) / 255);
            p[1] = uint8_t((255 * aa + p[1] * (255 - aa)) / 255);
            p[2] = uint8_t((255 * aa + p[2] * (255 - aa)) / 255);
            p[3] = 255;
        }
    }
}

// 画一条有厚度、边缘柔和的线段（软件光栅化，对应 ImDrawList::AddLine）。
// 距线段中心越近越实、越靠边越透明（smoothstep 软边），端点圆角由距离场自然给出。
static void draw_soft_line(std::vector<uint8_t>& fb, int kWidth, int kHeight,
                           float x0, float y0, float x1, float y1,
                           float thickness, int a) {
    if (a <= 0) return;
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-6f) {                       // 退化成点：画一个小软圆
        draw_soft_dot(fb, kWidth, kHeight, x0, y0, thickness * 0.5f, a);
        return;
    }
    const float half = thickness * 0.5f + 0.75f;     // +0.75 抗锯齿过渡带
    int R = int(half + 1.0f);
    int minx = int(std::min(x0, x1)) - R, maxx = int(std::max(x0, x1)) + R;
    int miny = int(std::min(y0, y1)) - R, maxy = int(std::max(y0, y1)) + R;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= kWidth)  maxx = kWidth - 1;
    if (maxy >= kHeight) maxy = kHeight - 1;
    for (int py = miny; py <= maxy; ++py) {
        for (int px = minx; px <= maxx; ++px) {
            float qx = float(px) + 0.5f - x0, qy = float(py) + 0.5f - y0;
            float tt = (qx * dx + qy * dy) / len2;   // 投影参数（clamp 到线段）
            tt = tt < 0.0f ? 0.0f : (tt > 1.0f ? 1.0f : tt);
            float nx = x0 + dx * tt, ny = y0 + dy * tt; // 线段上最近点
            float ex = float(px) + 0.5f - nx, ey = float(py) + 0.5f - ny;
            float d  = std::sqrt(ex * ex + ey * ey);
            if (d >= half) continue;
            float u    = d / half;
            float fall = 1.0f - u * u * (3.0f - 2.0f * u); // 软边 smoothstep
            int aa = int(float(a) * fall);
            if (aa <= 0) continue;
            uint8_t* p = &fb[(size_t(py) * kWidth + px) * 4];
            p[0] = uint8_t((255 * aa + p[0] * (255 - aa)) / 255);
            p[1] = uint8_t((255 * aa + p[1] * (255 - aa)) / 255);
            p[2] = uint8_t((255 * aa + p[2] * (255 - aa)) / 255);
            p[3] = 255;
        }
    }
}

// ★ 画一片程序化分形雪花（六瓣辐射 + 枝杈分叉），与 snow_particle.h 的
//   draw_snowflake 走同一份 make_snowflake_strokes 归一化几何 → 实机 == 离线。
//   size = 主枝长（像素），rot = 整体旋转，detail = 分叉层级（0 主枝 / 1 +首段 / 2 完整）。
static void draw_snowflake(std::vector<uint8_t>& fb, int kWidth, int kHeight,
                           float cx, float cy, float size, float rot,
                           const SnowflakeShape& flake, int alpha, int detail) {
    // 极淡外圈光晕：柔化整片雪的硬线条
    draw_soft_dot(fb, kWidth, kHeight, cx, cy, size * 1.2f,
                  int(float(alpha) * 0.14f + 0.5f));

    FlakeStroke strokes[kFlakeArms * 5];
    make_snowflake_strokes(flake, strokes);
    const float cr = std::cos(rot), sr = std::sin(rot);
    for (const FlakeStroke& st : strokes) {
        if (detail == 0 && st.a < 1.0f) continue;
        if (detail == 1 && st.a < 0.7f) continue;
        const float x0 = cx + (st.x0 * cr - st.y0 * sr) * size;
        const float y0 = cy + (st.x0 * sr + st.y0 * cr) * size;
        const float x1 = cx + (st.x1 * cr - st.y1 * sr) * size;
        const float y1 = cy + (st.x1 * sr + st.y1 * cr) * size;
        const float th = size * (st.a >= 1.0f ? 0.17f
                               : st.a >= 0.7f ? 0.12f : 0.08f);
        draw_soft_line(fb, kWidth, kHeight, x0, y0, x1, y1, th,
                       int(float(alpha) * st.a + 0.5f));
    }
    // 中心芯
    draw_soft_dot(fb, kWidth, kHeight, cx, cy, size * flake.core_r,
                  int(float(alpha) * 0.95f + 0.5f));
}

static void render_frame(std::vector<uint8_t>& fb, const std::vector<Particle>& ps,
                         float t) {
    const int kWidth = int(kDesignWidth);
    const int kHeight = int(kDesignHeight);
    fb.assign(size_t(kWidth) * kHeight * 4, 0);
    // 夜空渐变背景（上深下稍亮），模拟 galgame 夜景
    for (int y = 0; y < kHeight; ++y) {
        float v = float(y) / float(kHeight - 1);
        uint8_t r = uint8_t(18 + 14 * v);
        uint8_t g = uint8_t(22 + 18 * v);
        uint8_t b = uint8_t(40 + 26 * v);
        for (int x = 0; x < kWidth; ++x) {
            uint8_t* px = &fb[(size_t(y) * kWidth + x) * 4];
            px[0] = r; px[1] = g; px[2] = b; px[3] = 255;
        }
    }
    // 远 → 近绘制，近景覆盖远景，制造景深
    // 三层景深决定雪花细节层级：远景小→只画主枝（省算力、更朦胧），
    // 中景→主枝+第一段分叉，近景大→完整分形结构（两段分叉）。层级是 layer 的
    // 静态函数，与 t 无关，不影响确定性。
    static const int kLayerDetail[kNumLayers] = { 0, 1, 2 };
    for (int L = 0; L < kNumLayers; ++L) {
        for (const Particle& p : ps) {
            if (p.layer != L) continue;
            ScreenPos s = evaluate(p, t);
            float cx = s.x, cy = s.y;
            int a = int(s.alpha * 255.f + 0.5f);
            if (a <= 0) continue;
            // 主枝长（像素）= size × shape_ax/ay 比例（近大远小 + 形状个性）
            float size = s.size * 0.5f * (s.shape_ax + s.shape_ay);
            if (size >= 2.0f) {
                draw_snowflake(fb, kWidth, kHeight, cx, cy, size, s.rot, p.flake,
                               a, kLayerDetail[L]);
            } else if (size >= 1.2f) {
                draw_snowflake(fb, kWidth, kHeight, cx, cy, size, s.rot, p.flake,
                               a, 0);
            } else if (size >= 0.7f) {
                draw_soft_dot(fb, kWidth, kHeight, cx, cy, size, a); // 很小：柔和圆点
            } else {
                draw_soft_dot(fb, kWidth, kHeight, cx, cy, 0.8f, a); // 极小：保底可见
            }
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// 4) main：渲染 t=0/1/2 三张 PNG，并做可复现性自检
// ---------------------------------------------------------------------------
int main() {
    // 固定种子在 snow_model::kSeed 内部使用；make_particles() 无参即可复现同一片雪。
    std::vector<Particle> ps = make_particles();

    // 可复现性自检：同一 t 计算两遍，逐字节比较
    float test_t = 1.2345f;
    std::vector<ScreenPos> a(kNumParticles), b(kNumParticles);
    for (int i = 0; i < kNumParticles; ++i) a[i] = evaluate(ps[i], test_t);
    for (int i = 0; i < kNumParticles; ++i) b[i] = evaluate(ps[i], test_t);
    bool identical = (0 == std::memcmp(static_cast<const void*>(a.data()),
                                       static_cast<const void*>(b.data()),
                                       sizeof(ScreenPos) * kNumParticles));
    std::printf("reproducibility self-check (t=%.4f, two independent evaluations): %s\n",
                test_t, identical ? "IDENTICAL (pass)" : "MISMATCH (fail)");
    if (!identical) return 1;

    const float times[3] = {0.f, 1.f, 2.f};
    const char* names[3] = {"snow_t0.png", "snow_t1.png", "snow_t2.png"};
    std::vector<uint8_t> fb;
    for (int i = 0; i < 3; ++i) {
        render_frame(fb, ps, times[i]);
        if (!png::write_png(names[i], int(kDesignWidth), int(kDesignHeight), fb)) return 2;
    }

    // 输出一个小样本：同一粒子在三个 t 的位置，直观看到"在动"
    std::printf("\nsample particle #0 (layer %d) positions:\n", ps[0].layer);
    for (int i = 0; i < 3; ++i) {
        ScreenPos s = evaluate(ps[0], times[i]);
        std::printf("  t=%.0fs -> x=%.2f y=%.2f size=%.2f alpha=%.2f\n",
                    times[i], s.x, s.y, s.size, s.alpha);
    }
    std::printf("\nOK: 3 deterministic snow frames written.\n");
    return 0;
}