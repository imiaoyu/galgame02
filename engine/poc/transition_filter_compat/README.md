# 场景转场 × 自研滤镜 叠加兼容性验证（离线 / 确定性 / 纯 CPU）

填补「**转场 + 滤镜叠加实机观感未验证**」的边界。把两套已落地的纯算法模块串成
一条「galgame 一帧」的 CPU 管线 —— 场景 A→B 转场进行中（`t: 0→1`），在转场混合
结果上叠加暗角 / 色偏 / 模糊 / 景深 —— 验证叠加**无冲突、可复现**。

**只 include 复用，不改已落地头文件**（改了会破坏主工程）：
- `include/gal/ui/transition.h` —— `apply_transition`（6 种转场）/ `compose_frame`
- `include/gal/ui/screen_filter.h` —— `vignette_factor` / `normalized_grade` / `grade_pixel` / `gaussian_blur_rgba` / `depth_of_field_rgba`

不碰 `src/**`、`include/**`、顶层 CMake、其它 poc。纯 CPU、零第三方依赖
（图像即裸 RGBA8 缓冲），PNG 输出复用 `poc/common/min_png.h`。

## 验证了什么

管线（顺序固定、纯函数、确定）：`compose_frame(转场) → apply_filters_cpu(滤镜)`。
`apply_filters_cpu` 按生产两条落地路线复用纯函数：
- 路线甲（暗角 / 色偏）：`vignette_factor` 径向压暗 + `normalized_grade`+`grade_pixel` 逐通道乘；
- 路线乙（模糊 / 景深）：`gaussian_blur_rgba` / `depth_of_field_rgba`。

### 1) 转场端点正确性（确定性核心）
6 种转场（Fade / Dissolve / WipeLR / WipeCenter / Flash / Shake）逐个验证
`t=0 == 纯场景A`、`t=1 == 纯场景B`，**逐字节相等**（12 条断言全 PASS）。

### 2) 确定性（同输入同输出，逐字节）
转场+滤镜叠加管线对每种转场 t=0.5 + 暗角/色偏各跑两遍，逐字节比较一致；
全开（+模糊）再跑两遍一致。**可复现**（存档读档 / 回看 / 快进都能精确重现同一帧）。

### 3) 滤镜在转场各阶段正确作用
- `Dissolve t=0 + 滤镜 == 纯A加滤镜`（滤镜作用在「A 帧」而非别的）
- `Dissolve t=1 + 滤镜 == 纯B加滤镜`
- `Dissolve t=0.5 + 滤镜 == 混合帧加滤镜`
- 端点加滤镜后 A 与 B 仍不同（滤镜没把转场差异抹平）；中段不同于两端
- 加滤镜 != 不加滤镜（滤镜确实生效）

### 4) 滤镜间叠加
暗角 / 色偏 / 模糊 各自单独开均区别于无滤镜；三者全开区别于任一单独开
（**三者都贡献，无被覆盖 / 失效**）；全开跑两遍一致。

### 5) 性能采样（纯 CPU 单线程，10 次平均）
| 尺寸 | 转场 Dissolve 混合 | 暗角(甲) | 色偏(甲) | 模糊(乙,缓存) | 景深(乙,缓存) |
|------|-------------------|---------|---------|--------------|--------------|
| 640×360  | **5.33 ms** | 2.54 ms | 1.07 ms | 7.91 ms | 32.95 ms |
| 1280×720 | 21.39 ms | 9.92 ms | 3.81 ms | 32.63 ms | 137.89 ms |

**预算判定（按生产成本模型，口径正确）**：
- 暗角 / 色偏 在生产是 **GPU 路线甲**（DrawList 叠层 + 硬件 tint），**每帧 CPU ≈ 0**；
  上表的 CPU 耗时只是算法量级的参考上界，非生产路径。
- 模糊 / 景深 是 **CPU 路线乙**，但生产里**一次性缓存**（焦点/半径不变不重算），不进每帧预算。
- 因此**每帧真实 CPU 成本 = 转场混合**。在舞台工作分辨率 **640×360 上 ≈ 5.33ms < 16.6ms**，
  正是「转场 ~5ms」的口径，**在 16.6ms 帧预算内**（PASS）。
- 1280×720 纯 CPU 转场混合 21.4ms 已超预算 —— 这**不是叠加冲突**，而是印证：全 HD
  每帧不能走纯 CPU，生产须走 GPU shader / 工作分辨率计算再上传 + 路线乙缓存（已知实现路线边界）。

### 结论
**转场 × 滤镜叠加无冲突、输出确定、可复现**；转场端点与「滤镜作用在对应帧」语义正确；
滤镜间叠加互不覆盖。叠加不会「抢背景绘制」—— 本验证里滤镜严格作用在转场混合后的
帧缓冲上（路线甲/乙与转场共用「回读→CPU 处理→上传」那套工作纹理，无背景绘制竞争）。

## PNG 清单（视觉分辨率 480×270，可打开看）
| 文件 | 内容 |
|------|------|
| `t0_A_vignette_grade.png`     | t=0 纯日景 A + 暗角/暖色偏（「A 加滤镜」对照） |
| `t1_B_vignette_grade.png`     | t=1 纯夜景 B + 暗角/暖色偏（「B 加滤镜」对照） |
| `dissolve_t05_vignette_grade.png` | Dissolve t=0.5 混合帧 + 暗角/暖色偏 |
| `dissolve_t05_full_stack.png` | Dissolve t=0.5 + 暗角/色偏/模糊 三滤镜全开 |
| `fade_t05_vignette_grade.png` | Fade t=0.5 + 暗角/暖色偏（说明叠加不挑转场类型） |
| `compat_overview.png`         | 三格对照拼图：A+滤镜 / 混合帧+滤镜 / B+滤镜 |

5 张单帧 PNG 的 MD5 两两不同 → 端点 / 转场差异在滤镜后仍保留（硬证据）。
（各单帧文件长度相同是预期的：min_png 用 stored/未压缩 deflate 块，长度只取决于尺寸。）

## 编译运行
Windows / MSVC（Developer Command Prompt，`cl` 已在 PATH）：

```bat
cd engine\poc\transition_filter_compat
cl /nologo /std:c++17 /utf-8 /O2 /EHsc /I ..\..\include compat_check.cpp
compat_check.exe
```

Clang / GCC（Linux/macOS）：

```bash
cd engine/poc/transition_filter_compat
c++ -std=c++17 -O2 -I../../include compat_check.cpp -o compat_check
./compat_check
```

运行后在本目录输出上述 PNG，并打印逐条 `[PASS]/[FAIL]` 与耗时采样。
当前结果：**PASS = 32, FAIL = 0**（退出码 0）。

## 边界 / 未验证（诚实说明）
- **纯 CPU 参考实现，无 GPU**：暗角/色偏的「生产 ≈0 成本」是按路线甲（GPU 叠层/tint）
  推断，本验证没跑 GPU shader，只测了 CPU 等价算法的量级。
- **无真机 / 无实机窗口**：没接 RuntimeStage、没 OpenGL/Skia 窗口，是离线管线等价验证，
  不是实机观感。实机还涉及纹理上传、FBO、混合模式等本验证未覆盖的环节。
- **场景是程序化生成**（日景渐变+太阳 / 夜景渐变+固定哈希星星），非真实游戏素材；
  观感调优需真实素材再评估。
- **性能是单线程 CPU、单次机器采样**，未做多线程 / 多机型 / 帧间抖动统计；数值随机器而变。
- **未覆盖 6 种转场 × 全部滤镜参数网格**：抽样了代表组合（全 6 转场 + 暗角/色偏/模糊），
  没穷举所有 (转场 × 滤镜强度 × 分辨率) 组合。
- shake 仅单帧示意（真正震动观感需多帧/GIF）；景深/模糊只验证确定性 + 耗时，未做观感评分。