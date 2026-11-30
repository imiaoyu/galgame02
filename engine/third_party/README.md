# 第三方依赖说明

核心层（`gal_core`）**不依赖任何第三方库**，可以直接编译与测试。

编辑器外壳（`GAL_BUILD_APP=ON`）需要：

| 依赖 | 获取方式 | 许可 | 备注 |
| --- | --- | --- | --- |
| Dear ImGui | **必须用 `docking` 分支** | MIT | release tag 不含 DockBuilder；1.93 起 `imgui_internal.cpp` 已并入 `imgui.cpp` |
| SDL3 | Windows 用官方 VC 开发包（`SDL3-devel-*-VC.zip`） | zlib | 窗口、输入、GL 上下文；本仓库已放好本地副本 |
| Skia | **外部预编译产物** | BSD-3 | 见下 |

本地副本目录（已就位，可离线构建）：

```
third_party/imgui/     # docking 分支源码
third_party/sdl3/      # include/SDL3 + lib/x64/SDL3.lib + SDL3.dll
```

CMake 会自动优先使用本地副本，缺失时才回退到 `FetchContent`：

```bash
cmake -S . -B build-app -G Ninja -DGAL_BUILD_APP=ON
```

## 为什么 Skia 不走 FetchContent

Skia 源码构建是分钟级到小时级的事，会把日常迭代拖垮；而且 Skia 没有稳定的官方 CMake 目标，第三方封装版本各异。约定：

- 引擎仓库不 vendored Skia 源码；
- 由 `third_party/skia/` 放置预编译产物（`bin/` + `include/`），CMake 通过 `SKIA_ROOT` 变量指向它；
- 版本升级时只替换该目录，并在 `docs/决策记录.md` 留一行变更说明。

预期目录结构：

```
third_party/skia/
  include/      # Skia 公开头
  bin/          # libskia.lib / libskia_modules.lib 等
```

## 为什么 ImGui 不需要 Skia 后端

审查报告里指出的「ImGui 与 Skia 的 GPU 桥接」风险，这里采用的做法是：

- ImGui 使用**官方 OpenGL3 后端**，由 SDL3 创建 GL 上下文；
- Skia 使用 **Ganesh + OpenGL 后端**，复用同一个 GL 上下文；
- 画布渲染进 FBO 纹理，纹理 ID 作为 `ImTextureID` 交给 `ImGui::Image`。

这样跨层传递的只是一次整数传递，不存在两套渲染后端的帧同步问题，也不需要为 ImGui 编写 Skia 后端。代价是画布与面板必须共享同一个 GL context——这是 PoC V2 必须验证的项。
