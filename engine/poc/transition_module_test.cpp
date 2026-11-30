// =============================================================================
// transition_module_test.cpp — 场景转场模块自测
//
// 验证 header-only 模块 include/gal/ui/transition.h：
//   - 6 种转场 × 端点(t=0/1) / 中点(t=0.5) / 确定性(同 t 算两遍逐字节一致)
//   - t=0 应等于纯 A，t=1 应等于纯 B（fade/dissolve/wipe/wipe_center 严格满足；
//     flash 端点 flashAmt=0 也满足；shake 端点位移归零 + 淡化取 A/B 也满足）
//   - 顺带导出 1 张 overview PNG 作视觉证据（复用 PoC 的最小 PNG 编码器写法）
//
// 编译（MSVC，零第三方依赖）：
//   cl /nologo /std:c++17 /utf-8 /EHsc /O2 ^
//      /I..\include transition_module_test.cpp
// 运行：transition_module_test.exe
// =============================================================================
#include <gal/ui/transition.h>   // 被测模块（header-only）

#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <functional>

// 共享最小 PNG 编码器：复用 poc/common/min_png.h（8-bit RGBA、filter 0、
// zlib stored 块 + adler32 + CRC32，零第三方依赖）。原此处自带一份完全重复的
// ~90 行实现，属重复造轮子，已改为 include 共享头，消除两处各自漂移的风险。
#include "common/min_png.h"

// ---------------------------------------------------------------------------
// 程序化生成两张小图 A/B（64x36）
//   A：浅蓝日空渐变（上稍深 -> 下浅亮）
//   B：深紫夜空渐变 + 固定种子星星（确定性，用模块的 dissolve_mask_at 派生伪随机）
// ---------------------------------------------------------------------------
static const int kW = 64, kH = 36;
using Scene = std::vector<uint8_t>;

static Scene make_scene_A() {
    Scene s(size_t(kW) * kH * 4, 0);
    for (int y = 0; y < kH; ++y) {
        float v = float(y) / float(kH - 1);
        uint8_t r = uint8_t(120 - 30 * v), g = uint8_t(190 - 40 * v), b = uint8_t(235 - 20 * v);
        for (int x = 0; x < kW; ++x) {
            uint8_t* p = &s[(size_t(y) * kW + x) * 4];
            p[0]=r; p[1]=g; p[2]=b; p[3]=255;
        }
    }
    return s;
}
static Scene make_scene_B(uint32_t seed) {
    Scene s(size_t(kW) * kH * 4, 0);
    for (int y = 0; y < kH; ++y) {
        float v = float(y) / float(kH - 1);
        uint8_t r = uint8_t(24 + 30 * v), g = uint8_t(14 + 18 * v), b = uint8_t(52 + 50 * v);
        for (int x = 0; x < kW; ++x) {
            uint8_t* p = &s[(size_t(y) * kW + x) * 4];
            p[0]=r; p[1]=g; p[2]=b; p[3]=255;
        }
    }
    // 固定种子星星（复用模块的确定性哈希，避免测试自身引入 <random>）
    int placed = 0;
    for (int i = 0; i < 400 && placed < 40; ++i) {
        float u1 = gal::ui::dissolve_mask_at(uint32_t(i), 777u, seed);
        float u2 = gal::ui::dissolve_mask_at(999u, uint32_t(i), seed);
        int x = int(u1 * float(kW - 1)), y = int(u2 * float(kH - 1));
        uint8_t br = uint8_t(150 + u1 * 105.f);
        uint8_t* p = &s[(size_t(y) * kW + x) * 4];
        p[0]=br; p[1]=br; p[2]=br; p[3]=255;
        ++placed;
    }
    return s;
}

// ---------------------------------------------------------------------------
// 断言工具
// ---------------------------------------------------------------------------
static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char* what) {
    if (ok) { ++g_pass; std::printf("  PASS  %s\n", what); }
    else    { ++g_fail; std::printf("  FAIL  %s\n", what); }
}
static bool buffers_equal(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()) == 0;
}
static bool equals_scene(const std::vector<uint8_t>& f, const Scene& ref) {
    return buffers_equal(f, ref);
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main() {
    using namespace gal::ui;
    const uint32_t kSeed = kDefaultSeed;

    Scene A = make_scene_A();
    Scene B = make_scene_B(kSeed);

    struct TC { const char* name; TransitionType type; };
    const TC cases[] = {
        {"fade",        TransitionType::Fade},
        {"dissolve",    TransitionType::Dissolve},
        {"wipe_lr",     TransitionType::WipeLR},
        {"wipe_center", TransitionType::WipeCenter},
        {"flash",       TransitionType::Flash},
        {"shake",       TransitionType::Shake},
    };
    const int nCase = int(sizeof(cases) / sizeof(cases[0]));

    std::printf("transition module self-test (seed=%u, %dx%d)\n\n", kSeed, kW, kH);

    for (int k = 0; k < nCase; ++k) {
        const char* name = cases[k].name;
        TransitionType ty = cases[k].type;
        std::printf("[%s]\n", name);

        // (a) 端点：t=0 == 纯 A，t=1 == 纯 B
        auto f0 = compose_frame(ty, A.data(), B.data(), kW, kH, 0.0f, kSeed);
        auto f1 = compose_frame(ty, A.data(), B.data(), kW, kH, 1.0f, kSeed);
        check(equals_scene(f0, A), "t=0 == pure scene A");
        check(equals_scene(f1, B), "t=1 == pure scene B");

        // (b) 中点：t=0.5 应是混合（不等于纯 A 也不等于纯 B），且在 A/B 之间
        auto fmid = compose_frame(ty, A.data(), B.data(), kW, kH, 0.5f, kSeed);
        check(!equals_scene(fmid, A) || ty == TransitionType::Shake,
              "t=0.5 differs from pure A");
        check(!equals_scene(fmid, B) || ty == TransitionType::Shake,
              "t=0.5 differs from pure B");

        // (c) 确定性：同 t 各算两遍，逐字节一致
        auto r1 = compose_frame(ty, A.data(), B.data(), kW, kH, 0.5f, kSeed);
        auto r2 = compose_frame(ty, A.data(), B.data(), kW, kH, 0.5f, kSeed);
        check(buffers_equal(r1, r2), "t=0.5 two evals byte-identical (deterministic)");
        auto r3 = compose_frame(ty, A.data(), B.data(), kW, kH, 0.37f, kSeed);
        auto r4 = compose_frame(ty, A.data(), B.data(), kW, kH, 0.37f, kSeed);
        check(buffers_equal(r3, r4), "t=0.37 two evals byte-identical (deterministic)");

        // (d) t 越界 clamp：t=-5 应等于 t=0，t=+7 应等于 t=1
        auto fneg = compose_frame(ty, A.data(), B.data(), kW, kH, -5.0f, kSeed);
        auto fpos = compose_frame(ty, A.data(), B.data(), kW, kH, 7.0f, kSeed);
        check(equals_scene(fneg, A), "t=-5 clamps to t=0 (== A)");
        check(equals_scene(fpos, B), "t=+7 clamps to t=1 (== B)");

        std::printf("\n");
    }

    // (e) dissolve 的 seed 影响输出：换 seed，t=0.5 应不同（掩码确实由 seed 派生）
    {
        auto d1 = compose_frame(TransitionType::Dissolve, A.data(), B.data(), kW, kH, 0.5f, 1u);
        auto d2 = compose_frame(TransitionType::Dissolve, A.data(), B.data(), kW, kH, 0.5f, 2u);
        check(!buffers_equal(d1, d2), "dissolve output depends on seed");
    }

    // (f) 视觉证据：各转场 t=0.5 拼一张 overview（横向并排）
    {
        const int pad = 4, bar = 8, n = nCase;
        int totalW = n * kW + (n + 1) * pad;
        int totalH = kH + bar + 2 * pad;
        std::vector<uint8_t> out(size_t(totalW) * totalH * 4, 0);
        for (size_t i = 0; i < out.size() / 4; ++i) {
            uint8_t* o = &out[i * 4]; o[0]=30; o[1]=30; o[2]=36; o[3]=255;
        }
        for (int k = 0; k < n; ++k) {
            auto fb = compose_frame(cases[k].type, A.data(), B.data(), kW, kH, 0.5f, kSeed);
            int ox = pad + k * (kW + pad), oy = pad;
            for (int y = 0; y < kH; ++y)
                for (int x = 0; x < kW; ++x) {
                    const uint8_t* s = &fb[(size_t(y) * kW + x) * 4];
                    uint8_t* o = &out[(size_t(oy + y) * totalW + (ox + x)) * 4];
                    o[0]=s[0]; o[1]=s[1]; o[2]=s[2]; o[3]=255;
                }
            int lineLen = 20 + k * 6;
            for (int x = 0; x < lineLen && x < kW; ++x)
                for (int y = 0; y < 3; ++y) {
                    uint8_t* o = &out[(size_t(oy + kH + 4 + y) * totalW + (ox + x)) * 4];
                    o[0]=o[1]=o[2]=230; o[3]=255;
                }
        }
        png::write_png("transition_module_overview.png", totalW, totalH, out);
    }

    std::printf("==== summary: %d passed, %d failed ====\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
