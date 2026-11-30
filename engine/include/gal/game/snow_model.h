#pragma once

// ---------------------------------------------------------------------------
// 确定性雪粒子「核心模型」（零依赖）——落地版与 PoC 的唯一公式来源。
//
// 粒子位置**不是**逐帧累积的状态，而是时间 t 的解析函数：
//     y = (y0 + speed * t) % height                     —— 循环下落
//     x = x0 + wind*t + drift*sin(φ) + drift2*sin(φ2)
//                + gust*(sin(φ3) + 0.5*sin(φ4))         —— 多频率风/湍流漂移 + 环绕
//     size / alpha = 静态值 × 形状/生命周期调制          —— 边缘羽化 + 出生淡入
// 因此同 t 结果可复现（存档读档 / 回看跳转都能精确还原同一片雪）。
//
// ★ 去假升级（本轮）：每片雪不再是「均匀白圆点 + 单一正弦漂移」：
//   1) 多频率叠加漂移（主正弦 + 二次慢摆 + 阵风/湍流），路径更自然不规则；
//   2) 整体风向（wind）让所有雪有一致的水平偏移趋势，更像真实雪景；
//   3) 形状/大小不规则（size_mod / shape_ax/ay / wob 由 seed 派生），渲染层
//      据此画**旋转椭圆 + 边缘羽化**，不再是完美硬边圆；
//   4) 生命周期淡入（出生/循环回顶时略淡）+ alpha 微呼吸，避免底部突兀弹回。
//   以上全部是 f(t, seed) 的纯函数——固定 seed 派生静态参数，位置/大小/alpha
//   是 t 的解析式，无跨帧累积状态。
//
// 设计空间沿用 PoC 的 640x360（16:9），与播放器舞台（kStageAspect = 16/9）
// 同比例；映射到实际像素时按舞台矩形等比缩放即可（见各渲染层）。
//
// ★ 分形雪花升级（本轮）：每片雪不再是「羽化白圆盘」，而是**程序化六瓣分形雪花**：
//   中心芯 + 6 条主辐射枝 + 每枝两段侧分叉 + 可选极淡光晕。关键是**每片雪形状不同**：
//   枝长比例 / 分叉起点 / 分叉长度 / 分叉张开角 / 芯半径由粒子索引确定性哈希派生
//   （f(t, seed)），形状随 evaluate 输出的 rot 缓慢自转（仍是 t 的解析式）。渲染层
//   （ImDrawList / 软件光栅化）按**同一份归一化线段描边规格**各自实现，保证
//   「实机雪 == 离线 PNG 雪」。
//
// ★ 零依赖约束：本头文件**不得** include imgui / SDL / 任何第三方库。
//   原因：poc/particle_snow 是独立 CMake 工程、不链引擎，也要 include 这一份，
//   以保证「实机雪 == 离线 PNG 雪」。渲染层（ImDrawList / 软件光栅化）各自实现。
//
// 兼容性：Particle 前段字段（x0/y0/speed/drift/freq/phase/size/alpha/layer）与
//   原版区间**逐行一致**，make_particles 的 rng 抽取顺序在前段不变；新字段
//   （drift2/freq2/phase2/gust/size_mod/shape_*/wob）全部由粒子索引确定性哈希
//   派生（不额外抽 rng），故前段参数与原版完全相同——只是每片雪多了一套
//   「形状/湍流」个性。
// ---------------------------------------------------------------------------

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace gal::game {
namespace snow_model {

inline constexpr int      kNumLayers    = 3;
// 密度下调（修复「太密、遮盖背景」）：原 140/层 ×3 = 420 片/帧，密到盖住背景。
// 降到 60/层 ×3 = 180 片，稀疏轻盈、背景清晰可见。仍是确定性 f(t,seed)，只是密度变。
inline constexpr int      kPerLayer     = 60;
inline constexpr int      kNumParticles = kNumLayers * kPerLayer;
inline constexpr float    kDesignWidth  = 640.0f;   // PoC 设计空间（16:9）
inline constexpr float    kDesignHeight = 360.0f;
inline constexpr std::uint32_t kSeed    = 20261130u; // 与 PoC 同种子

// 整体风向 / 风力：所有雪共有的水平漂移趋势（像素/秒），纯常数 → 确定性。
// 正值 = 向右吹。配合下面的阵风（gust）叠加出「整体偏移 + 不规则摆动」。
inline constexpr float kWindSpeed = 10.0f;

// ---------------------------------------------------------------------------
// ★ SnowBlossom 借鉴 2/3：border 屏幕边框缓冲（像素，设计空间）。
//   Ren'Py SnowBlossom 里粒子飞出屏幕后**继续飞一段 border 才回收**，避免「落底瞬间
//   弹回顶部」的突兀感。这里把竖直循环的周期从 height 扩到 (height + 2*border)：
//   粒子在 y ∈ [-border, height+border] 区间循环，只有真正越过 +border 才回顶。
//   配合下方生命周期淡入淡出（fade 带），出入屏都在屏幕外完成 → 看不见弹跳。
// ---------------------------------------------------------------------------
inline constexpr float kBorder = 40.0f;

// ★ SnowBlossom 借鉴 3/3：start 错开生成（秒）。
//   Ren'Py SnowBlossom 用 starts 数组把粒子**错开延迟**激活，避免开局所有雪同时出现
//   的「波浪」效应。这里给每个粒子一个 [0, kStartSpread) 的确定性 start_delay，
//   evaluate 在 t < start_delay 时让该粒子 alpha=0（还没出现）。仍是 f(t, seed)。
// ---------------------------------------------------------------------------
inline constexpr float kStartSpread = 2.0f;

// ---------------------------------------------------------------------------
// ★ 程序化分形雪花：归一化几何规格（本模型给出，两个渲染层共用同一份）。
//
// 「形状」= 六瓣辐射结构：中心芯 + 6 条主辐射枝 + 每枝 2 段侧分叉。为了让实机
// （ImDrawList）与离线（软件光栅化）画出一模一样的雪花，这里把几何定义成**归一化
// 线段描边规格**：所有长度以「主枝长 = 1.0」为单位、角度为弧度，线段端点在雪花局部
// 坐标系（+x 为瓣方向，旋转 rot 把它转到屏幕方向）。渲染层只需：
//     端点 = 中心 + rot(局部端点) × size × 比例
// 再按描边逐段画线、画中心芯即可。无状态、纯函数。
//
// 每片雪的个性（枝长/分叉/角度/芯半径）由粒子索引确定性哈希派生 → 形状各不相同，
// 但仍是 f(t, seed)：seed 定下来后几何固定，形状随 t 只通过 rot 自转（解析式），可复现。
// （类型定义在此处供 Particle 引用；派生/展开函数在下方 hash_range 之后。）
// ---------------------------------------------------------------------------
inline constexpr int   kFlakeArms = 6;                            // 六瓣辐射
inline constexpr float kFlakeDeg  = 6.2831853f / float(kFlakeArms); // 瓣间 60°

// 每片雪的归一化雪花几何（seed 派生，长度相对主枝长 1.0）
struct SnowflakeShape {
    float arm_len     = 1.0f;    // 主枝长（已归一化为 1，预留调制位）
    float branch_at   = 0.58f;   // 第一段分叉起点（沿主枝的位置比例）
    float branch_len  = 0.30f;   // 第一段分叉长度（相对主枝长）
    float branch_ang  = 1.0472f; // 分叉相对主枝的张开角（≈60°）
    float branch2_at  = 0.80f;   // 第二段分叉起点（更靠末端）
    float branch2_len = 0.18f;   // 第二段分叉长度
    float core_r      = 0.16f;   // 中心芯半径（相对主枝长）
};

// 雪花描边线段规格（局部坐标，主枝长=1）：{ x0, y0, x1, y1, alpha 比例 }。
// 主枝 a=1.0（最实）；第一段分叉 a=0.78（略淡）；第二段分叉 a=0.60（更细更淡）。
struct FlakeStroke { float x0, y0, x1, y1, a; };

// 单个粒子的静态参数：固定种子派生 → 参数固定 → 任意 t 可复现。
struct Particle {
    // —— 前段：与原版逐行一致（区间 / rng 抽取顺序都不变）——
    float x0 = 0.0f, y0 = 0.0f;   // 初始位置（设计空间像素）
    float speed = 0.0f;           // 下落速度（像素/秒）
    float drift = 0.0f;           // 主水平摆动幅度（像素）
    float freq  = 0.0f;           // 主水平摆动角频率（rad/s）
    float phase = 0.0f;           // 主水平摆动初相（rad）
    float size  = 0.0f;           // 基准半径（设计空间像素）
    float alpha = 0.0f;           // 基准不透明度 0..1
    int   layer = 0;              // 0=远 1=中 2=近
    // —— 新增：多频率漂移 / 湍流 / 形状个性（由粒子索引哈希派生，确定性）——
    float drift2 = 0.0f;          // 二次慢摆幅度（像素）
    float freq2  = 0.0f;          // 二次慢摆角频率（rad/s，比 freq 慢/不齐）
    float phase2 = 0.0f;          // 二次慢摆初相（rad）
    float gust   = 0.0f;          // 阵风/湍流幅度（像素）
    float size_mod = 1.0f;        // 大小调制（0.75~1.3，放大小的离散差异）
    float shape_ax = 1.0f;        // 椭圆半长轴比（相对 size）
    float shape_ay = 1.0f;        // 椭圆半短轴比（相对 size）
    float wob    = 0.0f;          // 形状不规则度（半径脉动幅度，0~0.22）
    SnowflakeShape flake;         // ★ 分形雪花几何（seed 派生，每片形状不同）
    // —— SnowBlossom 借鉴：错开生成延迟（秒，[0, kStartSpread)，由哈希派生，确定性）——
    //   t < start_delay 时该粒子尚未出现（evaluate 里 alpha=0），避免开局同时涌出。
    float start_delay = 0.0f;
};

// 单个粒子在时间 t 的屏幕位置 + 渲染所需的大小/形状/透明度（设计空间坐标）。
// shape_ax/shape_ay 是椭圆两半轴（相对 size 的比例已乘进 size），rot 是旋转角。
struct ScreenPos {
    float x = 0.0f, y = 0.0f, size = 0.0f, alpha = 0.0f;
    float shape_ax = 1.0f, shape_ay = 1.0f, rot = 0.0f;
};

// 每粒子确定性哈希（不用 rng，避免打乱前段抽取顺序）：把索引散成 32bit。
inline std::uint32_t hash_index(int i) {
    std::uint32_t x = std::uint32_t(i) * 2654435761u; // Knuth 乘法散列
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    return x;
}
// 把哈希映射到 [0,1)
inline float hash01(std::uint32_t h) {
    return float(h & 0x00FFFFFFu) / float(0x01000000u);
}
// 把哈希映射到 [lo,hi)
inline float hash_range(std::uint32_t h, float lo, float hi) {
    return lo + (hi - lo) * hash01(h);
}

// ---------------------------------------------------------------------------
// ★ SnowBlossom 借鉴 1/3：gaussian（正态）分布。
//   Ren'Py SnowBlossom 用 random.gauss 让粒子起始 x「中间密、边缘疏」，比均匀分布
//   更自然（真实雪不会在屏幕左右边缘和正中一样密）。这里用**确定性 Box-Muller**：
//   从粒子索引哈希拆两个 [0,1) 均匀数 → 一对正态 N(0,1) → 线性变换到 [a,b]。
//   不用 std::normal_distribution / 不抽 rng：一是跨平台实现各异（离线 PoC 与实机
//   可能不同 libstdc++/MSVC，normal_distribution 序列不保证一致），二是避免打乱
//   make_particles 前段的 rng 抽取顺序（保证前段参数与旧版逐行相同）。
//   返回值 clamp 到 [a,b]，避免高斯尾巴落到屏幕外。
// ---------------------------------------------------------------------------
inline float gaussian_hash(std::uint32_t h, float a, float b) {
    // 两路独立均匀数（[0,1)，排除 0 以防 log(0)）
    float u1 = hash01(h);
    float u2 = hash01(h ^ 0x9E3779B9u);           // 黄金比例异或打散，与 u1 独立
    if (u1 < 1e-6f) u1 = 1e-6f;
    // Box-Muller：取一对里的第一个正态样本
    const float g = std::sqrt(-2.0f * std::log(u1)) * std::cos(6.2831853f * u2);
    const float mu    = 0.5f * (a + b);
    const float sigma = (b - a) / 6.0f;           // ±3σ 覆盖 [a,b]，中间密边缘疏
    float v = mu + sigma * g;
    if (v < a) v = a;
    if (v > b) v = b;
    return v;
}

// 由粒子索引确定性哈希派生一片雪的雪花几何（不抽 rng、不干扰前段流）。
inline SnowflakeShape make_snowflake_shape(std::uint32_t h) {
    SnowflakeShape s;
    s.branch_at   = hash_range(h >> 5,  0.50f, 0.66f);   // 分叉起点
    s.branch_len  = hash_range(h >> 15, 0.24f, 0.38f);   // 分叉长度
    s.branch_ang  = hash_range(h >> 21, 0.92f, 1.22f);   // 张开角 ~53°~70°
    s.branch2_at  = hash_range(h >> 2,  0.74f, 0.88f);   // 末段分叉起点
    s.branch2_len = s.branch_len * hash_range(h >> 23, 0.45f, 0.75f);
    s.core_r      = hash_range(h >> 12, 0.12f, 0.20f);   // 芯半径
    return s;
}

// 按一片雪的几何生成它的 30 段描边（6 瓣 × [主枝 + 2 段分叉 × 2 侧]）。
// 端点为雪花局部坐标（+x 为瓣方向），长度已归一化到主枝长=1，确定性、无状态。
inline void make_snowflake_strokes(const SnowflakeShape& s, FlakeStroke* out) {
    int n = 0;
    for (int k = 0; k < kFlakeArms; ++k) {
        const float a  = float(k) * kFlakeDeg;
        const float dx = std::cos(a), dy = std::sin(a);   // 主枝方向
        // 主枝：从中心指向瓣端
        out[n++] = { 0.0f, 0.0f, dx * s.arm_len, dy * s.arm_len, 1.00f };
        // 第一段分叉起点（沿主枝 branch_at 处）
        const float bx = dx * s.branch_at, by = dy * s.branch_at;
        // 第二段分叉起点（沿主枝 branch2_at 处，更靠末端）
        const float bx2 = dx * s.branch2_at, by2 = dy * s.branch2_at;
        // 两侧分叉：把瓣方向旋转 ±branch_ang 后按各自长度伸出（斜出 ~60°）
        for (int side = 0; side < 2; ++side) {
            const float sgn = side == 0 ? 1.0f : -1.0f;
            const float c   = std::cos(a + sgn * s.branch_ang);
            const float sn  = std::sin(a + sgn * s.branch_ang);
            out[n++] = { bx, by,
                         bx + c * s.branch_len,  by + sn * s.branch_len,  0.78f };
            out[n++] = { bx2, by2,
                         bx2 + c * s.branch2_len, by2 + sn * s.branch2_len, 0.60f };
        }
    }
}

// 用固定种子派生静态参数（前段数值区间与原 PoC make_particles 逐行一致；
// 新增的湍流/形状个性由 hash_index(i) 派生，确定性、且不干扰前段 rng 流）。
inline std::vector<Particle> make_particles() {
    std::mt19937 rng(kSeed);
    auto u = [&](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    std::vector<Particle> out(kNumParticles);
    int i = 0;
    for (int L = 0; L < kNumLayers; ++L) {
        for (int k = 0; k < kPerLayer; ++k, ++i) {
            Particle& p = out[i];
            p.layer = L;
            // ★ SnowBlossom 借鉴 1/3：起始 x 用 gaussian（中间密、边缘疏），取代均匀。
            //   用 gaussian_hash（由索引哈希派生，确定性、不抽 rng、不干扰下方 rng 流），
            //   故除了 x0 的分布形状，其余前段参数与旧版逐行相同。
            p.x0 = gaussian_hash(hash_index(i) ^ 0x51ED270Bu, 0.0f, kDesignWidth);
            p.y0 = u(0.0f, kDesignHeight);
            // 近大远小 / 近快远慢：按层给不同区间
            switch (L) {
                case 0: // 远景：小、慢、淡
                    p.speed = u(18.0f,  35.0f);
                    p.size  = u(1.4f,   2.4f);
                    p.alpha = u(0.35f,  0.55f);
                    p.drift = u(4.0f,   10.0f);
                    p.freq  = u(0.6f,   1.2f);
                    break;
                case 1: // 中景
                    p.speed = u(40.0f,  70.0f);
                    p.size  = u(2.4f,   3.4f);
                    p.alpha = u(0.50f,  0.70f);
                    p.drift = u(8.0f,   18.0f);
                    p.freq  = u(0.9f,   1.8f);
                    break;
                default: // 近景：大、快、实
                    p.speed = u(80.0f, 130.0f);
                    p.size  = u(3.4f,   5.0f);
                    p.alpha = u(0.65f,  0.85f);
                    p.drift = u(14.0f,  30.0f);
                    p.freq  = u(1.2f,   2.4f);
                    break;
            }
            p.phase = u(0.0f, 6.2831853f);

            // —— 新增个性：全部由粒子索引确定性哈希派生（不抽 rng）——
            const std::uint32_t h = hash_index(i);
            p.drift2    = p.drift * hash_range(h, 0.30f, 0.60f);       // 慢摆幅度
            p.freq2     = p.freq  * hash_range(h >> 7,  0.37f, 0.61f); // 慢摆频率(不同步)
            p.phase2    = hash_range(h >> 11, 0.0f, 6.2831853f);
            p.gust      = p.drift * hash_range(h >> 17, 0.35f, 0.85f); // 阵风/湍流
            p.size_mod  = hash_range(h >> 3, 0.75f, 1.30f);            // 大小离散差异
            p.shape_ax  = hash_range(h >> 9, 1.00f, 1.28f);            // 椭圆拉长
            p.shape_ay  = hash_range(h >> 13, 0.74f, 1.00f);           // 椭圆压扁
            p.wob       = hash_range(h >> 19, 0.06f, 0.22f);           // 不规则脉动
            p.flake     = make_snowflake_shape(h);                     // ★ 分形雪花几何
            // ★ SnowBlossom 借鉴 3/3：错开生成延迟 [0, kStartSpread)，由索引哈希派生。
            //   确定性：同索引恒得同延迟 → 同 t 可复现（仍是 f(t, seed)）。
            p.start_delay = kStartSpread * hash01(h >> 27);
        }
    }
    return out;
}

// 进程内共享的静态参数表（惰性构造一次；纯只读）。
inline const std::vector<Particle>& particles() {
    static const std::vector<Particle> ps = make_particles();
    return ps;
}

// ★ SnowBlossom 借鉴 3/3：start 错开生成的可见性判定（纯函数，供渲染/校验复用）。
//   t < start_delay 表示这片雪还没「出生」；与 alpha=0 区分开——后者还可能是 border
//   区（屏幕外）或淡入淡出带导致的，不代表未生成。
inline bool is_started(const Particle& p, float t) {
    return t >= p.start_delay;
}

// ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态。
//   size / alpha 也随 t 轻微脉动（形状不规则 + 生命周期淡入），仍是 t 的纯函数。
inline ScreenPos evaluate(const Particle& p, float t) {
    ScreenPos s;
    // ★ SnowBlossom 借鉴 3/3：错开生成。t < start_delay 时该粒子还没出现 → alpha=0。
    //   纯函数门控（不推进任何状态），t 定下来结果就定下来。
    if (t < p.start_delay) {
        s.alpha = 0.0f;
        return s;   // 其余字段保持默认（渲染层 alpha=0 不会画出来）
    }
    const float tt = t - p.start_delay;   // 每片雪用自己的「出生后时长」，相位自然错开

    // ★ SnowBlossom 借鉴 2/3：border 边框缓冲的循环下落。
    //   竖直周期扩到 (kDesignHeight + 2*kBorder)：粒子在 y ∈ [-border, height+border]
    //   区间循环，越过 +border 才回顶（而不是落底瞬间弹回），出入屏在屏幕外完成。
    const float period = kDesignHeight + 2.0f * kBorder;
    s.y = std::fmod(p.y0 + p.speed * tt, period) - kBorder;
    if (s.y < -kBorder) s.y += period;

    // 水平：整体风向 + 主摆动 + 二次慢摆 + 阵风/湍流（多频率叠加，不再是单一 sin）
    const float ph1 = tt * p.freq  + p.phase;
    const float ph2 = tt * p.freq2 + p.phase2;
    const float ph3 = tt * (p.freq * 1.73f + 0.31f) + p.phase2 * 1.7f; // 阵风高频
    const float ph4 = tt * (p.freq2 * 2.11f + 0.13f) + p.phase;        // 湍流低频
    float x = p.x0 + kWindSpeed * tt
            + p.drift  * std::sin(ph1)
            + p.drift2 * std::sin(ph2)
            + p.gust   * (std::sin(ph3) + 0.5f * std::sin(ph4));
    x = std::fmod(x, kDesignWidth);                                  // 水平环绕
    if (x < 0.0f) x += kDesignWidth;
    s.x = x;

    // 大小：基准 × size_mod × 形状脉动（rot 随时间缓慢自转，形状不僵直）
    const float pulse = 1.0f + p.wob * std::sin(tt * (p.freq * 0.9f + 0.4f) + p.phase2);
    s.size = p.size * p.size_mod * pulse;
    // 椭圆两半轴：ax 随脉动轻微变化，ay 用反向脉动，制造不规则非圆轮廓
    s.shape_ax = p.shape_ax * pulse;
    s.shape_ay = p.shape_ay * (2.0f - pulse); // ax 变大时 ay 变小，面积近似守恒
    s.rot = p.phase + tt * (p.freq2 * 0.4f);   // 确定性慢自转

    // 透明度：基准 × 微呼吸 × 生命周期淡入淡出。
    //   淡入带在屏幕内的顶部 [0, fade)、淡出带在底部 (height-fade, height]；border 区
    //   （屏幕外）不额外处理——粒子在屏幕外完成出生/回收，屏内始终可见，不再突兀弹回。
    float a = p.alpha * (1.0f + 0.08f * std::sin(tt * (p.freq + 0.7f) + p.phase));
    const float fade = 28.0f; // 顶部/底部淡入淡出带（设计空间像素）
    float life = 1.0f;
    if (s.y < 0.0f || s.y > kDesignHeight) {
        life = 0.0f;   // border 区（屏幕外）：完全透明，出入屏在屏外完成，看不见弹跳
    } else if (s.y < fade) {                                            // 出生淡入
        life = s.y / fade;
    } else if (s.y > kDesignHeight - fade) {                            // 落底淡出
        life = (kDesignHeight - s.y) / fade;
    }
    a *= life;
    if (a < 0.0f) a = 0.0f;
    if (a > 1.0f) a = 1.0f;
    s.alpha = a;
    return s;
}

// 远 → 近遍历（近景后画覆盖远景，制造景深，与 PoC render_frame 同序）。
// 渲染层用它驱动自己的光栅化，保证走同一份公式与同一遍历顺序。
template <typename Fn>
inline void each_particle(float time_sec, Fn&& emit) {
    const std::vector<Particle>& ps = particles();
    for (int L = 0; L < kNumLayers; ++L) {
        for (int i = 0; i < kNumParticles; ++i) {
            const Particle& p = ps[i];
            if (p.layer != L) continue;
            emit(evaluate(p, time_sec));
        }
    }
}

} // namespace snow_model
} // namespace gal::game
