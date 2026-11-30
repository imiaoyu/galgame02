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
    for (int L = 0; L < kNumLayers; ++L) {
        for (const Particle& p : ps) {
            if (p.layer != L) continue;
            ScreenPos s = evaluate(p, t);
            int cx = int(s.x + 0.5f), cy = int(s.y + 0.5f);
            // 柔和羽化旋转椭圆：半径取两半轴较大者做包围，逐像素按归一化椭圆距离
            // 计算软边 alpha（越靠边越透明），形状/旋转来自 evaluate 的确定性输出。
            float rad = std::max(1.0f, s.size);
            float ax = s.shape_ax, ay = s.shape_ay;         // 椭圆两半轴（相对 size）
            float cs = std::cos(s.rot), sn = std::sin(s.rot);
            int R = int(rad * std::max(ax, ay) + 0.5f);
            int a = int(s.alpha * 255.f + 0.5f);
            for (int dy = -R; dy <= R; ++dy) {
                for (int dx = -R; dx <= R; ++dx) {
                    int X = cx + dx, Y = cy + dy;
                    if (X < 0 || X >= kWidth || Y < 0 || Y >= kHeight) continue;
                    // 逆旋转到椭圆局部坐标，再按半轴归一化
                    float lx =  float(dx) * cs + float(dy) * sn;
                    float ly = -float(dx) * sn + float(dy) * cs;
                    float ex = lx / (rad * ax), ey = ly / (rad * ay);
                    float d2 = ex * ex + ey * ey;             // 1.0 = 椭圆边缘
                    if (d2 > 1.0f) continue;
                    float d = std::sqrt(d2);
                    // 边缘柔和：核心实、外缘渐隐（软边羽化，非硬边圆）
                    float fall = 1.0f - 0.85f * d * d * (3.0f - 2.0f * d);
                    int aa = int(a * fall);
                    if (aa <= 0) continue;
                    uint8_t* px = &fb[(size_t(Y) * kWidth + X) * 4];
                    // 白雪 + source-over alpha 混合
                    px[0] = uint8_t((255 * aa + px[0] * (255 - aa)) / 255);
                    px[1] = uint8_t((255 * aa + px[1] * (255 - aa)) / 255);
                    px[2] = uint8_t((255 * aa + px[2] * (255 - aa)) / 255);
                    px[3] = 255;
                }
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