# 自研滤镜后处理 PoC（不依赖 Skia）

验证 ADR-001「不引入 Skia，滤镜自研」的可行性：用 **CPU 端等价算法**证明
全屏滤镜（高斯模糊 / 景深 / 色偏 / 暗角 / 旧照）的**数学正确 + 视觉有效**，
并输出 PNG 对比图作证。

- **零第三方依赖**：纯 C++ 标准库 + 自带最小 PNG 编码器（复用 `poc/particle_snow` 已验证写法）。
- **不碰主工程、不搭 GL 窗口**：独立 CMake 工程。
- **确定性纯函数**：每种滤镜都是 `output_pixel = filter(input_image, params)`，
  无随机、无跨帧累积状态，同输入必同输出。

> 生产落地是 **FBO + 片元着色器（GPU）**。本 PoC 先用 CPU 把滤镜的算法/参数调对
> （见文末「CPU → GPU shader 映射」），CPU 验证通过即证明算法可行，GPU 是同一算法的并行版。

---

## 一、滤镜清单与算法

### 1. 高斯模糊（gaussian blur）—— 真高斯核 + 可分离两趟卷积
模糊是景深/柔焦的基础。这里做的是**真高斯核卷积**，不是 box blur。

一维高斯核（`radius=R`, `sigma=σ`）：

```
k[i] = exp(-(i-R)^2 / (2σ^2)),  i=0..2R ;  归一化 Σk[i]=1（保证亮度不变）
```

因为高斯是**可分离**的（`G2D(x,y)=G1D(x)·G1D(y)`），卷积分两趟：
先横向、再纵向，复杂度 `O(N·k)` 而非 `O(N·k^2)`。

```cpp
static std::vector<float> make_gauss_kernel(int radius, float sigma) {
    std::vector<float> k(2*radius+1);
    float sum = 0.f;
    for (int i = -radius; i <= radius; ++i) {
        float v = std::exp(-(float(i)*float(i)) / (2.f*sigma*sigma));
        k[i+radius] = v; sum += v;
    }
    for (float& v : k) v /= sum;              // 归一化
    return k;
}
// convolve_axis(): 对每个像素，沿一个方向对邻域做加权求和（边界 clamp）
// gaussian_blur_rgba(): 横向 convolve -> 纵向 convolve -> 写回 RGBA8
```

展示两档：`blur_small`（R=2, σ=1.5，轻微柔焦）与 `blur_large`（R=8, σ=5.0，明显糊）。
结果图 `filter_blur.png` 取大模糊档。

### 2. 景深（depth of field）—— 按区域混合不同模糊量
焦点在远处（画面上部），越靠下越模糊。做法：预计算 3 个模糊等级
（轻 R=2/σ=1.4、中 R=5/σ=3.0、重 R=9/σ=5.0），再按垂直位置 `y` 用**归一化线性权重**混合：

```
d      = clamp((y/h - focus) / (1 - focus))   // focus=0.18，焦点偏上
wSharp = 1 - wB ;  wHeavy = wB·wC ;  轻/中档平分余量
output = sharp·wSharp + blurA·wA + blurB·wMid + blurC·wHeavy   // 权重和恒为 1
```

顶部清晰、底部重糊，过渡平滑。

### 3. 色偏 / 暖冷色调（color grade）—— 逐像素色温乘系数
整体色温偏移。暖色：抬 R、压 B；冷色相反。这里输出暖黄（galgame 回忆/黄昏常用）：

```cpp
const float kr=1.18f, kg=1.02f, kb=0.80f;   // 暖黄
out.R = in.R*kr; out.G = in.G*kg; out.B = in.B*kb;   // 逐像素，clamp 到 0..255
```

### 4. 暗角（vignette）—— 按到中心距离压暗四角，中心不变
每个像素算到画面中心的归一化距离 `d`，用 smoothstep 软过渡压暗：

```
t = clamp((d - inner)/(outer - inner));  ss = t²(3-2t)     // smoothstep
factor = 1 - strength·ss        // strength=0.85, inner=0.35, outer=0.95
output = input · factor         // d=0(中心)→factor=1 不变；四角→明显压暗
```

### 5. 旧照 sepia —— 经典 sepia 变换矩阵
逐像素线性组合，去色并偏棕黄：

```
R' = 0.393R + 0.769G + 0.189B
G' = 0.349R + 0.686G + 0.168B
B' = 0.272R + 0.534G + 0.131B
```

---

## 二、确定性怎么保证
- 每种滤镜是**纯函数**：输出写到独立 buffer，不改输入；无随机、无跨帧累积状态。
- 测试图由**纯数学**程序化生成（渐变天空 + 太阳 + 正弦远山 + 固定色块/圆形），无随机数。
- 程序内做**确定性自检**：同一滤镜（vignette）跑两遍，逐字节比较，输出
  `determinism self-check: IDENTICAL (pass)`。任一滤镜同输入必同输出。

---

## 三、PNG 清单
全部输出到本目录（`engine/poc/filter_poc/`）：

| 文件 | 内容 | 尺寸 |
|---|---|---|
| `filter_original.png` | 原图（渐变天空+太阳+远山+色块+圆形） | 640×360 |
| `filter_blur.png` | 高斯模糊（大档 R=8/σ=5） | 640×360 |
| `filter_dof.png` | 景深（上清晰下模糊） | 640×360 |
| `filter_colorgrade.png` | 色偏（暖黄） | 640×360 |
| `filter_vignette.png` | 暗角（四角压暗） | 640×360 |
| `filter_sepia.png` | 旧照 sepia | 640×360 |
| **`filters_overview.png`** | **2×N 拼图对比（原图+各滤镜并排）** | 2590×738 |

> overview 为 4 列 × 2 行共 8 格，前 7 格依次是：原图、blur_small、blur_large、dof、
> colorgrade(暖)、vignette、sepia（拼图只贴图不画字）。

---

## 四、怎么证明滤镜视觉有效（不只是"生成了图"）
1. **PNG 本身是硬证据**，人能打开看：模糊图明显糊、景深图上下清晰度不同、
   色偏图整体偏黄、暗角图四角压暗、sepia 图偏棕黄。
2. **程序内自带量化自检**（运行时打印）：
   - 确定性：vignette 跑两遍逐字节一致 → `IDENTICAL (pass)`。
   - 暗角真压角：左上 40×40 角块平均亮度 `original=78.5 → vignette=12.5`（显著下降）。
3. **文件内容确实不同**：各滤镜 PNG 的 MD5 两两不同（不是同一张图改名）。
4. **PNG 结构有效**：所有文件 PNG 签名正确，且能被标准解码器解码为正确尺寸
   （640×360，overview 2590×738）。

> 建议直接打开 `filters_overview.png` 一眼对比全部滤镜。

---

## 五、这些 CPU 算法将来怎么映射到 GPU 片元着色器
生产环境：把原图渲染到 FBO 纹理，再对全屏 quad 跑片元着色器。同一套数学，逐像素并行：

| 滤镜 | CPU 做法 | GPU 片元着色器 |
|---|---|---|
| 高斯模糊 | 两趟卷积（横向→纵向） | 两 pass：pass1 横向、pass2 纵向；每片元对纹理做 `k` 次 `textureSample` 加权求和（可用 mip/双线性降采样加速） |
| 景深 DOF | 预算 3 级模糊 + 按 y 混合 | 同上出多级模糊纹理（或 `textureLod` 取不同 mip），片元里按 `uv.y`（或 depth buffer）算权重混合 |
| 色偏 | 逐像素乘 (kr,kg,kb) | 片元里 `color.rgb *= warmTint;`（可再加 lift/gamma/gain） |
| 暗角 | 按 d=dist(uv,center) 算 factor | 片元里 `float d=length(uv-0.5); color*= 1-strength*smoothstep(inner,outer,d);` |
| sepia | 3×3 矩阵逐像素 | 片元里 `color = mat3(...) * color;` |

关键点：CPU 版的**核/权重/系数**就是 GPU 版的 **uniform 常量**；CPU 的「逐像素乘/混合」
天然对应片元的逐片元运算；模糊的「邻域加权求和」对应多次纹理采样。算法完全一致，
只是 GPU 把这些独立像素计算并行化。所以本 PoC 调好的参数可近乎原样搬到 shader。

---

## 六、怎么编译运行

```
cmake -S engine/poc/filter_poc -B engine/poc/filter_poc/build
cmake --build engine/poc/filter_poc/build --config Debug
.\engine\poc\filter_poc\build\Debug\poc_filter.exe
```

在工作目录 `engine/poc/filter_poc/` 下生成上述 PNG。

> 说明：Release（`/O2`）在内存紧张的机器上可能触发编译器堆不足（MSVC `C1002`），
> 本项目曾在该环境下用 **Debug 配置**编译运行通过（Debug 用 `/Od`，编译器内存占用小得多）。
> 内存充足时 Release 亦可。

也可直接用 MSVC 单文件编译（与雪粒子 PoC 同法）：
```
cl /std:c++17 /utf-8 /Od filter.cpp
```

---

## 七、诚实说明：本 PoC 没做什么
- **没有跑在 GPU 上**：全部是 CPU 等价算法，验证的是**算法数学与视觉效果**，
  不是真实 shader/FBO 管线。GPU 映射（第五节）是设计说明，**未在本 PoC 中实现或实测**。
- **模糊性能未优化**：真高斯核直接卷积（DOF 预算 3 级），CPU 上够验证用，未做
  FFT/盒式多次逼近/降采样等生产优化；未测帧时间。
- **滤镜参数是手工调的**，未做 UI 实时调节，也未做主观画质评测。
- **色偏只输出了暖色档**（冷蓝同理，仅系数不同，未单独出图）。
- **未接主引擎渲染管线**、未做 HDR/线性空间处理（在 sRGB 近似空间直接算，足够 PoC 用）。
- 未做自动像素级 diff 阈值断言（自检是运行时打印 + 人眼/解码器核对），可后续补 gtest。