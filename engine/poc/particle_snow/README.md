# 确定性（Deterministic）下雪粒子 PoC

验证 galgame 演出里"**雪粒子的位置用时间参数化的解析函数驱动**"这条路可行，并输出**真实 PNG 截图**作证。

> ⚠️ **为什么必须"确定性"**：galgame 演出要支持**存档读档 / 回看跳转 / 快进精确复现**。
> 所以雪粒子**不能**用"每帧累积更新状态"（`pos += vel*dt`）——那样跳转到任意时刻会算不出正确位置、存档读档画面会跳变。
> 本 PoC 的核心是：**位置是时间 t 的解析函数 `f(t, seed)`**，任意时刻 t 直接算出每个粒子的位置，与"是否逐帧播放过"完全无关。

---

## 1. 确定性公式（position = f(t, seed) 的具体实现）

见 `snow.cpp`。每个粒子有一个**固定随机种子**派生的静态参数 `{x0, y0, speed, drift, freq, phase, size, alpha, layer}`，运行时位置只用 t 计算：

```cpp
struct ScreenPos { float x, y, size, alpha; };

// ★ 核心：位置是时间 t 的解析函数，无任何跨帧累积状态
static ScreenPos evaluate(const Particle& p, float t) {
    ScreenPos s;
    s.y = std::fmod(p.y0 + p.speed * t, float(kHeight));     // 循环下落
    if (s.y < 0) s.y += float(kHeight);
    s.x = p.x0 + p.drift * std::sin(t * p.freq + p.phase);   // 正弦水平漂移
    s.x = std::fmod(s.x, float(kWidth));                     // 水平环绕
    if (s.x < 0) s.x += float(kWidth);
    s.size  = p.size;
    s.alpha = p.alpha;
    return s;
}
```

- **下落**：`y = (y0 + speed * t) % height`，落到屏幕底部后循环回顶部。
- **水平漂移**：`x = x0 + drift * sin(t * freq + phase)`，正弦摆动模拟风。
- **每粒子一个固定种子**：`make_particles(seed)` 用 `std::mt19937(seed)` 一次性生成全部静态参数，之后 evaluate **只读参数、只依赖 t**。

## 2. 怎么保证可复现（同 t → 同结果）

1. **静态参数来自固定种子**（`kSeed = 20261130`）。`std::mt19937` 是确定性 PRNG，种子相同 → 参数完全相同。
2. **evaluate 无隐藏状态**：不读写任何跨帧累积量，输出只是 `(参数, t)` 的纯函数。所以**跳到任意 t**（例如直接算 `t=123.4s`）和"从 0 逐帧播到 123.4s"得到的粒子位置**逐位一致**。
3. **程序内置自检**：对同一个 `t=1.2345` **独立计算两遍**，逐字节 `memcmp` 位置数组，运行时打印：
   ```
   reproducibility self-check (t=1.2345, two independent evaluations): IDENTICAL (pass)
   ```
4. 因为是解析函数，读档/跳转时**不需要重放历史帧**，直接把当前时间代入即可 —— 这正是 galgame 回看/快进需要的性质。

## 3. 三层景深（近大远小 / 近快远慢）怎么做

粒子分 3 层（`kNumLayers = 3`，每层 140 个，共 420 个），每层给不同的参数区间：

| 层 | depth | 下落速度 speed | 半径 size | 不透明度 alpha | 摆动幅度 drift |
|----|-------|----------------|-----------|----------------|----------------|
| 0 远景 | far  | 18–35 px/s（慢） | 0.8–1.6 px（小） | 0.30–0.50（淡） | 4–10 px |
| 1 中景 | mid  | 40–70 px/s       | 1.6–2.6 px       | 0.50–0.75       | 8–18 px |
| 2 近景 | near | 80–130 px/s（快）| 2.6–4.2 px（大） | 0.75–0.95（实） | 14–30 px |

绘制时**按 远→近 顺序**把雪粒画到帧缓冲（近景覆盖远景），配合近快远慢的视差，产生景深/层次感。

## 4. 生成的 PNG（硬证据）+ 怎么证明"在动"

程序在**当前工作目录**写出三张 640×360 的 PNG：

- `snow_t0.png` — t = 0 s
- `snow_t1.png` — t = 1 s
- `snow_t2.png` — t = 2 s

**证明不同 t 画面不同**：
- 运行时打印的样例粒子 #0 三时刻位置明显不同（在动）：
  ```
  t=0s -> x=301.91 y=255.23
  t=1s -> x=305.63 y=287.40
  t=2s -> x=307.06 y=319.58
  ```
- 三张文件的 **MD5 两两不同**（说明像素内容确实变了）：
  ```
  snow_t0.png  DDEE626EB873966D7CB9A4E8978A7809
  snow_t1.png  C0DA2983072C52BF8260A1D49AF99E52
  snow_t2.png  7BEBAA752BCBB910C9F14BC80ACD8F67
  ```
  （文件大小恰好相同只是因为 PNG 压缩分块，内容哈希不同才是关键。）
- **肉眼看**：直接打开三张图对比，雪花位置不同；同一雪花在三张图里沿"下落 + 正弦摆动"轨迹移动。

## 5. 用的渲染 / 写 PNG 方式

- **渲染**：纯 CPU 软件光栅化。先把夜空渐变填进 RGBA8 帧缓冲，再对每个粒子按半径画实心圆做 alpha 混合（source-over）。不依赖 GPU / SDL / Skia，最小可跑。
- **写 PNG**：复用 `poc/common/min_png.h`（8-bit RGBA、filter 0、zlib stored 块 + adler32 + CRC32，只依赖 C++ 标准库）。早期 `snow.cpp` 自带一份重复实现，现已并入共享头，避免多处各自漂移。
  - 说明：本工程 `third_party/stb/` 里**只有 `stb_image.h`（读），没有 `stb_image_write.h`（写）**，所以为了"零第三方依赖、编译就能出图"，直接内置了写 PNG 的最小实现。渲染/编码都不依赖 `poc/skia_shared_gl/libSkiaSharp.dll`。

## 6. 怎么编译运行

### 方式 A：CMake（推荐，独立工程，不碰主工程）
```bat
cd engine\poc\particle_snow
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
:: 在 particle_snow 目录下运行，PNG 落到当前目录
.\build\Release\poc_particle_snow.exe
```
> 注意：本机默认 generator 会被解析到 clang++，而 clang++ 配 MSVC STL 头会报错；**请显式指定 MSVC（`-G "Visual Studio 18 2026"`）**。

### 方式 B：手动 cl 编译（单文件，无需 CMake）
在 "x64 Native Tools Command Prompt for VS" 里：
```bat
cd engine\poc\particle_snow
cl /std:c++17 /utf-8 /O2 /W4 /EHsc snow.cpp /Fe:poc_particle_snow.exe
poc_particle_snow.exe
```
运行后当前目录生成 `snow_t0.png` / `snow_t1.png` / `snow_t2.png`。

## 7. 边界与诚实说明（本 PoC **没做**的事）

- ❌ **没接进主工程**：完全独立的 PoC，只在 `engine/poc/particle_snow/`，**零改动** `src/**`、`include/**`、顶层 `CMakeLists.txt`、任何现有 build 目标。
- ❌ **没有 GPU instancing**：只是 CPU 软件光栅化画圆点，验证"解析函数驱动 + 可复现"这件事；真正的 GPU instanced quad 渲染留给接入主工程时做。
- ❌ **没有接入真实渲染器 / ImGui 调参面板**：没有实时窗口、没有时间轴拖动 UI；目前只离线渲染固定 t 的截图。
- ❌ **没有雪花纹理 / 闪烁 / 风场噪声**：雪粒是纯白圆点 + 简单边缘 alpha 衰减；没有贴图、没有 per-particle twinkle、没有 flow-noise 风。
- ❌ **没有做浮点跨平台一致性**：`sin/fmod` 在同一编译器/平台内确定；跨平台位级一致需要额外约束（本 PoC 未覆盖）。

## 文件清单

```
engine/poc/particle_snow/
├── CMakeLists.txt     独立 CMake 构建
├── snow.cpp           确定性雪粒子模型 + 软件光栅化 + 自带 PNG 编码器 + 可复现自检
├── README.md          本文件
├── snow_t0.png        t=0s 截图（硬证据）
├── snow_t1.png        t=1s 截图（硬证据）
├── snow_t2.png        t=2s 截图（硬证据）
└── build/             CMake 构建输出（可删）
```