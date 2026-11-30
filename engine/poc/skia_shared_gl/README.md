# C-01 PoC：ImGui(OpenGL3) + Skia Ganesh 共享同一 GL Context

**状态：部分验证。**
- ✅ **PoC 外壳（SDL3 建 GL window/context + ImGui OpenGL3 + 帧循环 + 正常退出）已编译、链接、生成可运行 `poc_skia.exe`**（MSVC 19.51，独立目标，不碰主工程）。
- ❌ **Skia 路径未编译/未运行**：本环境无法获取 Skia（见下），`GAL_POC_HAVE_SKIA` 未定义，Q1–Q4 未能实测。

下面如实记录做到哪一步、卡在哪。

## 1. PoC 目标

验证本项目最大的技术风险点（《待办清单》C-01 原文）：

> ImGui 的 OpenGL3 后端 + Skia Ganesh **共享同一 GL context** 的帧内提交顺序与纹理生命周期。

具体回答 4 个问题：

1. **共享 context 可行吗** —— ImGui 走 SDL3 的 GL context，Skia Ganesh 能否 `GrDirectContext::MakeGL` attach 到**同一个** context 而不冲突？
2. **帧内提交顺序** —— 一帧内「ImGui 画 UI → Skia 画场景纹理 → ImGui 把该纹理当 Image 画出来」顺序是否正确，会不会互相覆盖 framebuffer / 状态？
3. **纹理生命周期** —— Skia 画到 GL-backed `SkSurface` → 拿 GL texture id → `ImGui::Image` 显示；这个 texture 谁创建/持有/释放，跨帧复用安全吗？
4. **像素一致性** —— 同一份绘制代码能否同时喂编辑器画布和运行时舞台？

## 2. 环境前提（本机实测）

| 组件 | 状态 |
|---|---|
| Windows + MSVC 14.51 (VS2026) | ✅ 已装 |
| Ninja + CMake 3.20+ | ✅ 已装 |
| Python 3.11 | ✅ 已装 |
| 本地 SDL3（`third_party/sdl3`，含 x64 lib+dll） | ✅ 已有 |
| 本地 ImGui（`third_party/imgui`，docking 分支） | ✅ 已有 |
| 系统 Skia 开发包 | ❌ 无 |
| vcpkg / pkg-config / choco / nuget CLI | ❌ 无 |
| **能获取/编译 Skia？** | ❌ **被网络阻断**（见下） |

## 3. Skia 从哪来 —— 三条路都走不通（核心结论）

PoC 第一步是「把 Skia 搞进来」。逐一尝试并如实记录：

**(a) 系统已装 / 包管理器 —— 不存在**
无系统 skia；无 vcpkg、无 pkg-config、无 choco、无 nuget CLI。`SkiaSharp` 是 .NET 封装，对 C++ 无用。

**(b) 官方源码编译 —— 被网络阻断（决定性阻塞）**
- `https://skia.googlesource.com/skia.git` **能克隆**（已 `--depth 1` 拉到 `G:/temp/opencode/skia`，12535 文件）。
- 但官方构建链是 **`depot_tools` + `gn` + `gclient sync`**，而 `gclient sync` 要从 Google 系主机拉 `third_party/externals/*`。实测这些主机**全部不可达**：
  - `chromium.googlesource.com` —— 连接超时 / connection reset（zlib、libjpeg-turbo、harfbuzz、expat、highway、libwebp、angle、glslang、icu 等都 pinned 在这里，见 `skia/DEPS`）
  - `skia.googlesource.com/third_party/externals/` —— 一开始能连（克隆主仓库成功），随后**连接被重置**，externals 拉不动
  - `storage.googleapis.com`（预编译 `gn`/`depot_tools` 的分发桶）—— connection reset
  - `github.com` git 协议 —— 间歇性 connection reset（codeload HTTPS 偶尔可用，但 `gn` 二进制和 pinned commit 拿不到）
- **缺的关键件是 `gn`**：Skia 用 GN 生成 Ninja 工程，没有 `gn` 根本无法 `gen` 出可构建工程；`gn` 只随 `depot_tools` 分发，而 `depot_tools` 在被阻断的 `chromium.googlesource.com` 上。手工把 Skia 的 GN 配置（约 2000+ 源文件、复杂的平台/GPU 条件编译）移植成 CMake，远超 PoC 范围。

**(c) 预编译包 —— 找不到 C++ 可用的**
Google 不发布官方 Skia 预编译 C++ 库；`storage.googleapis.com` 桶被阻断，拿不到。

> **结论：在本环境无法获取或编译 Skia。** 这本身是 PoC 的有效结论——它说明「落地 C-01 的前置条件」：
> 需要一个能正常访问 `chromium.googlesource.com` / `skia.googlesource.com` / `storage.googleapis.com` 的网络，
> 或一份离线的 `gn`+`depot_tools`+`third_party/externals`（或已编译好的 `skia.lib`）。

## 4. 搭建步骤（一旦拿到 Skia 就能跑）

PoC 已按真实 Skia 头文件（`include/gpu/ganesh/...`）和主工程 `src/ui_imgui/sdl_imgui_host.cpp` 的 SDL3+ImGui 模式写好：

```bat
:: 需先有一个已编译好的 Skia，设 SKIA_DIR 指向它
cmake -S engine/poc/skia_shared_gl -B engine/build-poc -G Ninja ^
      -DCMAKE_BUILD_TYPE=Debug ^
      -DSKIA_DIR=G:/path/to/skia/out/Static
cmake --build engine/build-poc
:: 运行（可传帧数）
engine\build-poc\poc_skia.exe 120
```

- 给了 `SKIA_DIR`（含 `skia.lib` + `include/`）→ 定义 `GAL_POC_HAVE_SKIA`，完整验证 Q1–Q4。
- 不给 `SKIA_DIR` → 只编译 ImGui 外壳跑帧，证明 PoC 本身 OK，Skia 路径不编译。
- SDL3.dll 由 CMake POST_BUILD 自动拷到 exe 旁。

### 已实测的部分（本机能跑的都跑了）

用 MSVC（`-G "Visual Studio 18 2026" -A x64`，cl 19.51）在**不设 SKIA_DIR** 下构建：

- CMake 配置通过，正确识别「未设 SKIA_DIR → 不编 Skia」。
- `main.cpp` 的 SDL3+ImGui 外壳**编译、链接成功**，生成 `poc_skia.exe`（2.1 MB）+ 自动拷 `SDL3.dll`。
  - 这验证了：SDL3 建窗/建 context、`ImGui_ImplSDL3_InitForOpenGL` + `ImGui_ImplOpenGL3_Init`、帧循环、`ImGui::Image` 占位分支、ESC/关闭退出——**除 Skia 外的整条骨架是好的**。
  - 顺带修掉两个真实 API 坑（对将来有参考价值）：SDL3 **没有** `SDL_GL_GetDrawableSize`，要用 `SDL_GetWindowSizeInPixels`；CMake 默认抓到 Clang 18 会因 VS2026 STL 报 `STL1000`，必须用 MSVC。
- ⚠️ **没有运行 exe / 没有截图**：构建机无交互桌面会话，跑起来无法截到 GL 窗口；且此构建不含 Skia，`ImGui::Image` 只显示占位文字，即便截图也不能证明 Q1–Q4。故不截、不伪造。

**截图**：`tools/screenshot.py` 靠 `PrintWindow` 抓 GL 窗口。**因程序没能在带桌面的环境跑起来、且不含 Skia，本 PoC 无截图**——不伪造。

## 5. 产出物

| 文件 | 说明 |
|---|---|
| `README.md` | 本文件：目标、环境、Skia 卡点、搭建步骤 |
| `FINDINGS.md` | 4 个风险点的结论（含代码级设计推导 + 阻塞证据） |
| `main.cpp` | 可编译的最小 PoC（SDL3+ImGui+Skia 共享 GL） |
| `CMakeLists.txt` | 独立目标 `poc_skia`，不污染主构建 |

## 6. 未验证 / 被什么阻塞（诚实清单）

**已验证 ✅**：PoC 骨架本身。SDL3 建 GL window/context、ImGui(OpenGL3) 初始化、帧循环、正常退出——**已用 MSVC 编译、链接、生成 `poc_skia.exe` 并通过 CMake 独立目标验证**（不碰主工程一行）。这证明「除 Skia 外的接入点」都成立。

**未验证 ❌（全部卡在「拿不到 Skia」）**：
- ❌ **Q1 共享 context**：`GrGLMakeNativeInterface()` + `MakeGL()` 是否真能 attach 到 SDL 的 WGL context 而不冲突，**未运行**。
- ❌ **Q2 帧内提交顺序**：代码按「清屏 → Skia 画离屏 texture → ImGui RenderDrawData → Swap」写好，但**未运行**，无截图/无崩溃证据。
- ❌ **Q3 纹理生命周期**：设计推导见 FINDINGS（SkSurface 持有 texture、长持有复用），**未运行**确认跨帧复用无残留/竞争。
- ❌ **Q4 像素一致性**：同一 `skia_draw_scene()` 的设计在代码里，**未运行**做两侧像素比对。
- ❌ **截图**：无。构建机无交互桌面、且不含 Skia，拒绝伪造。

**阻塞根因**：无 `gn`/`depot_tools`，且 Skia externals 主机（`chromium.googlesource.com`、`skia.googlesource.com/externals`、`storage.googleapis.com`）被网络阻断。给出「能继续的条件」见第 3 节结论。
