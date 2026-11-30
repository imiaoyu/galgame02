# C-01 Skia RenderCore · PoC 发现（FINDINGS）

> 更新：2026-11-28。**Q1 已实测通过**（此前因"拿不到 Skia"卡住，现已用本机现成库跑通）。

---

## 0. 重大转机：本机就有现成的 Skia 库

第一版 PoC 只试了**官方 gn/depot_tools 源码编译 + 包管理器**，结论"拿不到 Skia"——那是**搜索盲区**：没做全盘二进制扫描。负责人指出"有工具，仔细找"后，全盘扫描定位到：

**`libSkiaSharp.dll`（x64，9413952 字节）**
路径示例：`C:\Users\administered\.workbuddy\binaries\PortableGit\versions\1.3.0\mingw64\bin\libSkiaSharp.dll`
（同款副本：`D:\Program Files\WorkBuddy\resources\vendor\PortableGit\mingw64\bin\`）

dumpbin 核实：
- **PE x64**（machine 8664）——与本项目 SDL3+引擎的 x64 匹配 ✓
- **非托管原生 DLL，无 .NET CLR 头** ✓
- **C API**（snake_case `gr_*` / `sk_*`，**941 个导出**，带 `KeepSkiaCSymbols` 标记）——C ABI 跨编译器稳定，**MSVC 进程可直接 LoadLibrary 链接**，不受 C++ name-mangling 影响 ✓
- **GL 后端齐全**：`gr_direct_context_make_gl`、`gr_glinterface_create_native_interface`、`gr_backendrendertarget_new_gl`、`get_gl_framebufferinfo`、`sk_surface_new_backend_render_target`、`sk_surface_flush_and_submit`、全套 `sk_canvas_*` ✓

> 机上另有 5 份 SkiaSharp 副本，但只有这份 mingw64 的 `libSkiaSharp.dll` 是 **x64 非托管**；其余要么 x86、要么是 .NET 托管的 `SkiaSharp.dll`（含 `_CorDllMain`+`#Strings`），不可链接。

**这绕开了整个 gn/depot_tools 构建链**——不用编译 Skia，直接 LoadLibrary 用。

---

## 1. Q1 共享 GL context —— ✅ **实测通过**

### 1.1 验证器
`q1_min_verifier.cpp`（同目录），用 **LoadLibrary + GetProcAddress 运行期绑定**（自定函数指针签名，**完全不需要 skia_c.h 头文件**，规避"缺头文件 + 缺导入库"两个障碍）。编译：MSVC `cl /utf-8`，链接仅 SDL3.lib + opengl32 + 系统库。

### 1.2 实测流程与输出
```
[step1] SDL3 窗口 + GL 3.3 core context 已建立并 make_current
[bind]  libSkiaSharp.dll 已加载, HMODULE=00007FFF635D0000
[bind]  入口齐全: create_native_interface=...BF80  make_gl=...B570
[step3] gr_gl_interface 已创建: ...4DD0（内部已绑当前 GL 的 WGL 函数指针）
[Q1 PASS] Skia GrDirectContext 已 attach 到 SDL 的 GL context: ...E1A0
          → Q1「共享 context 可行吗」= 实测可行（GrDirectContext 非 null）
[cleanup] gl_interface 已释放
[done]   全部通过 (EXIT=0)
```
证据链：**EXIT=0 干净退出 + `GrDirectContext` 返回非 null 真实指针（...E1A0）+ 全流程跑到 `[done]`**。

### 1.3 关键设计（为何不手填 GL 结构体）
`gr_glinterface_assemble_gl_interface` 需要手填一整个 GL 函数指针结构体（布局需 skia_c.h，本环境拉不到、猜错会崩）。
改用 **`gr_glinterface_create_native_interface()`（无参）**——它内部经平台（Windows WGL）自取 native GL 指针。前提是**当前线程已有 bound GL context**（SDL 建 + `SDL_GL_MakeCurrent`），这正是 SDL 骨架提供的。于是：
```
gr_gl_interface* if = gr_glinterface_create_native_interface();  // 内部绑当前 GL 的 WGL 指针
GrDirectContext* gr = gr_direct_context_make_gl(if);             // attach 到 SDL 的 context
```
**实测 make_gl 返回非 null → Skia 成功 attach 到 SDL 建的同一个 GL context。**

---

## 2. Q2 / Q3 / Q4 —— 设计推导成立，**尚未实测**

| 问题 | 设计结论 | 状态 |
| --- | --- | --- |
| Q2 帧内提交顺序 | Skia 画**离屏** texture（`sk_surface_new_backend_render_target`），不碰默认 FB、不动 ImGui 状态；ImGui 把该 texture 当 Image 画到默认 FB | 设计正确，**未运行**（需补 Q2/Q3 的 surface/texture 结构体） |
| Q3 纹理生命周期 | `GrDirectContext`/`SkSurface` 长持有跨帧复用，`sk_surface_flush_and_submit` 每帧提交，释放先 surface 后 context | 设计明确，**未运行** |
| Q4 像素一致性 | 收敛到单一绘制函数，编辑器画布与运行时舞台共用 | 设计一致，**未运行**（需端到端两处截图对比） |

**为何未运行**：Q2/Q3 需要 `gr_backendrendertarget`、`gr_gl_framebufferinfo`、`sk_imageinfo`、colortype 枚举等**结构体/枚举的确切布局**——这些必须来自 skia_c.h（本环境拉不到），猜错会崩或画出脏数据。Q1 特意选了**无需任何结构体**的 `create_native_interface` 入口，所以能先跑通。

---

## 3. 给主工程的接入建议（RenderCore）

1. **引入 `RenderCore` 抽象**，持有唯一 `GrDirectContext*`（经 `gr_glinterface_create_native_interface` + `gr_direct_context_make_gl` 创建，生命周期 = GL context）。
2. **对外接口** `ISceneTarget { textureId(); canvas(); submit(); }`：编辑器画布与运行时舞台**共用同一套组件绘制代码**（Q4）。
3. **纹理桥接**：`gr_backendtexture_get_gl_textureinfo` 取 GL id 当 `ImTextureID`；**长持有 surface 禁止每帧重建**，每帧只 `sk_surface_flush_and_submit`；resize 才重建。
4. **帧内契约**：`glClear(默认FB) → RenderCore.submit()（只碰离屏）→ ImGui RenderDrawData → Swap`。
5. **分发方式**：生产代码建议仍用 LoadLibrary/GetProcAddress 或生成导入库（`dumpbin /EXPORTS` + `.def` → `lib`），避免硬依赖那份 mingw 构建的 DLL 的部署。

---

## 4. 替代方案（若最终不采用 Skia）

- 继续用 ImGui DrawList 自绘（当前 v0.1 就是，已能出商业观感）；
- Skia CPU(raster) 后端（同一 DLL 也支持，无需 GL 共享）；
- Cairo；
- 维持现状 + 局部贴图底板。

---

## 5. 诚实边界

- **已实测**：Q1（共享 GL context）——EXIT=0 + GrDirectContext 非 null。
- **未验证**：Q2/Q3/Q4（需结构体布局）；无完整渲染截图（Q1 验证器是 `SDL_WINDOW_HIDDEN`、无 ImGui、无 Skia 绘图，只验 context attach）。
- **DLL 出身**：mingw(gcc) 构建，本项目 MSVC。**C API 部分跨编译器可用（Q1 已证）**；但若将来误用其 C++ 符号会 ABI 冲突——坚持只用 C API。
- **文本/ICU**：`icudtl.dat`（Skia 文本编码数据）本次未定位到；本验证器不碰文本，不受影响。落地若需 `SkFont`/文字渲染，需补 ICU 数据。
- **DLL 部署**：这份 `libSkiaSharp.dll` 来自 WorkBuddy(Git GUI) 的 vendor，**不是我们可再分发的**。生产落地需换正版渠道（官方预编译 / 自建 gn 构建 / 或商业授权），否则有许可风险。这点必须在采用前由负责人确认。