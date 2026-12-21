# Galgame Engine · 商业化视觉小说创作引擎

<p align="center">
  <strong>面向创作者的商业级 Galgame（视觉小说 / 互动叙事）创作引擎</strong><br>
  <em>高自由度自定义 · 节点化流程编排 · 可视化编辑 · 所见即所得 · 一键导出玩家版</em>
</p>

<p align="center">
  <a href="https://github.com/imiaoyu/galgame02/actions/workflows/build-test.yml"><img src="https://github.com/imiaoyu/galgame02/actions/workflows/build-test.yml/badge.svg" alt="引擎构建与测试"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-17-blue" alt="C++17">
  <img src="https://img.shields.io/badge/栈-SDL3%20%2B%20Dear%20ImGui%20%2B%20OpenGL-2f6fcc" alt="技术栈">
  <img src="https://img.shields.io/badge/版本-0.1.0-green" alt="版本">
  <img src="https://img.shields.io/badge/平台-Windows%20(MSVC)-0078d4" alt="平台">
  <img src="https://img.shields.io/badge/许可-待定-lightgrey" alt="许可">
</p>

---

## 简介

**Galgame Engine** 是一款自研的、面向创作者的商业化 Galgame（视觉小说 / 互动叙事）创作引擎。目标是让**没装编译环境的作者**也能从零做出一款可发布的 galgame：全程不碰代码、不碰命令行、不手改 JSON——通过节点图编排剧情、可视化设计界面、所见即所得的舞台预览，最后在编辑器内一键导出可独立分发的玩家版。

技术路线上采用 **C++17 + SDL3 + Dear ImGui + OpenGL** 的轻量自绘栈，编辑器与运行时同语言、同进程，共享同一份 IR 数据契约与渲染代码，从而让「预览 = 实机」成为架构副产品。依赖全部以源码/头文件形式随仓库提供，**离线即可构建**，无 Qt 构建负担、无 Skia 授权风险。

> 设计背景与技术选型推演见 [`Galgame引擎技术选型与开发计划.md`](Galgame引擎技术选型与开发计划.md)；关键架构取舍见 [`engine/docs/ADR-001-回归galgame本位.md`](engine/docs/ADR-001-回归galgame本位.md)。

---

## 特性

### 编辑器（`gal_editor`）

| 面板 / 能力 | 说明 |
| --- | --- |
| **节点图** | 剧情节点流程画布：拖拽建连、多选 / 框选、成组折叠、视口裁剪（大量节点帧率不随节点数下降）、搜索定位、批量删除与移动、双击钻入 Action 视图 |
| **剧情编辑器** | 对白 / 选项 / 条件 / 跳转 / 立绘 / 音频 / 等待等 10 种 Action 类型的内联编辑，字段全中文标签、节点下拉引用、失焦提交可撤销 |
| **角色面板** | 角色增删改（可撤销）、删除前引用数提示、对白下拉选取 |
| **资源浏览器** | 资源搜索 / 类型过滤 / 缺失高亮、多选导入（可撤销）、双击写入指令、引用可视化 |
| **校验面板** | 入口 / 引用 / 资源文件 / 空对白 / 选项分支 / 不可达节点 / 未收口检查，点一条即定位到节点 |
| **Inspector** | 元数据驱动的属性编辑、分组 / 搜索过滤、多选 mixed、条件显隐 / 启用 |
| **UI 设计器** | 可视化拖拽 / 缩放手柄 / 锚点 / 对齐 / 四色圆角内边距，编辑**对白、存档、设置、回看、菜单**等界面的数据化布局 |
| **舞台预览** | 选中节点 → 独立 StoryRunner 从该节点恢复 → 与游戏模式共用渲染代码，编辑时即见真实演出 |
| **多场景** | 工程树「场景 → 节点」两级树，新建 / 删除 / 设为入口 / 重命名，`AppContext::active_scene` 贯穿全部面板 |
| **新建工程向导** | 内置「多结局」等创作模板，降低非程序员冷启动门槛 |
| **一键导出** | 菜单 → 导出向导：导出前校验 + 后台线程打包 + 打开产物目录，全程不碰命令行 |

### 运行时 / 播放器（`gal_player`）

- **剧情执行器**：解释执行剧情图、变量作用域、表达式求值（算术 / 布尔 / 优先级 / 内置函数 / 类型诊断）、跨场景子图调用、Call/Return 栈、执行状态可序列化 → 存档天然可得。
- **存档系统**：16 槽位网格 + 自动存档槽（节点切换写入）+ 快速存读（F5/F9）+ 背景缩略图 + 按槽号 / 时间排序 + 工程隔离 + 版本迁移。
- **回看 / 跳过已读 / 自动播放**：500 条上限的 Backlog（H 键）；「跳过已读」只认上次启动前读过的标记（`persisted_`），首周目不会一路跳到底。
- **设置界面**：三通道音量（BGM/SE/VO）、文字速度（CPS）、自动播放间隔、跳过策略，持久化。
- **画廊 / 结局表**：CG 解锁与多结局收集，复玩率来源。
- **演出表现**：立绘 / 背景 crossfade、确定性粒子（下雪 / 下雨，位置是 `f(time, seed)` 的解析函数，存档 / 回放 / 快进时精确复现）、转场、自研 GLSL 后处理滤镜（FBO + 片元着色器，零外部授权）。
- **音频总线**：BGM/SE/VO 三轨混音、交叉淡入淡出、WAV/MP3 解码（`dr_libs`），中文路径安全。

### 工程化

- **独立播放器目标**：`gal_player` 不链接任何编辑器面板，包体小、不泄露剧情结构（节点图 / 校验器 / 工程树都不在包里）。
- **一键导出**：`tools/export_player.py` 按 `dumpbin` 真实依赖解析，Release + `/MT` 静态运行库，双击即玩。
- **资源打包**：`tools/pack_resources.py` 生成 `pak` 归档 + SHA-256 清单 + 增量差分校验。
- **冒烟与截图**：`smoke_player.py` / `smoke_editor.py`（无头验证端到端流程）、`capture_*.py`（像素断言 / 视觉回归）。
- **CI**：GitHub Actions（Windows · MSVC）守护两套单测不回归。

---

## 架构

核心思想：**按 UI 的「渲染密度」分层**，而不是按功能分层。面板层用 Dear ImGui（源码直投、无外部库构建），画布 / 舞台层用同一份运行时渲染代码，经 GPU 纹理桥接显示，从而让「预览 = 实机」成为架构副产品。

```
┌─ 编辑器进程（单进程 / 单窗口 / SDL3 事件循环）─────────────────────┐
│  Dear ImGui 面板层（源码直投，无外部构建）                          │
│    工程树 · 资源浏览器 · Inspector · 剧情编辑器 · 角色 · UI 设计器   │
│    校验面板 · 节点图 · 舞台预览                                     │
│     └─ ImGui::Image(画布纹理) + 输入坐标转发 ─┐                     │
│  画布层（与运行时共用 RenderCore 绘制代码）    │                     │
│    节点流程画布 · 舞台预览 · 演出效果          │                     │
└──────────────────────────────────────────────┼─────────────────────┘
                      IR 变更事件 + Command Bus │
┌─ gal_core 共享库（编辑器与运行时链接同一份）───┼─────────────────────┐
│  IR 数据模型 / 序列化 / 迁移 · 校验器 · 表达式解释器                  │
│  命令总线 / 撤销重做 · 选区 · 场景操作 · 存档 · 回看 · 设置          │
└──────────────────────────────────────────────┼─────────────────────┘
┌─ gal_player 运行时 ──────────────────────────┼─────────────────────┐
│  SDL3（窗口 / 输入 / 音频流 / OpenGL）          │                     │
│  剧情执行器 · UI · 音频总线 · 存档 · 演出效果   │                     │
└──────────────────────────────────────────────────────────────────────┘
```

**关键约束**：`gal_core` 不包含任何 ImGui / SDL3 头文件，可脱离图形栈单独编译与测试；将来更换 UI 框架只需替换 `ui_imgui` 一层。IR 是编辑器与运行时的唯一契约，二者只通过版本化 IR 通信。

> 核心取舍见 [`engine/docs/ADR-001-回归galgame本位.md`](engine/docs/ADR-001-回归galgame本位.md)：**不引入 Skia**（滤镜 / 图层混合 / 像素一致已由自研 2D 合成器 + GLSL 后处理满足），**不做组件树重构**（只做「字段定义收敛成表 + 编译期派生」）。

---

## 目录结构

```
galgame02/
├─ README.md                         # 本文件
├─ Galgame引擎技术选型与开发计划.md   # 技术选型、阶段计划、PoC 清单（决策文档）
├─ 会话技术审查报告.md               # 历次方案的审查与修正记录
├─ .github/workflows/build-test.yml  # CI：Windows MSVC 构建 + 两套单测
└─ engine/                           # 引擎代码（仓库主体）
   ├─ CMakeLists.txt                 # gal_core / gal_editor / gal_player / 测试 四个目标
   ├─ include/gal/                   # 公开头文件（分层：ir / editor / game / ui / ui_imgui / util）
   ├─ src/                           # 实现（editor / game / ir / player / ui / ui_imgui / core）
   ├─ tests/                         # test_core.cpp + test_engine.cpp（两套断言）
   ├─ tools/                         # 构建 / 导出 / 冒烟 / 截图 / 打包 脚本
   ├─ docs/                          # 架构、审查、待办、发布就绪等设计文档
   ├─ poc/                           # 技术验证（文本、粒子、滤镜、IR codegen spike 等）
   ├─ assets/                        # 示例素材（背景 / 立绘 / BGM）
   ├─ resources/                     # 应用图标与版本资源（.ico / .rc.in）
   └─ third_party/                   # 本地依赖：SDL3 · Dear ImGui · stb · dr_libs（离线可构建）
```

---

## 环境要求

- **平台**：Windows（MSVC 开发环境）为主要目标；`gal_core` 与测试为纯标准 C++，可跨平台。
- **编译器**：MSVC（Visual Studio 18 / 2026 或更新）＋ CMake ≥ 3.20 ＋ Ninja（或 VS 生成器）。
- **依赖**：无需联网拉取——SDL3 / Dear ImGui / stb / dr_libs 已作为源码提交在 `engine/third_party/`。

> 源码含中文注释，MSVC 必须显式加 `/utf-8`（已在 `CMakeLists.txt` 全局设置），否则会按系统代码页解析并报出莫名其妙的语法错误。

---

## 快速开始

```bash
cd engine

# 1. 核心层 + 两套单测（无第三方依赖，可独立构建，推荐先跑这个）
tools\build.bat                      # Windows：直接编 gal_core + gal_tests + gal_engine_tests
#   或跨平台：
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
./build/gal_tests
./build/gal_engine_tests

# 2. 编辑器 + 播放器（SDL3 + Dear ImGui，默认关闭，需显式打开）
cmake -S . -B build-app -G Ninja -DGAL_BUILD_APP=ON
cmake --build build-app
./build-app/gal_editor              # 打开编辑器（SDL3.dll 由构建自动复制到 exe 同目录）

# 3. Release 玩家版（静态运行库，可直接分发）
cmake -S . -B build-release -G Ninja -DGAL_BUILD_APP=ON -DGAL_BUILD_TESTS=OFF \
      -DCMAKE_BUILD_TYPE=Release -DGAL_STATIC_RUNTIME=ON
cmake --build build-release --target gal_player
```

> 若使用 VS 生成器（非 Ninja），`rc.exe` / `mt.exe` 由 VS 自动定位，无需手动指定 SDK 路径（见 `.github/workflows/build-test.yml`）。

---

## 使用方法

### 创作流程（从零到发布）

```
新建工程向导（选模板） → 导入素材（资源面板） → 节点图写剧本（拖拽建连）
→ 剧情编辑器写对白 / 分支 → 角色面板 / UI 设计器定制 → F5 舞台预览
→ 保存工程 → 菜单「导出玩家版」→ 得到 dist/<作品>/ 可独立分发的 exe
```

### 播放器命令行

```bash
gal_player.exe                              # 读取同目录 project.gal.json
gal_player.exe my_story.gal.json            # 指定工程文件
gal_player.exe --project a.json             # 显式参数
gal_player.exe --dump-project out.json      # 写出内置示例工程
gal_player.exe --dump-template out.json     # 写出「多结局」模板工程
gal_player.exe --scene main --goto node_01  # 跳转到指定场景 / 节点（验证用）
gal_player.exe --no-title                   # 跳过标题门直接进游戏（无头冒烟）
gal_player.exe --screenshot out.png --screenshot-warmup 1.5
                                            # 进游戏渲染一帧存 PNG 即退出（CI 视觉冒烟）
```

### 一键导出玩家版

```bash
python tools/export_player.py                      # 按 build-app 打包到 dist/<作品名>/
python tools/export_player.py --build-dir build-release   # 用 Release + /MT 产物
python tools/export_player.py --project my.gal.json --no-assets   # 只验证 exe，跳过资源复制
```

产物目录结构（`gal_player` 约 1.29 MB，Release + `/MT`，依赖仅 SDL3.dll 与系统库）：

```
dist/樱花下的约定/
    ├─ 樱花下的约定.exe    # 播放器（不带编辑器，不泄露剧情结构）
    ├─ assets/             # 素材（背景 / 立绘 / BGM）
    ├─ project.gal.json    # 工程数据
    ├─ SDL3.dll            # 动态库，必须随包
    └─ 玩法说明.txt
```

---

## 测试

两套自动化断言，均不依赖图形栈、可独立运行：

| 套件 | 目标 | 现状 |
| --- | --- | --- |
| `gal_tests` | 核心层（IR / 主题 token / 命令总线 / 撤销 / 选区 / Inspector 模型 / 校验 / 表达式 / 场景操作） | **1377 项断言，0 失败** |
| `gal_engine_tests` | 引擎闭环（资源路径 / 存档 / 回看 / 粒子复现 / 节点引用 / 性能基线） | **1035 项断言，0 失败** |

```bash
cd engine/build && ctest -C Debug --output-on-failure   # 或直接跑两个 exe
```

**性能基线**（`gal_engine_tests` 内置，D-05）：10k 节点图拷贝 114.8 ms / 查找 131.9 ms / `to_json` 1710.9 ms / `from_json` 1414.7 ms；1000 行文本 trim+hash 2.9 ms。

---

## CI

`.github/workflows/build-test.yml`：推送到 `main` / `master`、所有 PR、手动触发时，在 `windows-latest` 上用 MSVC（VS 生成器）构建 `gal_tests` + `gal_engine_tests` 并以 `ctest` 运行，守护两套断言不回归。`third_party` 已随仓库提交，checkout 即自包含，仅做缓存加速。

---

## 当前进展与边界

**版本 0.1.0 · 可运行 / 可测试 / 可编辑 / 可演出 / 可导出**，但未达可商用制作的完整度。已完成「可玩闭环」（导出玩家版、Action 级撤销、回看 / 跳过 / 设置、16 槽存档补全）与「公开发布就绪」清单中的大部分 P0 项。

**诚实边界**（详见 [`engine/docs/待办清单与后续计划.md`](engine/docs/待办清单与后续计划.md)）：

- **尚未实现**：本地化面板、发布面板、时间轴 / 演出编排视图、竖排真实排版（Ruby / JIS 禁则）、Live2D / 骨骼动画接入、动画曲线编辑器、调试器（断点 / 单步 / 变量监视）、脚本层（DSL / QuickJS / Lua 选型）、插件 SDK。
- **架构取舍**：不引入 Skia（ADR-001），滤镜按演出需求以自研 GLSL 后处理按需添加；不做组件树重构，只做「字段定义收敛成表 + 编译期派生」（`poc/ir_codegen_spike/` 已实证可行）。
- **平台**：当前 CI 与打包面向 Windows；`gal_core` 为纯 C++ 可移植，SDL3 / ImGui 后端本身跨平台，Web / 移动分发留作独立分支。

---

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [`Galgame引擎技术选型与开发计划.md`](Galgame引擎技术选型与开发计划.md) | 技术选型、市场研判、阶段 0–4 计划、PoC 清单与量化验收 |
| [`engine/docs/ADR-001-回归galgame本位.md`](engine/docs/ADR-001-回归galgame本位.md) | 核心架构取舍：不引入 Skia、不做组件树重构 |
| [`engine/docs/待办清单与后续计划.md`](engine/docs/待办清单与后续计划.md) | 编号待办总表（A–G）、优先级与批次排期（**事实来源**） |
| [`engine/docs/批次1-可玩闭环.md`](engine/docs/批次1-可玩闭环.md) | 导出玩家版 / Action 撤销 / 回看跳过 / 存档补全 |
| [`engine/docs/公开发布就绪清单.md`](engine/docs/公开发布就绪清单.md) | 发布验收关：包体可分发 / 端到端可玩 / 创作流程无断点 |
| [`engine/docs/UI框架架构.md`](engine/docs/UI框架架构.md) | 面板层 / 适配层 / 核心层分层与数据流 |
| [`engine/docs/UI可视化定制.md`](engine/docs/UI可视化定制.md) | 「UI 可自定义、全部可视化」承诺的落地拆解 |
| [`engine/docs/游戏UI优化.md`](engine/docs/游戏UI优化.md) | 玩家侧界面 / HUD 功能栏优化 |
| [`engine/docs/面板UI审查.md`](engine/docs/面板UI审查.md) | 面板 bug 审计与修复记录 |
| [`engine/docs/审查与修复报告.md`](engine/docs/审查与修复报告.md) | 代码审查发现与修复 |
| [`engine/README.md`](engine/README.md) | 旧版开发骨架说明（UI 框架分层，供参考） |

---

## 贡献

项目处于早期开发阶段，欢迎以 Issue / PR 形式参与。提交前请确保：

1. `gal_tests` 与 `gal_engine_tests` 全绿（`tools\build.bat` 或 `ctest`）。
2. 涉及 UI / 演出改动时，附带 `tools/capture_*.py` 截图作为视觉证据。
3. 新增功能请在 [`engine/docs/待办清单与后续计划.md`](engine/docs/待办清单与后续计划.md) 中登记或更新对应 ID 的状态。

---

## 许可

引擎本体**许可暂未确定**（待定）；第三方依赖各自遵循其原始许可（SDL3：zlib / 商业友好；Dear ImGui：MIT；stb / dr_libs：公共领域 / MIT 类）。
