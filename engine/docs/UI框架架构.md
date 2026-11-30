# 开发面板 UI 框架架构（v0.1）

本文是 `Galgame引擎技术选型与开发计划.md` §3.8 / §5.1–§5.3 的实现级说明，对应代码在 `engine/`。

## 0. 一句话

**面板只描述「画什么」，适配层决定「怎么画」，核心层连 UI 框架都不认识。**

## 1. 为什么这样切

方案里 §5.1 的 A1（主题 token）、A6（控件包装层）、B2（字段元数据）本质上是同一件事的三面：把「外观」和「数据」从「控件」里抽出来。因此框架的第一原则是**依赖方向单向向下**：

```
app  →  ui_imgui  →  panel  →  core  →  共享层
```

任何一层都不允许反向依赖。`gal_core` 静态库的编译产物里不含 ImGui/SDL3/Skia 任何符号——这不是风格偏好，而是可验证的约束（`gal_tests` 不链接图形栈即可跑完全部断言）。

收益：

- **可测**：Inspector 的显隐逻辑、撤销合并、主题对比度全部有单元测试，不依赖窗口与 GPU。
- **可换**：将来若改用 Avalonia 或原生控件，只需重写 `ui_imgui` 一层，`panel` / `core` / 共享层不动。
- **不脏**：业务代码里不会出现 `ImGuiCol_*` 字面量，也没有 `#RRGGBB`。

## 1.1 当前验证状态

| 验证项 | 结果 |
| --- | --- |
| 核心层单元测试 | 165 条断言全部通过（`gal_tests.exe`） |
| ImGui 适配层编译 | 5 个文件全部通过 MSVC 编译 |
| 编辑器外壳 | `gal_editor.exe` 编译 → 链接 → 启动进入主循环，无报错 |
| 主题对比度自检 | 深浅两套预设均满足 WCAG 4.5:1（运行期与单测双重校验） |

实现过程中被实测推翻的三处（都属于"文档写得对、代码跑不对"）：

1. **颜色解析移位错误**：每轮消耗两个十六进制位却只左移 4 位，主题 JSON 往返会静默损坏颜色。单测抓到。
2. **调色板未达对比度**：初稿 6 处配对未达 4.5:1（白字配 `#3B82F6` 仅 3.68:1）。已逐组核算修正，并把自检写进单测防回归。
3. **ImGui 版本假设错误**：docking 只在 `docking` 分支（release tag 无 DockBuilder）；1.93 起 `imgui_internal.cpp` 并入 `imgui.cpp`；`InputText(std::string*)` 在 `misc/cpp/imgui_stdlib.h`；`ImGuiCol_WindowBorder` / `ImGuiCol_DockingPreview` 在 1.91/1.93 中并不存在。

另有两条工程约束：源码含中文注释时 MSVC 必须加 `/utf-8`；SDL3 的 `SDL_GLContext` 是独立指针类型，与裸 `void*` 之间需要显式转换。

## 2. 模块契约

### 2.1 共享层

| 类型 | 职责 | 关键约束 |
| --- | --- | --- |
| `ir::Value` | IR 运行时值（胖值，支持嵌套容器） | 面板层读写的唯一数据单位 |
| `ir::FieldMeta` | 单字段元数据（类型、标签、分组、范围、条件表达式） | 由 `.irdef` codegen 产出，人不手写 |
| `ir::MetaRegistry` | 组件元数据注册表 | 按 group/order 稳定排序，保证 diff 稳定 |
| `ui::Theme` | 35 个颜色 token + 间距/圆角/字体/图标/动效 | JSON 可持久化，含版本字段 |

### 2.2 core 层

| 类型 | 职责 | 关键约束 |
| --- | --- | --- |
| `core::Command` | 可撤销操作抽象 | `merge_key` + `merge_with` 支撑连续编辑合并 |
| `core::CommandBus` | 执行 / 撤销 / 重做 / 通知 | 唯一允许改动 IR 的入口 |
| `core::SetFieldCommand` | 修改单个字段值 | 记录前后值；拖拽滑块靠合并成一条 undo |
| `core::SelectionModel` | 单选 / 多选 / 活动项 | 面板只读，不直接改 |
| `core::AppContext` | 面板可见的服务集合 | 刻意不含 UI 类型 |

### 2.3 panel 层

| 类型 | 职责 |
| --- | --- |
| `panel::Panel` | 面板抽象：id / 标题 / 挂载 / 绘制 / 选区变化回调 |
| `panel::DockArea` | 停靠布局规格——**数据**，可持久化、可恢复默认布局 |
| `panel::PanelRegistry` | 面板注册表，适配层按它渲染 |

面板基类不含 ImGui 类型，因此新增一个面板不需要碰适配层。

### 2.4 ui 层（纯逻辑）

| 类型 | 职责 |
| --- | --- |
| `ui::ExpressionEvaluator` | 条件表达式求值接口（`visible_if` / `enable_if`） |
| `ui::SimpleEvaluator` | 轻量实现：`true/false`、`==` / `!=`、裸标识符真值 |
| `ui::InspectorModelBuilder` | 由元数据 + 选区快照生成 Inspector 行模型 |

求值失败时**保守返回真**：表达式写错不该让字段凭空消失。真实表达式解释器（引擎侧）实现同一接口后注入即可，编辑器侧无需改动。

### 2.5 ui_imgui 适配层

| 类型 | 职责 |
| --- | --- |
| `ThemeManager` | token → `ImGuiStyle`；唯一写 `ImGuiCol_*` 的地方 |
| `Ui` | 控件包装层，业务面板只调它 |
| `DockHost` | 建 dock 节点树 + 逐帧绘制面板 |
| `InspectorPanel` | 渲染 `InspectorModel`，把编辑转成 `SetFieldCommand` |
| `CanvasPanel` | RenderCore 纹理 → `ImGui::Image`，输入坐标转发 |

## 3. 关键数据流

**改一个字段**：

```
用户拖动滑块
  → InspectorPanel 读 InspectorRow，得到新值
  → dispatch(SetFieldCommand(target, field, newValue))
  → CommandBus 执行并入栈（相同 merge_key 的连续命令合并为一条）
  → 视图模型重算 → 重绘
  → Ctrl+Z：CommandBus 弹栈并调用 undo()，值精确还原
```

**选一个对象**：

```
ProjectTreePanel → SelectionModel.set_single(id)
  → 监听器回调 → InspectorPanel 下一帧向 ComponentViewProvider 索取视图
  → InspectorModelBuilder 生成行（按元数据决定显隐/可用/drawer）
  → InspectorPanel 渲染
```

**换主题**：

```
菜单 → ThemeManager.set_theme(builtin_light())
  → dirty_ = true
  → 下一帧 ThemeManager.apply(dpi_scale) 写回 ImGuiStyle
  → CanvasPanel / RenderCore 从同一份 token 取 node.* / link.* / grid.line
```

面板与画布共享同一份 token，是「视觉统一」的实现方式，而不是两套代码各自维护颜色。

## 4. 扩展点

| 想加什么 | 改哪里 | 是否需要动核心层 |
| --- | --- | --- |
| 新面板 | 继承 `panel::Panel`，注册进 `PanelRegistry` | 否 |
| 新字段类型 | `.irdef` 加类型 → codegen → `FieldMeta` → `resolve_drawer` 加映射 | 否 |
| 新控件外观 | `ThemeManager::apply` 的映射表 / `Ui` 包装层 | 否 |
| 新命令 | 继承 `core::Command` 实现 `execute` / `undo` | 否 |
| 换 UI 框架 | 重写 `ui_imgui` 一层 | 否 |
| 插件注册 drawer | `PropertyDrawerRegistry`（B4，待实现） | 否 |

## 5. 与方案文档的对应关系

| 方案条目 | 代码位置 | 状态 |
| --- | --- | --- |
| A1 主题 token 表 | `ui::Theme` + `src/ui/theme.cpp` | 已实现（含对比度自检） |
| A2 Theme 结构 + 持久化 | `Theme::load_json` / `to_json` | 已实现 |
| A3 token → ImGui 映射 | `ThemeManager::apply` | 已实现 |
| A4 字体管线 | — | 未实现 |
| A5 图标字体 | — | 未实现 |
| A6 控件包装层 | `ui_imgui::Ui` | 骨架已实现 |
| B2 字段元数据模型 | `ir::FieldMeta` / `TypeRef` | 已实现 |
| B3 codegen | — | 未实现（测试中手写元数据模拟产物） |
| B4 drawer 注册表 | `resolve_drawer` 为静态映射 | 部分（注册表待做） |
| B7 Inspector 布局 | `InspectorPanel` | 基础版已实现 |
| B8 命令化编辑 | `SetFieldCommand` + `CommandBus` | 已实现 |
| B9 校验展示 | — | 未实现 |
| V2 画布桥接 | `CanvasPanel` 纹理契约 | 契约已定，RenderCore 未接入 |

## 6. 已知问题与下一步

> 本节列的是架构层面的缺口说明；事项编号与排期统一维护在 **[待办清单与后续计划.md](待办清单与后续计划.md)**。

1. **`.irdef` codegen（B3）没做**：当前元数据在测试里手写。codegen 落地后，示例内容与真实 IR 走同一条路径。
2. **表达式解释器是简化版**：`SimpleEvaluator` 只支持比较与真值判断；共享解释器实现 `ExpressionEvaluator` 接口后直接替换（对应审查报告里 B11 依赖倒置的处理：接口先行，求值器后置）。
3. **画布是空壳**：`CanvasPanel` 只定义了纹理契约与输入转发，Skia `RenderCore` 未接入。V2 需要验证的重点是「ImGui 的 OpenGL3 后端 + Skia Ganesh 共享同一 GL context」的帧内提交顺序与纹理生命周期。
4. **字体与 DPI 未处理**：目前用 ImGui 默认字体，A4 落地后需要按 DPI 重建 font atlas，并让 `ThemeManager::apply` 的字号随缩放变化。
5. **主题对比度检查只覆盖固定配对**：目前校验 11 组前景/背景配对，主题编辑面板（A7）落地后应扩展为「任意自定义组合」。
