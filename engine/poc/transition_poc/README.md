# 场景转场效果 PoC（确定性 / deterministic）

验证 galgame 常见**场景级转场**（背景 A 过渡到背景 B）的算法可行性，并把过渡中段（t=0.5）及对照帧输出成 PNG 作证。复用 `poc/particle_snow` 已验证的模式：**纯 CPU 软件光栅化 + 自带最小 PNG 编码器（零第三方依赖）**。本 PoC **不接主工程**，落地是后续工作。

## ★ 核心设计：确定性 + 可复现

转场帧是 `(t, 场景A, 场景B, 固定种子)` 的**解析函数**，没有任何跨帧累积状态：

- 给定过渡进度 `t`（0→1）和场景 A/B，**输出唯一确定的一帧**。
- 任意 `t` 直接计算，与是否逐帧播放无关。因此存档读档 / 回看跳转 / 快进都能**精确复现**同一过渡画面。
- **溶解（dissolve）的逐像素噪声掩码用固定种子（`kSeed = 20261130`）用 `std::mt19937` 生成一次、全程复用**，不每帧随机。否则同一 `t` 无法复现。
- 夜景星星同样用固定种子生成。

程序启动时会做**可复现性自检**：对每种转场在 t=0.5 各算两遍，逐字节比较帧缓冲，必须完全一致（打印 `IDENTICAL (pass)`）。

## 转场算法

| 转场 | 算法 | t=0.5 观感 |
|------|------|-----------|
| **fade 淡入淡出** | t<0.5 显示 A 整体亮度 `1-2t`（A→黑）；t≥0.5 显示 B 亮度 `2t-1`（黑→B）。经典黑场过渡。 | A 半暗（偏黑场中段） |
| **dissolve 溶解** | 逐像素：`mask[i] < t` 的像素取 B，否则取 A。mask 固定 → 颗粒感混合。 | 约一半像素 A、一半 B，碎颗粒 |
| **wipe 擦除** | B 从左到右推开 A，边界 `t*kWidth`，带 8px 柔和过渡带。 | 左半 B（夜景）、右半 A（日景） |
| **wipe_center 中心擦除** | 从画面中心向两边扩展 B。 | 中间 B、两侧 A |
| **flash 闪白** | 三角形包络 `1-|t-0.5|/0.3`（平方锐化），峰值在 t=0.5，向 B/A 叠白。 | 几乎全白（白闪峰值） |
| **shake 震动** | B 整体偏移 `(dx,dy)`，幅度包络 `sin(πt)`、高频正弦抖动。位移是 t 的解析函数。 | 夜景整体位移 + 边缘黑边 |

场景：**A = 浅蓝日空渐变 + 太阳光晕**；**B = 深紫夜空渐变 + 固定种子星星**。程序化生成，不用真实图片。

## PNG 清单

过渡中段（t=0.5，最能看出转场类型）：
- `fade_t05.png` — 淡入淡出
- `dissolve_t05.png` — 溶解
- `wipe_t05.png` — 左→右擦除
- `wipe_center_t05.png` — 中心向两边擦除
- `flash_t05.png` — 闪白
- `shake_t05.png` — 震动（单帧示意）

对照帧：
- `ref_t0_sceneA.png` — t=0（纯场景 A 日景）
- `ref_t1_sceneB.png` — t=1（纯场景 B 夜景）

对比拼图：
- `transitions_overview.png` — 各转场 t=0.5 横向并排（每格下方一段白色横线，长度按序号递增以区分格序）

## 编译运行

Windows / MSVC（Developer Command Prompt）：

```bat
cd engine\poc\transition_poc
cl /std:c++17 /utf-8 /O2 transition.cpp
transition.exe
```

Clang / GCC（Linux/macOS）：

```bash
cd engine/poc/transition_poc
c++ -std=c++17 -O2 transition.cpp -o transition
./transition
```

运行后在本目录输出上述 PNG。

## 边界 / 未做

- **未接主工程**：仅独立 PoC，不碰 `src/**`、`include/**`、顶层 CMake。
- **纯 CPU**：未用 GPU / skia / GL 窗口（沿用雪粒子 PoC 的 CPU 光栅化路线）。
- **shake 仅单帧示意**：真正的震动观感需多帧 / GIF，这里只输出 t=0.5 单帧位移画面作算法示意。
- PNG 的 overview 标题用白色横线长度区分格序（避免引入字体依赖），非文字标签。
