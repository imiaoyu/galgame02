// =============================================================================
// 场景转场效果 PoC（确定性 / deterministic）
//
// 目标：验证 galgame 常见场景转场（场景 A -> 场景 B）的算法可行，
//       并把过渡中段（t=0.5）以及 t=0/t=1 对照输出成 PNG 作证。
//
// ★ 核心思想（与雪粒子 PoC 一致）：转场帧是 (t, 场景A, 场景B, 固定种子) 的
//   解析函数，没有任何跨帧累积状态。任意 t 直接算出唯一确定的一帧，
//   因此存档读档 / 回看跳转 / 快进都能精确复现同一过渡画面。
//
//   特别地，溶解（dissolve）的逐像素噪声掩码用【固定种子生成一次、复用】，
//   不每帧随机，否则同一 t 无法复现。
//
// 场景 A / B 程序化生成（A=浅蓝日空渐变，B=深紫夜空渐变+星星），不用真实图片。
// 帧缓冲 RGBA8 -> 自带最小 PNG 编码器（零第三方依赖，复用 snow.cpp 的写法）。
//
// 编译：见 README.md（MSVC: cl /std:c++17 /utf-8 /O2 transition.cpp）
// =============================================================================

#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <random>
#include <algorithm>
#include <functional>

// ---------------------------------------------------------------------------
// 1) PNG 写出：共享的最小编码器（poc/common/min_png.h，header-only、零第三方依赖）
// ---------------------------------------------------------------------------
#include "../common/min_png.h"

// ---------------------------------------------------------------------------
// 2) 场景：程序化生成场景 A（日景）和 B（夜景）
// ---------------------------------------------------------------------------
static const int kWidth  = 480;
static const int kHeight = 270;

using Scene = std::vector<uint8_t>; // RGBA8, kWidth*kHeight*4

// 场景 A：浅蓝日空渐变（上稍深蓝 -> 下浅亮蓝），加一点太阳光晕
static Scene make_scene_day() {
    Scene s(size_t(kWidth) * kHeight * 4, 0);
    for (int y = 0; y < kHeight; ++y) {
        float v = float(y) / float(kHeight - 1);
        uint8_t r = uint8_t(120 - 30 * v); // 120 -> 90
        uint8_t g = uint8_t(190 - 40 * v); // 190 -> 150
        uint8_t b = uint8_t(235 - 20 * v); // 235 -> 215
        for (int x = 0; x < kWidth; ++x) {
            uint8_t* px = &s[(size_t(y) * kWidth + x) * 4];
            px[0] = r; px[1] = g; px[2] = b; px[3] = 255;
        }
    }
    // 太阳光晕（左上角），径向衰减到浅黄白
    int sx = 90, sy = 60;
    float maxd = std::sqrt(float(kWidth*kWidth + kHeight*kHeight));
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            float d = std::sqrt(float((x-sx)*(x-sx) + (y-sy)*(y-sy))) / maxd;
            float glow = std::max(0.f, 1.f - d * 3.2f);
            glow = glow * glow;
            uint8_t* px = &s[(size_t(y) * kWidth + x) * 4];
            px[0] = uint8_t(std::min(255.f, px[0] + 120 * glow));
            px[1] = uint8_t(std::min(255.f, px[1] + 110 * glow));
            px[2] = uint8_t(std::min(255.f, px[2] + 60 * glow));
        }
    }
    return s;
}

// 场景 B：深紫夜空渐变（上深紫 -> 下稍亮紫），加固定种子星星
static Scene make_scene_night(uint32_t seed) {
    Scene s(size_t(kWidth) * kHeight * 4, 0);
    for (int y = 0; y < kHeight; ++y) {
        float v = float(y) / float(kHeight - 1);
        uint8_t r = uint8_t(24 + 30 * v);  // 24 -> 54
        uint8_t g = uint8_t(14 + 18 * v);  // 14 -> 32
        uint8_t b = uint8_t(52 + 50 * v);  // 52 -> 102
        for (int x = 0; x < kWidth; ++x) {
            uint8_t* px = &s[(size_t(y) * kWidth + x) * 4];
            px[0] = r; px[1] = g; px[2] = b; px[3] = 255;
        }
    }
    // 固定种子星星（确定性）
    std::mt19937 rng(seed);
    auto u = [&](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    for (int i = 0; i < 160; ++i) {
        int x = int(u(0.f, float(kWidth - 1)));
        int y = int(u(0.f, float(kHeight - 1)));
        uint8_t br = uint8_t(u(150.f, 255.f));
        uint8_t* px = &s[(size_t(y) * kWidth + x) * 4];
        px[0] = br; px[1] = br; px[2] = br; px[3] = 255;
    }
    return s;
}

// ---------------------------------------------------------------------------
// 3) 转场核心：每种转场是 (A, B, t, 固定参数) 的解析函数，无跨帧状态
//    blend(a,b,alpha): out = a*alpha + b*(1-alpha)
// ---------------------------------------------------------------------------
static void blend_pixel(uint8_t* out, const uint8_t* a, const uint8_t* b, float alpha) {
    for (int c = 0; c < 3; ++c)
        out[c] = uint8_t(a[c] * alpha + b[c] * (1.f - alpha));
    out[3] = 255;
}

// (1) 淡入淡出 fade：A 渐隐到黑 -> B 从黑渐显（经典黑场过渡）
//     t<0.5: 显示 A，整体亮度 = 1 - 2t（A -> 黑）
//     t>=0.5: 显示 B，整体亮度 = 2t - 1（黑 -> B）
static void transition_fade(const Scene& A, const Scene& B, float t,
                            std::vector<uint8_t>& out) {
    out.assign(size_t(kWidth) * kHeight * 4, 0);
    const Scene& base = (t < 0.5f) ? A : B;
    float lum = (t < 0.5f) ? (1.f - 2.f * t) : (2.f * t - 1.f);
    for (int i = 0; i < kWidth * kHeight; ++i) {
        uint8_t* o = &out[size_t(i) * 4];
        const uint8_t* s = &base[size_t(i) * 4];
        for (int c = 0; c < 3; ++c) o[c] = uint8_t(s[c] * lum);
        o[3] = 255;
    }
}

// (2) 溶解 dissolve：按固定噪声掩码逐像素混合（颗粒感过渡）
//     mask[i] in [0,1] 固定；t 越大越多像素切到 B。t=0.5 时约一半像素是 A 一半是 B。
static void transition_dissolve(const Scene& A, const Scene& B, float t,
                                const std::vector<float>& mask,
                                std::vector<uint8_t>& out) {
    out.assign(size_t(kWidth) * kHeight * 4, 0);
    for (int i = 0; i < kWidth * kHeight; ++i) {
        // 阈值随 t 上升：mask < t 的像素显示 B，否则显示 A
        float alpha = (mask[i] < t) ? 0.f : 1.f; // alpha 是 A 的权重
        blend_pixel(&out[size_t(i) * 4], &A[size_t(i) * 4], &B[size_t(i) * 4], alpha);
    }
}

// (3) 擦除 wipe：B 从左到右推开 A。wipes 边界 = t * kWidth。
//     t=0.5 时左半是 B 右半是 A（边界带一点柔和过渡）。
static void transition_wipe_lr(const Scene& A, const Scene& B, float t,
                               std::vector<uint8_t>& out) {
    out.assign(size_t(kWidth) * kHeight * 4, 0);
    float edge = t * float(kWidth);
    const int soft = 8; // 边界柔和宽度（像素）
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            // x < edge 处显示 B（A 权重 0），x > edge 显示 A（A 权重 1）
            float alpha = std::min(1.f, std::max(0.f, (float(x) - edge) / soft + 0.5f));
            blend_pixel(&out[(size_t(y) * kWidth + x) * 4],
                        &A[(size_t(y) * kWidth + x) * 4],
                        &B[(size_t(y) * kWidth + x) * 4], alpha);
        }
    }
}

// (3b) 擦除中心向外（中心向两边）：中间是 B，两侧是 A
static void transition_wipe_center(const Scene& A, const Scene& B, float t,
                                   std::vector<uint8_t>& out) {
    out.assign(size_t(kWidth) * kHeight * 4, 0);
    float half = (t * 0.5f) * float(kWidth); // 从中心向两边扩展的半宽
    float cx = float(kWidth) * 0.5f;
    const int soft = 8;
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            float dist = std::fabs(float(x) - cx);
            // dist < half 处显示 B（A 权重 0）
            float alpha = std::min(1.f, std::max(0.f, (dist - half) / soft + 0.5f));
            blend_pixel(&out[(size_t(y) * kWidth + x) * 4],
                        &A[(size_t(y) * kWidth + x) * 4],
                        &B[(size_t(y) * kWidth + x) * 4], alpha);
        }
    }
}

// (4) 闪白 flash：t<0.4 先 A，0.4~0.6 闪白（叠白），t>0.6 显示 B。
//     t=0.5 正好是白闪峰值，画面几乎全白。
static void transition_flash(const Scene& A, const Scene& B, float t,
                             std::vector<uint8_t>& out) {
    out.assign(size_t(kWidth) * kHeight * 4, 0);
    const Scene& base = (t < 0.5f) ? A : B;
    // 白闪强度：在 t=0.5 达到 1，向两侧衰减（三角形包络）
    float flashAmt = std::max(0.f, 1.f - std::fabs(t - 0.5f) / 0.3f);
    flashAmt = flashAmt * flashAmt; // 锐化峰值
    for (int i = 0; i < kWidth * kHeight; ++i) {
        uint8_t* o = &out[size_t(i) * 4];
        const uint8_t* s = &base[size_t(i) * 4];
        for (int c = 0; c < 3; ++c)
            o[c] = uint8_t(s[c] * (1.f - flashAmt) + 255.f * flashAmt);
        o[3] = 255;
    }
}

// (5) 震动 shake：B 显示时整体位置抖动（单帧示意）。
//     抖动偏移是 t 的解析正弦函数（固定频率/幅度），t=0.5 时画面有明显位移。
static void transition_shake(const Scene& A, const Scene& B, float t,
                             std::vector<uint8_t>& out) {
    out.assign(size_t(kWidth) * kHeight * 4, 0);
    // 抖动幅度随过渡推进先增后减（开始和结束稳定）
    float env = std::sin(t * 3.14159f); // 0..1..0
    float amp = 22.f * env;             // 最大 ~22px
    int dx = int(std::round(amp * std::sin(t * 60.f))); // 高频水平抖
    int dy = int(std::round(amp * 0.6f * std::sin(t * 47.f + 1.3f))); // 垂直抖
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            int sx = x - dx, sy = y - dy; // 从 B 采样偏移位置
            uint8_t* o = &out[(size_t(y) * kWidth + x) * 4];
            if (sx < 0 || sx >= kWidth || sy < 0 || sy >= kHeight) {
                // 越界补黑（也可补 A），此处补黑边示意位移
                o[0] = o[1] = o[2] = 0; o[3] = 255;
            } else {
                const uint8_t* s = &B[(size_t(sy) * kWidth + sx) * 4];
                o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 4) 拼图：把若干张 (title, fb) 横向并排，中间留白分隔，输出 overview
// ---------------------------------------------------------------------------
struct Tile { std::string title; std::vector<uint8_t> fb; };

static void make_overview(const std::vector<Tile>& tiles, const std::string& path) {
    const int pad = 6;               // tile 间距
    const int bar = 22;              // 顶部标题条高度
    int n = int(tiles.size());
    int totalW = n * kWidth + (n + 1) * pad;
    int totalH = kHeight + bar + 2 * pad;
    std::vector<uint8_t> out(size_t(totalW) * totalH * 4, 0);
    // 背景填充深灰
    for (int i = 0; i < totalW * totalH; ++i) {
        uint8_t* o = &out[size_t(i) * 4];
        o[0] = 30; o[1] = 30; o[2] = 36; o[3] = 255;
    }
    for (int k = 0; k < n; ++k) {
        int ox = pad + k * (kWidth + pad);
        int oy = pad;
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const uint8_t* s = &tiles[k].fb[(size_t(y) * kWidth + x) * 4];
                uint8_t* o = &out[(size_t(oy + y) * totalW + (ox + x)) * 4];
                o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255;
            }
        }
        // 标题条：根据 tile 序号画不同数量的白块作简易标识（避免复杂字体）
        // 这里在标题条画一段白色横线，长度按序号递增，便于区分 tile。
        int lineLen = 30 + k * 20;
        for (int x = 0; x < lineLen && x < kWidth; ++x) {
            for (int y = 0; y < 4; ++y) {
                uint8_t* o = &out[(size_t(oy + kHeight + 8 + y) * totalW + (ox + x)) * 4];
                o[0] = o[1] = o[2] = 230; o[3] = 255;
            }
        }
    }
    png::write_png(path, totalW, totalH, out);
}

// ---------------------------------------------------------------------------
// 5) main
// ---------------------------------------------------------------------------
int main() {
    const uint32_t kSeed = 20261130u; // 固定种子（溶解掩码 / 夜景星星）

    // 生成场景
    Scene A = make_scene_day();
    Scene B = make_scene_night(kSeed);

    // 溶解掩码：固定种子生成一次、复用（确定性关键）
    std::vector<float> mask(size_t(kWidth) * kHeight);
    {
        std::mt19937 rng(kSeed);
        std::uniform_real_distribution<float> dist(0.f, 1.f);
        for (float& m : mask) m = dist(rng);
    }

    // 可复现性自检：t=0.5 各转场算两遍，逐字节比较
    {
        std::vector<uint8_t> r1, r2;
        bool all_ok = true;
        auto check = [&](const char* name, std::function<void(std::vector<uint8_t>&)> f) {
            f(r1); f(r2);
            bool same = (r1 == r2);
            std::printf("repro [%s] t=0.5 two evals: %s\n", name, same ? "IDENTICAL (pass)" : "MISMATCH (fail)");
            all_ok = all_ok && same;
        };
        check("fade",    [&](std::vector<uint8_t>& o){ transition_fade(A,B,0.5f,o); });
        check("dissolve",[&](std::vector<uint8_t>& o){ transition_dissolve(A,B,0.5f,mask,o); });
        check("wipe_lr", [&](std::vector<uint8_t>& o){ transition_wipe_lr(A,B,0.5f,o); });
        check("flash",   [&](std::vector<uint8_t>& o){ transition_flash(A,B,0.5f,o); });
        check("shake",   [&](std::vector<uint8_t>& o){ transition_shake(A,B,0.5f,o); });
        if (!all_ok) return 1;
    }

    // 单张：各转场 t=0.5（过渡中段，最能看出转场类型）
    std::vector<uint8_t> fb;
    transition_fade(A,B,0.5f,fb);    png::write_png("fade_t05.png", kWidth, kHeight, fb);
    transition_dissolve(A,B,0.5f,mask,fb); png::write_png("dissolve_t05.png", kWidth, kHeight, fb);
    transition_wipe_lr(A,B,0.5f,fb); png::write_png("wipe_t05.png", kWidth, kHeight, fb);
    transition_flash(A,B,0.5f,fb);   png::write_png("flash_t05.png", kWidth, kHeight, fb);
    transition_shake(A,B,0.5f,fb);   png::write_png("shake_t05.png", kWidth, kHeight, fb);

    // 对照：t=0（纯 A）、t=1（纯 B）
    transition_fade(A,B,0.0f,fb);    png::write_png("ref_t0_sceneA.png", kWidth, kHeight, fb);
    transition_fade(A,B,1.0f,fb);    png::write_png("ref_t1_sceneB.png", kWidth, kHeight, fb);

    // 擦除中心向外（额外）
    transition_wipe_center(A,B,0.5f,fb); png::write_png("wipe_center_t05.png", kWidth, kHeight, fb);

    // overview 拼图：把各转场 t=0.5 并排
    std::vector<Tile> tiles;
    std::vector<uint8_t> tfb;
    transition_fade(A,B,0.5f,tfb);      tiles.push_back({"fade", tfb});
    transition_dissolve(A,B,0.5f,mask,tfb); tiles.push_back({"dissolve", tfb});
    transition_wipe_lr(A,B,0.5f,tfb);   tiles.push_back({"wipe", tfb});
    transition_flash(A,B,0.5f,tfb);     tiles.push_back({"flash", tfb});
    transition_shake(A,B,0.5f,tfb);     tiles.push_back({"shake", tfb});
    make_overview(tiles, "transitions_overview.png");

    std::printf("\nOK: transition PoC done. Deterministic (seed=%u).\n", kSeed);
    return 0;
}
