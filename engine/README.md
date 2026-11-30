# Galgame 编辑器 · 开发面板 UI 框架

这是 `Galgame引擎技术选型与开发计划.md` 中 §3.8 双层编辑器方案的第一版落地代码：把「面板层 = 成熟控件」这件事从概念变成可编译、可测试的骨架。

## 分层

```
┌─ app 层 ─────────────────────────────────────────────────────┐
│  editor_app  SDL3 + OpenGL 上下文、ImGui 生命周期、主循环        │
├─ ui_imgui 适配层（唯一允许出现 ImGui 类型的地方）───────────────┤
│  DockHost · ThemeManager · Ui 控件包装 · InspectorPanel        │
│  CanvasPanel（RenderCore 纹理 → ImGui::Image）                 │
├─ panel 层（与 UI 框架无关）────────────────────────────────────┤
│  Panel 抽象 · PanelRegistry · DockArea 布局规格                 │
├─ core 层（与 UI 框架无关）─────────────────────────────────────┤
│  CommandBus / Undo / Selection / AppContext / SetFieldCommand │
├─ 共享层（与 UI 框架无关）──────────────────────────────────────┤
│  IR Value · FieldMeta / MetaRegistry · Theme token             │
└──────────────────────────────────────────────────────────────┘
```

**核心约束：`gal_core` 不包含任何 ImGui / SDL3 / Skia 头文件。**
面板只描述「画什么」，适配层决定「怎么画」。这样做的三个直接收益：

1. 核心层可脱离图形栈单独编译与测试（本仓库 `gal_tests` 即 165 条断言，全部通过）。
2. 将来更换 UI 框架（Avalonia / 原生控件）只需替换 `ui_imgui` 一层。
3. 业务代码里不会出现 `ImGuiCol_*` 字面量，主题换肤只需改 token。

## 目录

| 路径 | 内容 |
| --- | --- |
| `include/gal/ir/` | IR 值模型、字段元数据、组件元数据注册表 |
| `include/gal/ui/theme.h` | 语义 token 表（35 个颜色 + 间距/圆角/字体/图标/动效） |
| `include/gal/editor/core/` | 命令总线、撤销、选区、AppContext、字段修改命令 |
| `include/gal/editor/panel/` | 面板抽象与注册表（停靠布局是数据不是行为） |
| `include/gal/editor/ui/` | Inspector 视图模型、表达式求值接口（纯逻辑、可测） |
| `include/gal/editor/ui_imgui/` | ImGui 适配：主题应用、停靠宿主、控件包装、属性面板 |
| `include/gal/editor/app/` | 编辑器外壳 |
| `tests/test_core.cpp` | 核心层测试 |
| `docs/UI框架架构.md` | 本文档的详细版（数据流、扩展点、与方案文档的对应关系） |

## 构建

```bash
# Windows（MSVC + Ninja，无需 vcvars/注册表）：编译核心层并跑测试
tools\build.bat

# 任意平台（需自行指定编译器）
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
./build/gal_tests
```

编辑器外壳（SDL3 + Dear ImGui）默认关闭；`third_party/` 已放好本地依赖副本，联网与否都能构建：

```bash
cmake -S . -B build-app -G Ninja -DGAL_BUILD_APP=ON
cmake --build build-app
./build-app/gal_editor          # 需要 SDL3.dll 在可执行文件同目录
```

已验证：核心层 165 条断言通过；`gal_editor.exe` 编译、链接、启动进入主循环均正常。

> 注意：源码含中文注释，MSVC 必须加 `/utf-8`（已在 `CMakeLists.txt` 全局设置），否则会按系统代码页解析并报出莫名其妙的语法错误。

## 已实现 / 未实现

**已实现且有测试覆盖**

- 主题 token：深浅双预设、JSON 序列化往返、token 名映射、对比度自检（WCAG 相对亮度公式）。
- 命令总线：执行、撤销、重做、连续编辑合并（`merge_key`）、瞬时命令不进历史。
- 字段修改命令：`SetFieldCommand` 记录前后值，支持撤销/重做与合并。
- 选区模型：单选、多选、活动项、变更通知。
- 面板注册表与停靠布局规格。
- Inspector 视图模型：按元数据生成行、条件显隐/启用、多选 mixed 标记、搜索过滤、drawer 解析。
- 表达式求值接口：`SimpleEvaluator` 支持 `==` / `!=` 与真值判断，无法求值时保守返回真。

**尚未实现（属于后续任务）**

- `.irdef` → 元数据的 codegen（当前测试里手写 `ComponentMeta` 模拟产物）。
- 真实文档层：属性面板目前接的是演示内容，`ComponentViewProvider` 是接入点。
- 字体加载与 DPI 重建 font atlas（A4）、图标字体（A5）。
- 领域类型 drawer：资源引用、多语言文本、数组、嵌套结构、曲线。
- 画布真实渲染：当前 `CanvasPanel` 只定义纹理契约，`RenderCore`（Skia）尚未接入。
