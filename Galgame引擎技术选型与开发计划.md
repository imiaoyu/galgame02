# 商业化 Galgame 引擎：技术选型与开发计划

> 目标产品：面向开发者的商业级 Galgame（视觉小说 / 互动叙事）创作引擎
> 核心特色：高自由度自定义 · 组件化架构 · 可视化编辑 · 节点化流程编排 · 降低代码门槛
> 文档版本：v1.0 ｜ 制定日期：2026-11-25

---

## 一、结论先行（TL;DR）

**当前主线（C++ 原生栈，2026-11-25 起）**

| 决策项 | 推荐结论 | 一句话理由 |
| --- | --- | --- |
| 主语言 | **C++17/20** | 编辑器与运行时同语言同进程，IR 即结构体，调试无缝、WYSIWYG 天然成立 |
| 编辑器 | **SDL3 + Dear ImGui + Skia**（分层：面板层 ImGui / 画布层 Skia 自绘） | 免去 Qt 的构建负担与许可成本；ImGui 源码直投，画布层直接复用运行时 `RenderCore` |
| 运行时 | **SDL3 + Skia + 自研内核** | 与编辑器共用 `RenderCore` / `TextEngine`，预览即实机 |
| 数据契约 | **自定义版本化 IR + `.irdef` 元数据 codegen** | 编辑器与运行时的唯一真相源，也是插件生态与版本迁移的基石 |
| 节点编排 | **Skia 自绘画布 + 自研节点语义层** | 不被第三方节点库绑架，语义层（执行/数据/条件）自己定义 |
| 脚本扩展 | **内置 DSL + 沙箱脚本 + 原生插件三层** | Low-code 与高自由度兼得 |
| 分发授权 | 编辑器免费社区版 + Pro 订阅/买断 + 运行时分成 | 先做生态规模，再靠 Pro 功能与商业授权变现 |

**Web 发行分支（可选，暂未启用）**：若后续需要"网页即点即玩"，保留 TypeScript + Pixi.js 运行时，与原生编辑器共用同一份 IR。

> **路线变更说明**：最初结论为「TypeScript 全栈（React + Electron + Pixi.js）」，用户明确否决网页套壳感后转向原生栈；Qt 6 Widgets 因构建链过重被排除，最终落到 ImGui + Skia 的轻量自绘方案。第一版框架代码已在 `engine/` 落地（详见 §5.4）。

**不推荐**：直接基于 Ren'Py / Godot / Unity 二次封装作为商业引擎售卖。它们是优秀的成品工具，但其数据模型、许可证与路线图不受你控制，难以支撑"组件化 + 节点化 + 高自由度"的产品承诺（详见 §2.3）。

---

## 二、市场与技术现状研判

### 2.1 竞品格局（2026 年）

| 工具 | 模式 | 语言/技术 | 优势 | 短板（我们的机会窗口） |
| --- | --- | --- | --- | --- |
| Ren'Py 8.5.2 | 开源免费（MPL 系）/ 可商用 | Python DSL | 工业标准、8000+ 作品、全平台 | 脚本驱动、无节点可视化、组件化弱、UI 深度定制门槛高 |
| TyranoBuilder | 商业买断 | HTML5/JS | 拖拽易上手、零代码 | 自由度低，复杂项目天花板明显，难以做重度定制 |
| Visual Novel Maker | 商业买断 | 可视化 + 脚本 | RPG Maker 系工作流 | 生态封闭、定价高、现代化程度一般 |
| Naninovel | Unity 插件 | C# | 借 Unity 生态、跨品类 | 不是独立引擎，强绑定 Unity 与授权，非开发者门槛高 |
| WebGAL | 开源（MPL-2.0）/ 可商用 | TypeScript + React + Pixi.js | 中文社区、Web 优先、现代栈 | 编辑器与引擎分仓、生态小、节点编排与组件化缺失 |
| Godot 4.6 + Dialogic 2 | 开源（MIT） | GDScript / C# | 免费、2D 强、Dialogic 叙事插件 | 非专为 Galgame 设计，C# 不支持 Web，叙事组件需大量自建 |

**市场空白**：介于"Ren'Py 的自由度"与"TyranoBuilder 的低门槛"之间，且具备**现代节点化流程编排 + 真正组件化架构**的独立商业引擎，仍无人占据。这正是本项目的定位。

### 2.2 关键趋势

- **叙事游戏与玩法融合**：GAL 正在与 Roguelike、模拟经营、AI 对话融合（如《Slay the Princess》），引擎必须支持"剧情图 + 玩法系统"双范式。
- **AI 辅助创作**：多语言翻译、对白生成、立绘处理进入生产管线，引擎应预留 AI 服务端接口而非内绑模型。
- **Web 成为重要分发渠道**：即点即玩、微信小游戏、网页嵌入对 GAL 获客价值高。
- **零代码 / Low-code 成为主流预期**：可视化不是加分项而是入场券。

### 2.3 为何不自研通用引擎（或从 Ren'Py/Godot 套壳）

- 自研 3D/通用渲染是 3–5 年、数十人规模工程，超出商业 GAL 引擎的投入产出比。
- 基于开源引擎套壳：数据格式、序列化、版本升级受上游制约；无法承诺"组件即插即用"与稳定 SDK；商业化授权存在法律风险。
- **正确姿势**：只自研"叙事领域层 + 编辑器 + 数据契约"，渲染/音频等通用能力选成熟库封装。

---

## 三、技术选型与理由

### 3.1 主方案：TypeScript 全栈统一（推荐）

```
┌──────────────────────── 单一 monorepo（pnpm workspace） ────────────────────────┐
│  @engine/core    IR 类型 · Schema · 序列化 · 表达式求值 · 校验 · 节点语义定义       │
│  @engine/editor  编辑器（React + Electron/Tauri + React Flow + Monaco）           │
│  @engine/runtime 运行时内核（Pixi.js v8）+ 多宿主适配层                            │
│  @engine/pipeline 资源导入/转换/打包/增量构建（Node.js + Rust 原生插件可选）        │
│  @engine/sdk     插件 API · 类型声明 · 调试协议 · CLI                             │
└──────────────────────────────────────────────────────────────────────────────────┘
```

**配套技术栈清单**

| 层次 | 技术 | 版本基线 | 选型理由 |
| --- | --- | --- | --- |
| 语言 | TypeScript + strict 模式 | TS 5.x | 编译期类型安全；编辑器与运行时共享类型定义，IR 变更即时暴露全链路问题 |
| 包管理/构建 | pnpm workspace + Turborepo + Vite | — | monorepo 增量构建与缓存，编辑器/运行时独立产物 |
| 编辑器 UI | React 18 + Radix UI + Tailwind | React 18 | 组件生态最成熟；Inspector、面板系统、主题切换定制成本低 |
| 编辑器宿主 | Electron（主）/ Tauri 2（备选） | — | Electron 文件系统/原生菜单/调试工具链最完整；Tauri 体积与内存更优但 Rust 桥接增加成本 |
| 节点画布 | React Flow（xyflow） | v12 | 画布交互（缩放/连线/框选/小地图/撤销）开箱即用；节点语义层自研 |
| 状态管理 | Zustand + Immer（Patch 记录） | — | 天然支持命令模式与撤销重做，适合编辑器高频状态变更 |
| 代码编辑 | Monaco Editor + 自研 LSP | — | 为内置 DSL 提供补全/诊断/跳转，服务高阶用户 |
| 运行时渲染 | Pixi.js v8（WebGL/WebGPU） | v8 | GPU 批处理、滤镜、Spine/Live2D 生态；中文 GAL 场景已被 WebGAL 验证 |
| 文本排版 | 自研 TextEngine（基于 Canvas/Pixi Text） | — | 逐字机、Ruby 注音、竖排、CJK 换行、多语言回退、姓名框联动 |
| 音频 | Web Audio API 自研 AudioBus + howler 兜底 | — | BGM/BGS/SE/VO 分轨、交叉淡入淡出、语音预载与口型同步 |
| 视频/演出 | HTMLVideoElement + WebCodecs + FFmpeg.wasm（转码端） | — | OP/插入影像、透明视频、低延迟 seek |
| 数据格式 | IR=JSON（工程态）/ MessagePack（发布态）+ JSON Schema | — | 工程态 Git 友好可 diff；发布态紧凑加载快；Schema 驱动 Inspector 与校验 |
| 表达式/脚本 | 自研安全表达式解释器 + QuickJS 沙箱 | — | 条件分支/变量运算不引入任意代码执行；复杂逻辑走插件 |
| 存档 | MessagePack 快照 + IndexedDB/文件系统 + 云同步接口 | — | 版本化 schema + 迁移器，保证老存档可用 |
| 测试 | Vitest + Playwright（编辑器 E2E）+ 自研剧情图静态分析器 | — | 覆盖 IR 校验、运行时快照、编辑器关键路径 |
| CI/CD | GitHub Actions + 自研 CLI 打包发布 | — | 多平台产物、自动签名、更新分发 |

### 3.2 为什么选 TypeScript 而不是 C# / Avalonia

C# + Avalonia 11.3/12 是**优秀的备选方案**（Skia 统一渲染、WPF 风格 XAML、强类型、Rider 工具链好、MIT 许可、可 Native AOT），但在本项目语境下不占优：

| 维度 | TypeScript 全栈 | C# + Avalonia |
| --- | --- | --- |
| 编辑器 ↔ 运行时共享代码 | **天然共享同一 IR/节点定义/校验器** | 需分别实现或用共享 .NET 库，Web 运行时要用 Blazor/WASM，割裂 |
| 节点编辑器生态 | React Flow / Rete.js 成熟 | 需自建或采用商业控件（MindFusion 等） |
| Web 分发 | **一等公民** | WASM 体积与体验仍是短板 |
| CJK 文本/Ruby/竖排 | **Web 排版能力直接复用** | 需自研文本引擎，成本高 |
| IP 保护 | 较弱（可用 WASM + 混淆 + 授权服务缓解） | **强**（编译后难逆向、可 Native AOT） |
| 人才与成本 | 池子大、成本低 | .NET 桌面人才较少、成本较高 |

**结论**：若团队本身是强 C# 背景且只面向 Windows 桌面重度 GAL，可选 C# 方案；若要做 Web+桌面+移动、重视节点编排与生态扩展，**TypeScript 全栈明显更优**。

### 3.3 备选路线（仅在特定条件下考虑）

- **Godot 4.6 + Dialogic 2**：适合 3 个月内做 PoC 验证玩法，不适合作为商业引擎底座（受上游版本与数据格式制约）。
- **Unity + Naninovel**：适合已有 Unity 团队的单个游戏项目，不是引擎产品路线。

### 3.4 三条不可动摇的技术原则

1. **IR 是唯一契约**：编辑器不直接生成运行时代码，运行时不理解编辑器 UI。二者只通过版本化 IR 通信。
2. **节点语义自研，画布用库**：React Flow 只负责"画"，执行语义、类型系统、序列化全部在我们自己的 `@engine/core`。
3. **渐进式复杂度**：Low-code 用户拖节点即可完成 90% 需求；高阶用户可下沉到 DSL、Lua、原生插件三层，无需换引擎。

### 3.5 桌面原生技术栈对比（若否决网页栈）

若不接受 Electron 的内存占用、套壳感与视觉不一致，以下是完整的可选栈。注意一个关键事实：**"编辑器"与"运行时"可以选不同技术栈——IR 解耦正是为此设计的**。

| 方案 | 语言 | 原生质感 | 开发效率 | 性能/体积 | 节点图生态 | Web 分发 | IP 保护 | 最大代价 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **C# + Avalonia 11.x** | C# | ★★★★ | ★★★★ | ★★★★ | ★★★ | ★★ | ★★★★ | CJK 文本/Ruby/竖排需自研 |
| **C++ + Qt 6** | C++ | ★★★★★ | ★★ | ★★★★★ | ★★★★ | ★★ | ★★★★★ | C++ 开发效率与团队门槛；商业许可费 |
| **C++ + Dear ImGui** | C++ | ★★★（工具感强） | ★★★ | ★★★★★ | ★★（ImNodes） | ★ | ★★★★★ | 外观偏引擎内部工具，面创作者需大量 styling |
| **Rust + egui / iced** | Rust | ★★★ | ★★ | ★★★★★ | ★★（egui-snarl） | ★★ | ★★★★★ | GUI 生态年轻，控件与代码编辑器几乎要自建 |
| **Kotlin + Compose Multiplatform** | Kotlin | ★★★★ | ★★★★ | ★★★ | ★★ | ★★★ | ★★★ | JVM 内存与启动；节点/代码编辑组件少 |
| **Dart + Flutter Desktop** | Dart | ★★★★★ | ★★★★ | ★★★ | ★★ | ★★★★ | ★★ | 游戏运行时能力弱，需另做渲染内核 |
| TS + React + Tauri | TS | ★★（仍是 DOM） | ★★★★★ | ★★★★ | ★★★★★ | ★★★★★ | ★ | 本质仍是网页渲染，不解决"网页感" |

**逐方案要点**

- **C# + Avalonia 11.x**（原生路线首选）：Skia 自绘、Win/mac/Linux 像素一致、WPF 风格 XAML、Rider 设计器支持、MIT 许可、31k+ GitHub stars、有商业支持。节点图可用 NodeNetwork 或 MindFusion Diagramming（商业控件），也可基于 Skia canvas 自研。运行时配 SkiaSharp 或 MonoGame/SDL2。适合 C# 团队与桌面优先场景。
- **C++ + Qt 6**（极致原生）：Graphics View 框架天然适合节点编辑器；Widgets（稳）或 QML（声明式动画）；性能与体积天花板最高，商业授权清晰（LGPL 或商业许可，费用需评估）。代价是开发效率、内存安全与团队门槛。
- **C++ + Dear ImGui**：Uni/UE/Godot 内部工具同类方案，Immediate Mode 可与运行时同进程、所见即所得、迭代极快；但视觉是"专业工具"而非"精美商业软件"，若目标用户是创作者而非程序员需慎用。
- **Rust + egui/iced**：内存安全、体积小、性能强；但控件生态年轻，Monaco 级代码编辑与复杂面板几乎从零造，瓶颈在编辑器开发效率。
- **Kotlin + Compose Multiplatform**：声明式现代 UI、Skia 自绘、JetBrains 工具链一流、可共享到 Android；JVM 内存与节点/代码编辑组件生态是短板。
- **Dart + Flutter**：UI 美观与一致性最好、热重载体验佳、跨桌面/移动/Web；但游戏渲染需另配 Flame 或自研，节点编排组件缺乏。

**修正推荐（按优先级）**

1. **编辑器用 C# + Avalonia，运行时保留 TypeScript + Pixi.js**：质感与生态兼得，IR 是清晰边界；代价是两套技术栈与双份构建链，但团队可按技能分工（C# 做工具、TS 做运行时）。
2. **只做桌面、放弃 Web**：C# + Avalonia 或 C++ + Qt 端到端统一（运行时也用原生 SkiaSharp/SDL2），架构最简单、性能最好、IP 保护最强。
3. **面向开发者/技术向工具、要极致迭代**：C++ + Dear ImGui 编辑器 + C++ 运行时，同进程调试体验无敌。
4. **仍保留 TS 的唯一理由**：团队全是 Web 背景、Web 是主战场、且愿意投入大量定制把 Electron 做得不像网页（可行，但成本高）。

> **后续更新（用户否决 Qt 构建负担）**：第 2 条中的 C++ + Qt 已从最终方案中移除。若走 C++ 原生路线，面板层改用 Dear ImGui（源码直投、无外部库构建），配合 SDL3 + Skia 形成"轻量自绘"栈；详细架构见 §3.8。

### 3.6 优秀引擎实际怎么选语言（参考案例）

抛开理论，看成功工具的真实选择，能发现一个规律：**语言选择取决于"编辑器的画布是什么"和"生态是否可借用"，而非单纯的语言偏好。**

| 产品 | 语言/框架 | 关键决策与启示 |
| --- | --- | --- |
| **Godot 4.x** | 编辑器 C++ + **自研 UI 工具包**（Control 节点，OpenGL ES/Vulkan 渲染） | 官方明确拒绝 GTK/Qt/wxWidgets：为了跨 GPU 一致渲染 + 规避 LGPL 许可 + 编辑器"吃自己的狗粮"。启示：自研 UI 成本极高但完全可控，适合有长期投入的引擎团队 |
| **Unreal Engine** | C++ + **Slate** 自研 UI + 蓝图节点系统 | 编辑器与运行时同语言、同进程；节点系统成为核心卖点。启示：自研 UI 框架是"引擎级"投入 |
| **Unity** | 运行时 C++；编辑器 C# + UIElements（UXML/USS 类 Web 声明式） | 连 Unity 都选了"类 Web 的声明式 UI"来做编辑器，只是不跑在浏览器里。启示：声明式 UI 思路是对的，"网页感"是渲染与细节问题，不是声明式本身的问题 |
| **RPG Maker MZ/MV** | **JavaScript + Pixi.js + NW.js（Chromium 壳）**，数据为 JSON | 商业上极成功，Steam 大量作品，OMORI 上主机。启示：**网页栈做商业 GAL 类工具已被验证**；其短板是性能天花板与"默认皮肤"同质化 |
| **TyranoBuilder / WebGAL** | HTML5/JS、TypeScript + React + Pixi.js | 同生态验证，WebGAL 更有中文社区与 MPL-2.0 商用许可 |
| **Figma** | **C++ → WebAssembly 渲染内核** + React/TS 外壳 + WebGL/WebGPU | 混合架构典范：重画布用 C++/WASM 跑 GPU，外围 UI 用 React。启示：**"编辑器画布"与"面板 UI"可以分开选技术**——这正是我们 IR 解耦思路的延伸 |
| **Google Earth Web / Pyodide** | C++ / CPython → WebAssembly | 原生引擎编译到 Web 的成熟路线，可兼顾性能与分发 |
| **Blender / Aseprite** | C / C++ + 自绘 UI | 极致可控与性能，代价是巨大的 UI 基础设施投入 |
| **Krita / OBS / DaVinci Resolve** | C++ + Qt | 成熟的"专业创作软件"路线，Qt 是工业标准，许可需评估 |
| **FL Studio** | C++（含 Delphi 历史） + 自绘 UI | 音频工作站同样选择了自绘以保证视觉一致与响应 |
| **JUCE（音频软件/插件标准）** | C++ + GUI/DSP 一体框架 | 若本项目音频权重极高（音乐节奏 GAL），JUCE 值得评估；GPL/商业双许可 |
| **JetBrains IDE** | Java/Kotlin + 自研 Single File UI 组件 | 证明 JVM 也能做顶级桌面工具，但内存占用是长期吐槽点 |

**从案例中提炼的三条决策原则**

1. **先看"画布"，再看语言**：节点图、舞台预览这类高密度画布，要么用 GPU 自绘（Godot/Unreal/Figma），要么用成熟 2D 库（Pixi.js 之于 RPG Maker/WebGAL）。这是比"用哪个 UI 框架"更高优先级的决策。
2. **编辑器与运行时可以异构**：Figma（C++ WASM + React）、Unity（C++ 运行时 + C# 编辑器）都是证明。我们的 IR 解耦让这件事成本可控。
3. **许可与可控性是长期变量**：Godot 自研 UI 的三大理由之一就是绕开 LGPL；Qt 与 JUCE 的商业许可要在立项时算清楚，不要等到发行时才发现。

**新增可选语言（承接 §3.5，之前未列出）**

- **C++ 自研 UI 工具包（Godot/Slate 模式）**：性能与一致性天花板，无第三方许可约束；但 UI 基础设施（文本布局、IME、无障碍、主题）要自建，属于引擎级投入，仅适合 10 人以上长期团队。
- **C++ + JUCE**：音频与 GUI 一体，若引擎主打音乐/节奏玩法可考虑；GPL/商业双许可需评估。
- **C++ + wxWidgets**：使用系统原生控件，观感最"本地"，许可宽松；但架构较旧，复杂画布与动画能力弱于 Qt。
- **C / C++ + SDL3/Skia 自绘**：Blender/Aseprite 同类极简路线，依赖少、启动快；所有控件自建。
- **Java/Kotlin + JetBrains 式自研组件**：适合 JVM 团队，桌面工具成熟度有证明；内存占用与启动时间需接受。
- **C++ → WebAssembly 内核 + 原生/任意 UI 外壳（Figma 模式）**：把重计算/渲染内核用 C++ 写成 WASM，桌面用任意 UI 壳、Web 直接复用；兼顾性能与分发，但工程复杂度最高。
- **Zig / Odin 等新兴系统语言**：目前 UI 生态不足以支撑复杂编辑器，不建议作为主力语言（可考虑用于管线中的高性能转换工具）。

### 3.7 专题评估：C / C++ + SDL3 + Skia 自绘

针对"SDL3 + Skia 自绘"这一具体方案，给出独立评估（2026-11 现状）。

**先纠正一个前提**：SDL3 不是 UI 框架，它提供窗口、输入、手柄、音频流、GPU API、原生文件对话框、存储 API；Skia 是 2D 图形库（Ganesh/Graphite 后端，GPU + 软件回退）。二者组合 = **所有控件（树、属性网格、停靠面板、文本输入框、菜单）都要自己画**。SDL 3.4.x 已稳定（2025-01 首发，2026 稳定版 3.4.x），zlib + BSD 许可，商业友好无授权费——这是相对 Qt/JUCE 的实质优势。

**文本能力的关键事实**：Skia 的 `SkParagraph` + `SkShaper` 基于 HarfBuzz/ICU，自带多语言 shaping、Bidi、断行、字体回退。但**竖排（縦書き）与 Ruby 注音需要自己实现布局层**（SkParagraph 的 ParagraphStyle 支持文本方向，但日式竖排的标点旋转、Ruby 对齐、行间禁则仍需自研）。这正是 Galgame 文本引擎的核心需求，因此"Skia 解决了文本问题"是误解——它解决的是底层 shaping，上层排版仍属 self-build 范围。

**优势（真实存在）**
1. 编辑器与运行时**同语言同进程**（Godot/Unreal/Aseprite 模式）：IR 就是 C++ 结构体，所见即所得无需跨语言桥，调试体验无缝。
2. 性能与内存可控、启动快、二进制小；许可零成本（zlib + BSD）。
3. 单一技术栈覆盖编辑器、运行时、资源管线、插件 SDK，团队技能集中。
4. SDL3 的音频流与 GPU API 对 Galgame 的 VO/BGM 混音与 2D 演出足够用，且可直连 Live2D/Spine/FFmpeg 的 C++ 生态。

**代价（不可低估）**
1. **UI 基础设施是自研的最大头**：停靠面板布局、属性网格、TreeView、代码编辑器（ Monaco 级）、拖拽、撤销栈、无障碍、多显示器 DPI、输入法（IME）——在 React/Avalonia/Qt 里是现成的。这是"把 UI 框架当产品做"的投入。
2. 与 Godot 自研 UI 的差距在于投入规模：Godot 是十年以上、十人级团队；商业引擎初创照搬需评估 12–18 个月的 UI 底层建设期。
3. 竖排/Ruby 仍需自研文本排版层（见上）。
4. C++ 人才成本与迭代速度（编译、调试）低于托管语言。

**我的判断（分场景）**

| 场景 | 判断 |
| --- | --- |
| 只做桌面、团队 C++ 强、愿意长期投入 | **可行且上限最高**，Godot/Aseprite 已证明；把它当引擎级投入而非"换个库" |
| 需要 Web/移动分发 | 不推荐：SDL3 有 Emscripten 支持但 Skia WASM 体积大，Web 体验不如原生 JS 栈 |
| 12 个月内要出可商用编辑器 | **不推荐**：UI 基础设施会吃掉大部分工期 |
| 仅运行时用 SDL3 + Skia，编辑器另选 | **最务实**：运行时性能/许可/生态优势全拿，编辑器用 Avalonia（混合栈）或 Dear ImGui（全 C++ 轻量自绘）；Qt 构建负担过重，已排除 |

**若采纳的落地建议**：采用"双层编辑器"——画布类 UI（节点图、舞台预览）用 Skia 自绘（这是自绘最划算的部分，且与运行时共用渲染代码），面板类 UI（工程树、Inspector、对白表格）用 Dear ImGui（源码直投、无外部库构建）；文本引擎作为独立自研模块，PoC 阶段必须验证竖排 + Ruby + 逐字机。具体分工与里程碑见 §3.8 与 §5 阶段 0 的 PoC 清单。

### 3.8 双层编辑器详细架构（SDL3 + Skia + Dear ImGui 采纳版）

核心思想：**按 UI 的"渲染密度"分层**，而不是按功能分层。面板层不再引入 Qt 6 Widgets——其源码构建链（Qt Base + 各模块 + moc/uic/rcc 生成器 + 平台插件）对 10 人以下团队是显著负担，许可也需长期评估；本项目用 **Dear ImGui** 取而代之。

- **面板层（低密度、控件密集）**：**Dear ImGui**（docking 已合入 master，1.90+）。仅数个 `.cpp` 源码直接加入工程，无需任何外部库构建。工程树、资源浏览器、Inspector（Schema 自动生成）、对白表格、本地化列、菜单、停靠布局、设置全部由 ImGui 绘制；加载 CJK 字体（Noto Sans CJK）并做主题层，避免默认"调试工具"观感。
- **画布层（高密度、像素密集）**：Skia 自绘。节点流程画布、舞台/立绘预览、演出时间轴、特效调试视图——这些需要 GPU 批处理、自由缩放平移、与运行时像素一致。此层直接复用运行时的 `RenderCore`，是"所见即所得"的技术保证。
- **桥接（关键简化）**：不再使用原生子窗口嵌入。`RenderCore` 把画布渲染到 GPU 纹理 / offscreen surface，ImGui 用 `ImGui::Image` 显示；鼠标键盘事件由 ImGui 画布控件转换为统一坐标后转发给 `RenderCore`。整个编辑器是**单进程、单窗口、单一事件循环**，DPI / 焦点 / 剪贴板等子窗口坑直接消失。数据同步仍走 IR 变更事件 + 命令总线（Command Bus），撤销重做统一在命令层。
- **构建依赖**：SDL3（zlib）· Skia（**强烈建议消费预编译产物或包管理器二进制缓存，不要把 Skia 源码构建纳入日常迭代**）· Dear ImGui（源码直投）· Live2D/Spine（可选）。相比 Qt 方案，构建链从"小时级 CMake + 平台插件"降到"分钟级"。

```
┌─ 编辑器进程（单进程 / 单窗口 / SDL3 事件循环）────────────────┐
│  Dear ImGui 面板层（源码直投，无外部构建）                      │
│   工程树 · 资源浏览器 · Inspector · 对白表格 · 本地化 · 发布     │
│   ├─ ImGui::Image(画布纹理) + 输入坐标转发 ─┐                  │
│  画布层（Skia，与运行时共享 RenderCore）     │                  │
│   节点流程画布 · 舞台预览 · 演出时间轴       │                  │
└───────────────────────────────────────────┼──────────────────┘
                     IR 变更事件 + Command Bus │
┌─ 共享核心（编辑器与运行时链接同一份 C++ 库）──┼────────────────┐
│  IR 数据模型/序列化 · RenderCore(Skia) · TextEngine(自研)      │
│  Schema/校验器 · 资源解码 · 表达式解释器                       │
└────────────────────────────────────────────┼─────────────────┘
┌─ 运行时进程 ────────────────────────────────┼─────────────────┐
│  SDL3（窗口/输入/音频流/GPU）                 │                 │
│  剧情执行器 · UI · 音频总线 · 存档 · 插件 SDK  │                 │
└──────────────────────────────────────────────────────────────┘
```

**文本引擎定位**：`TextEngine` 属于共享核心，不隶属于任一 UI 层。它基于 SkParagraph/SkShaper 做底层 shaping，在其上自建竖排布局（标点旋转、行间禁则）、Ruby 注音对齐、逐字机与姓名框联动。运行时与编辑器画布调用同一份实现，从而保证预览与实机一致；ImGui 面板只负责控件文字，不承担对白排版。

**这种架构的收益与代价**
- 收益：① 构建链极轻（ImGui 源码直投，Qt 的构建/许可/平台插件负担归零）；② 单进程单窗口，原生子窗口嵌入的 DPI / 焦点 / 剪贴板坑全部消失；③ 画布与运行时共用 `RenderCore` + `TextEngine`，WYSIWYG 是架构副产品；④ 自绘 UI 工程量压到画布 + 少量面板定制（约 20–30%）。
- 代价：① ImGui 默认外观偏"引擎内部工具"，必须投入主题层（配色 / 间距 / 图标 / 字体）才能达到商业软件观感；② 没有现成属性网格与表格模型，Schema → 控件的生成器和撤销集成要自己写（约 1–2 人周，可控）；③ IME 与无障碍支持弱于 Qt/Avalonia，面向特殊用户群需额外投入。
- 与 Qt 路线的本质区别：Qt 买的是"现成控件"，ImGui 买的是"极轻构建 + 单进程渲染一致性"。对本项目，后者更贴合"高频迭代 + 画布优先 + 小团队"。

---

## 四、核心架构与模块划分

### 4.1 总体架构（分层）

```
┌─────────────────────────────────────────────────────────────────┐
│  扩展层  Plugin SDK / 节点类型 / 组件类型 / 资源导入器 / 自定义命令    │
├─────────────────────────────────────────────────────────────────┤
│  编辑器层  Shell · 工程树 · 资源浏览器 · Inspector · 舞台编辑器        │
│           · 节点流程编辑器 · 对白编辑器 · 预览调试 · 本地化 · 发布面板  │
├─────────────────────────────────────────────────────────────────┤
│  数据层(IR)  工程模型 · Schema · 组件树 · 剧情图 · 变量表 · 资源清单    │
│             · 版本迁移 · 校验器 · 增量依赖图                          │
├─────────────────────────────────────────────────────────────────┤
│  管线层  导入 → 转码/压缩/图集 → 内容寻址 → 增量构建 → 分包/热更新      │
├─────────────────────────────────────────────────────────────────┤
│  运行时层  调度器 · 剧情执行器 · 渲染舞台 · 文本引擎 · UI · 音频        │
│           · 存档 · 输入 · 平台宿主适配 · 调试桥                        │
└─────────────────────────────────────────────────────────────────┘
```

### 4.2 关键模块职责

| 模块 | 核心职责 | 关键设计 |
| --- | --- | --- |
| **编辑器 Shell** | 工程生命周期、面板布局、主题、命令系统、撤销重做 | 命令模式 + Patch；工作区配置持久化；可 dock 面板 |
| **工程/资源浏览器** | 目录树、资源搜索、引用/依赖可视化、缩略图 | 每个资源有稳定 ID；删除前做引用检查 |
| **Inspector** | 组件属性编辑 | **由 JSON Schema 自动生成 UI**，插件新增组件无需改编辑器代码 |
| **舞台编辑器** | 立绘/背景/特效的可视化摆放与演出预览 | 所见即所得，操作直接写回 IR 的 Scene 组件 |
| **节点流程编辑器** | 剧情分支、条件、变量、子图编排 | 节点端口强类型；连线即类型校验；支持子图复用与折叠 |
| **对白编辑器** | 批量文本录入、说话人、表情/语音绑定、多语言列 | 表格 + 大纲双视图；与节点图双向定位 |
| **预览与调试** | 热重载、断点、变量监视、路径高亮、覆盖率 | 编辑器与运行时通过调试协议（WebSocket）通信 |
| **剧情分支引擎** | 解释执行剧情图、变量作用域、表达式、跳转栈 | 纯数据驱动；执行状态可序列化 → 存档天然可得 |
| **资源管线** | 图片 WebP/AVIF、音频 OGG/AAC、视频、字体、图集 | 内容寻址（hash 命名）；增量构建；产物可热更新 |
| **界面系统** | 对话框、选项、回看、存档、画廊、设置、成就 | UI 以组件树描述，可换肤；支持自定义组件插件 |
| **音频系统** | 总线混音、BGM 交叉淡入、SE、VO、字幕、口型 | 音轨状态可存档；支持自适应配乐 |
| **存档系统** | 快照、多槽位、自动/快速存档、云同步、版本迁移 | 快照 = 执行状态 + 变量 + UI/音频状态；迁移器链 |
| **插件扩展** | 扩展点注册、沙箱、权限、签名、市场分发 | 扩展点：节点/组件/导入器/UI/命令/导出目标；npm 包即插件 |

### 4.3 组件化模型（核心差异化）

```
Scene（场景组件容器）
 ├─ BackgroundComponent   背景图、视差、模糊
 ├─ CharacterComponent    立绘、表情、位置、Z 序、口型
 ├─ TextBoxComponent      文本框样式、逐字速度、姓名框
 ├─ EffectComponent       滤镜、转场、粒子、震动
 └─ AudioComponent        BGM/SE/VO 轨道
```
- 组件通过 Schema 声明属性 → Inspector 自动生成表单；运行时通过组件注册表创建实例。
- **插件可注册新组件**，例如"Live2D 组件""卡牌战斗组件"，无需修改引擎源码。

### 4.4 数据流

```
[编辑器] 拖拽节点/组件 → 写入 IR（JSON）
      ↓ Schema 校验 + 静态分析（死路/未定义变量/资源缺失）
[管线]  资源转码/图集/内容寻址 → 发布包（MessagePack + manifest）
      ↓
[运行时] 加载 IR → 执行器按图推进 → 组件实例渲染/播放 → 产生快照
      ↑______________ 调试桥回传状态，编辑器实时高亮 ______________|
```

---

## 五、分阶段实施计划

### 阶段 0：技术验证（PoC）— 优先级 P0

> 以下为**通用版**目标；若采纳 §3.8 的 SDL3 + Skia 双层编辑器方案，请改用下方 §5.0 的细化清单（含逐项验收门槛与止损线）。

- **目标**：验证"节点图 → IR → 运行时执行 → 存档"闭环可行，验证所选画布/渲染组合性能。
- **里程碑**：M0.1 最小 IR 定义；M0.2 3 类节点（对白/选项/跳转）可编辑并运行；M0.3 快照可存可读。
- **交付物**：可运行垂直切片 Demo（1 场景 3 分支）、IR draft、技术风险评估报告。
- **风险**：节点语义设计错误 → 用真实剧本样例反复校验；性能不达标 → 尽早压测 200 节点/50 立绘。

### 5.0 SDL3 + Skia 双层编辑器 PoC 细化清单（4–6 周）

按"失败即止损"的顺序排列。**P0 项任一不通过，就应放弃该架构或降级方案**，而不是硬扛到阶段 1。

| # | 验证项 | 优先级 | 具体做法 | 通过门槛（可量化） | 不通过的应对 |
| --- | --- | --- | --- | --- | --- |
| V1 | **竖排 + Ruby 文本引擎** | P0 | 用 SkParagraph/SkShaper 渲染一段真实日文竖排对白（含 3 处 Ruby、标点在行首/行尾、英数混排）；自建竖排布局与 Ruby 定位 | 与参考实现（如 Ren'Py/RPG Maker 成品截图）逐行比对无错位；逐字推进时 Ruby 不抖动；CJK 断行符合禁则 | 降级为横排优先 + 竖排作为后续专项；或换回 Web 文本栈 |
| V2 | **ImGui 纹理画布交互（替代原生子窗口）** | P0 | 在 ImGui 单窗口内用 `ImGui::Image` 显示 RenderCore 输出的画布纹理；实现节点点击/拖拽/连线、滚轮缩放、CJK 字体加载与 docking 停靠布局 | 交互态 ≥ 60fps；拖拽/缩放无焦点丢失或闪烁；节点命中坐标与绘制坐标一致；Windows + macOS 各跑通一次 | 退回 Avalonia 面板层（依赖轻但需重新引入原生嵌入）或全 Skia 自绘面板（工期 +3–6 个月） |
| V3 | **编辑器/运行时渲染一致性** | P0 | 同一份 IR 场景分别由编辑器画布与 SDL3 运行时渲染，导出 PNG 做像素 diff | 像素差异 < 0.5%（仅允许抗锯齿差异）；立绘位置/文本换行/Ruby 位置完全一致 | 说明 RenderCore 共享失败，WYSIWYG 承诺不成立，需重画边界 |
| V4 | **IR 双向往返 + 版本迁移** | P0 | C++ 结构体 → JSON/MessagePack → 结构体；人为修改 schema 后用迁移器加载旧数据 | 100% 字段往返无损；v0.1 → v0.2 迁移后存档可读 | IR 设计不可靠，暂停后续开发 |
| V5 | **节点画布规模性能** | P1 | 生成 200 节点 + 500 连线的剧情图，测平移/缩放/连线拖拽 | 交互态 ≥ 60fps；冷加载 < 1s；内存 < 200MB | 引入视口裁剪/分帧加载，或换专用图控件 |
| V6 | **SDL3 三轨音频混音** | P1 | BGM + VO + SE 同时播放，VO 打断 BGM 后淡入淡出，切换窗口时继续播放 | 无卡顿/爆音；音量包络符合预期；SDL3 音频流 API 能满足状态存档 | 引入 FMOD/Wwise 做音频层 |
| V7 | **Live2D / Spine C++ 接入** | P1 | 在 Skia 画布上层叠加 Live2D Cubism 模型并做表情切换 | 模型正确叠放于立绘层之间；同步无撕裂 | 立绘层改为独立 OpenGL 通道，或降级为静态立绘 |
| V8 | **插件 ABI 稳定性** | P2 | 编译一个动态库插件（新增自定义节点类型），主程序加载/卸载 | 不重编译主程序即可生效；跨 Debug/Release 不崩溃 | 收紧插件 API 为纯 C ABI + 版本化结构体 |

**PoC 退出标准**：V1–V4 全数通过 + V5/V6 至少一项通过 → 进入阶段 1；否则按表中"应对"列止损或降级。

**交付物**：`TextEngine` v0.1（竖排/Ruby/逐字）· `RenderCore` 共享库（含像素 diff 脚本）· ImGui 画布纹理桥接原型 · IR 序列化与迁移器 · 节点图压测报告 · 架构决策记录（ADR：继续/降级/放弃）。

**周期建议**：V1 单独给 1.5 周（最大风险项，不要与 V2 并行压缩）；V2–V4 各 0.5 周；V5–V8 在剩余时间穿插。**先做 V1 而不是先做"看起来简单"的 IR**——文本引擎是这个方案能否成立的真正门槛。

### 5.1 ImGui 面板层细化任务清单（主题 token + Schema→Inspector）

这两块决定了"ImGui 默认工具感"能否变成商业创作工具，也是阶段 1 里程碑 M1.1（编辑器 Shell + 工程树 + Inspector）的直接依赖。任务按可独立验收拆分，估时按 1 人计算。

#### A. 主题 token 层（合计约 2–3 人周）

| ID | 任务 | 优先级 | 估时 | 验收标准 |
| --- | --- | --- | --- | --- |
| A1 | 定义语义 token 表：颜色（bg.panel / surface / hover、text.primary / secondary / disabled、border、accent、danger / warning / success / info）、间距、圆角、字号、图标尺寸、动效时长；命名规范写入 ADR | P0 | 0.5d | token 覆盖现有全部面板；新增控件只引用 token，不直接写 `ImGuiCol_*` 数值 |
| A2 | `Theme` 数据结构 + JSON 序列化 + 版本迁移 + 深色/浅色预设 | P0 | 1d | 切换主题无需重编译；配置落盘后重载一致 |
| A3 | `ThemeApplier`：token → `ImGuiCol_*` / `ImGuiStyleVar_*` 映射，提供 `PushToken` / `PopToken` 作用域 API | P0 | 1.5d | 同一套 token 在深色与浅色下均通过对比度检查 |
| A4 | 字体管线：Noto Sans CJK（中日韩 glyph range）、UI / 等宽 / 多字号、SDL3 DPI 变化时重建 font atlas | P0 | 1.5d | 100% / 125% / 150% / 200% 缩放下无缺字、无模糊 |
| A5 | 图标字体封装：`Icon` 枚举 + glyph 映射，业务代码不直接写 Unicode | P0 | 0.5d | 更换图标字体只需改一处映射表 |
| A6 | 控件包装层 `Ui::*`：Button / IconButton / Panel / Card / SectionHeader / Table / InputText / Combo / Checkbox / Slider / Tree | P0 | 2d | 所有面板统一走包装层，ImGui 原生调用仅存在于包装层内部 |
| A7 | 主题编辑面板 + JSON 导入导出 | P1 | 1.5d | 实时改 token 即时预览，可导出复用（适合作为 Pro 功能） |
| A8 | 视觉回归基线：关键面板 × 2 主题 × 4 DPI 截图 + 对比度校验脚本 | P1 | 1d | 像素 diff < 0.5%；正文对比度 ≥ 4.5:1 |

#### B. Schema→Inspector 生成器（合计约 5–6 人周）

| ID | 任务 | 优先级 | 估时 | 验收标准 |
| --- | --- | --- | --- | --- |
| B1 | 确定 Schema 单一真相源：由 `.irdef` IDL 生成 C++ 元数据 + JSON Schema + 文档，不再手写第二份 Schema | P0 | 2d | 改一处 `.irdef`，三处产物同步更新 |
| B2 | 字段元数据模型：type / label / tooltip / group / order / min / max / step / assetType / visible_if / enable_if / readonly / default / deprecated / customEditor | P0 | 1.5d | 覆盖全部现有 IR 字段类型 |
| B3 | codegen 实现：`.irdef` → 注册代码 + JSON Schema + Markdown 文档，接入构建流程 | P0 | 2d | CI 中校验生成物与源文件一致，无手工漂移 |
| B4 | `PropertyDrawerRegistry`：类型 → widget 工厂，支持插件注册自定义 drawer | P0 | 1d | 插件新增 drawer 无需重编译主程序 |
| B5 | 基础类型 drawers：int / float / bool / string / enum / vec2 / vec3 / vec4 / color | P0 | 2d | 编辑结果正确写回 IR，可序列化往返 |
| B6 | 领域类型 drawers：asset ref（拖拽 + 预览 + 缺失提示）、node ref、localized text、array、nested struct、curve | P1 | 3d | 从资源浏览器拖拽到 asset 字段即可赋值；缺失资源有明显标识 |
| B7 | Inspector 布局：两列属性网格 + 分组折叠 + 搜索过滤 + 固定标签宽度 | P0 | 1.5d | 100+ 字段的工程组件仍可快速定位 |
| B8 | 命令化编辑：所有改动发 `SetFieldCommand`，拖拽合并为单条 undo，提供事务 API | P0 | 1.5d | 拖动 slider 从 0→10 只产生 1 条 undo，撤销后值精确还原 |
| B9 | 校验展示：inline 错误/警告、必填标记、校验失败时禁用发布 | P0 | 1d | 违反 schema 时 Inspector 内直接提示，不依赖外部面板 |
| B10 | 多选编辑：mixed 状态显示 + 批量应用 | P1 | 1.5d | 多选不同值显示 `mixed`，批量修改写入所有选中对象 |
| B11 | 条件显隐/启用求值器（`visible_if` / `enable_if`） | P1 | 1d | 表达式由共享表达式解释器求值，与运行时语义一致 |
| B12 | 测试：round-trip、undo/redo、多选、校验、截图基线 | P1 | 1.5d | 覆盖 B1–B11 的自动化用例进入 CI |

#### 依赖与排期

- **前置关系**：A1 → A2 → A3；A4 独立但 A6 依赖 A4；B1 → B2 → B3 → B4；B5 / B6 依赖 B4；B7 依赖 A6；B8 依赖共享 Command Bus；B9 依赖共享校验器；B12 依赖 B5–B11。
- **阶段 1（Alpha）必做**：A1–A6、B1–B5、B7–B9，对应里程碑 M1.1。
- **阶段 2（Beta）完成**：A7–A8、B6、B10–B12。
- **并行建议**：A 组与 B 组可由不同人并行；B3 完成后 B4–B9 流水线推进；A7 可延后到 Pro 版本。
- **明确不做**：不在 Inspector 内实现节点图或演出时间轴（属画布层）；不维护第二份手写 Schema；不在 PoC 阶段做主题编辑器与多选编辑。

### 5.2 A1 主题 token 表（基准规范）

命名规则：`类别.角色.状态`，全小写点分；无状态后缀表示默认值。业务代码禁止直接写 `#RRGGBB` 或 `ImU32` 字面量，只能引用 token。存储为 JSON：`{"version":1,"name":"dark","colors":{"bg.app":"#1A1B1D", ...}}`，A3 负责转换为 ImGui 使用的 ABGR `ImU32`。

#### 颜色 token（深色 / 浅色双预设）

| Token | 深色 | 浅色 | 用途 |
| --- | --- | --- | --- |
| `bg.app` | `#1A1B1D` | `#F4F5F7` | 应用底层（SDL clear color） |
| `bg.panel` | `#232428` | `#FFFFFF` | 停靠面板背景 |
| `bg.surface` | `#2C2E32` | `#F0F1F4` | 子区域 / 表格行背景 |
| `bg.raised` | `#35373C` | `#FFFFFF` | 浮起层 / 激活标题栏 |
| `bg.input` | `#17181A` | `#FFFFFF` | 输入框背景 |
| `bg.hover` | `#3E4147` | `#E6E8EC` | 悬停态 |
| `bg.active` | `#4A4E55` | `#D8DBE0` | 按下态 |
| `bg.selected` | `#23405F` | `#DCE9FA` | 选中态 |
| `bg.disabled` | `#2A2B2E` | `#ECEEF0` | 禁用态 |
| `text.primary` | `#F2F3F5` | `#1A1C1F` | 正文 |
| `text.secondary` | `#BCBEC4` | `#52565E` | 次要说明 |
| `text.tertiary` | `#8E9199` | `#6B6F77` | 提示文字 |
| `text.disabled` | `#666970` | `#A6AAB1` | 禁用文字 |
| `text.onAccent` | `#FFFFFF` | `#FFFFFF` | 强调色之上的文字 |
| `border.default` | `#3A3D43` | `#D3D7DD` | 默认边框 |
| `border.strong` | `#555961` | `#AEB4BD` | 强调边框 |
| `border.focus` | `#4A90E2` | `#2F6FCC` | 键盘焦点边框 |
| `accent.primary` | `#2F6FCC` | `#2F6FCC` | 按钮 / 滑块 / 勾选 |
| `accent.hover` | `#3373D6` | `#24589F` | 强调悬停 |
| `accent.active` | `#2B6ACB` | `#1C4A8C` | 强调按下 |
| `accent.subtle` | `#1B3050` | `#E6F0FC` | 强调色低饱和底 |
| `success.fg` | `#4ADE80` | `#1E7A46` | 成功文字 / 图标 |
| `success.subtle` | `#193A2A` | `#E4F5EA` | 成功底色 |
| `warning.fg` | `#FBBF24` | `#8A5A00` | 警告文字 / 图标 |
| `warning.subtle` | `#3A2E12` | `#FFF4D6` | 警告底色 |
| `danger.fg` | `#F87171` | `#C0392B` | 错误文字 / 图标 |
| `danger.subtle` | `#3A1C1C` | `#FDE9E7` | 错误底色 |
| `info.fg` | `#60A5FA` | `#1A5FA6` | 信息文字 / 图标 |
| `info.subtle` | `#1B304A` | `#E6F0FA` | 信息底色 |
| `node.bg` | `#2C2E32` | `#FFFFFF` | 节点画布：节点底色 |
| `node.border` | `#555961` | `#C8CDD4` | 节点边框 |
| `node.selected` | `#3B82F6` | `#2F6FCC` | 节点选中描边 |
| `link.default` | `#8E9199` | `#8E9299` | 连线默认色 |
| `link.active` | `#4A90E2` | `#2F6FCC` | 连线高亮色 |
| `grid.line` | `#26282B` | `#E8EAED` | 画布网格线 |

语义色必须成对使用（`*.fg` + `*.subtle`），不要单独取其中一个当背景或文字。

**对比度是被测试强制的，不是写在文档里的愿望**：上述色值已按 WCAG 相对亮度公式逐组核算，正文类（`text.*` on `bg.*`）、强调色作为文字（`link.active` on `bg.panel`）、强调色作为填充（`text.onAccent` on `accent.*`）、语义色对（`*.fg` on `*.subtle`）均要求 ≥ 4.5:1。核算结果修正了三处初稿取值：深色主题的 `accent.primary` 由 `#3B82F6` 降为 `#2F6FCC`（白字对比度 3.68 → 4.92）、浅色主题 `text.tertiary` 由 `#7B7F87` 降为 `#6B6F77`、`warning.fg` 与 `info.fg` 同步压暗。校验代码见 `engine/src/ui/theme.cpp` 的 `contrast_failures()`，配色改动会被单元测试挡住回归。

#### 非颜色 token（数值均为 100% DPI，A4 按缩放系数放大）

| 类别 | Token | 值 |
| --- | --- | --- |
| 间距 | `space.xs` / `sm` / `md` / `lg` / `xl` / `xxl` | 4 / 8 / 12 / 16 / 24 / 32 px |
| 圆角 | `radius.none` / `sm` / `md` / `lg` / `pill` | 0 / 4 / 8 / 12 / 999 px |
| 字体族 | `font.family.ui` / `font.family.mono` | Noto Sans CJK SC / JetBrains Mono |
| 字号 | `font.size.xs` / `sm` / `md` / `lg` / `xl` | 11 / 12 / 13 / 15 / 18 px |
| 字重 | `font.weight.regular` / `medium` | 400 / 500 |
| 行高 | `font.line.height` | 1.6 |
| 图标 | `icon.size.sm` / `md` / `lg` | 14 / 16 / 20 px |
| 动效 | `motion.fast` / `normal` / `slow` | 120 / 200 / 320 ms |

#### ImGui 映射约定（A3 实现依据）

| Token | ImGui 目标 |
| --- | --- |
| `bg.panel` | `ImGuiCol_WindowBg` / `ImGuiCol_PopupBg` |
| `bg.surface` | `ImGuiCol_ChildBg` / `ImGuiCol_FrameBg` |
| `bg.hover` / `bg.active` | `ImGuiCol_FrameBgHovered` / `ImGuiCol_FrameBgActive` |
| `bg.selected` | `ImGuiCol_Header` / `ImGuiCol_HeaderHovered` |
| `text.primary` | `ImGuiCol_Text` |
| `text.tertiary` | `ImGuiCol_TextDisabled` |
| `border.default` / `border.focus` | `ImGuiCol_Border` / 聚焦时 `PushStyleColor` |
| `accent.primary` / `hover` / `active` | `ImGuiCol_Button` / `ButtonHovered` / `ButtonActive` |
| `accent.primary` | `ImGuiCol_CheckMark` / `ImGuiCol_SliderGrab` |
| `node.*` / `link.*` / `grid.line` | 不进 ImGui，由 `RenderCore` 直接消费同一份 token |

### 5.3 B2 字段元数据模型（基准规范）

单一真相源定为 `.irdef` IDL（B1 决策）。B2 定义字段的类型系统与属性集，codegen 据此产出 C++ 元数据、JSON Schema 与文档。

#### 字段类型系统

| 类型写法 | `FieldType` | 默认 drawer | 说明 |
| --- | --- | --- | --- |
| `bool` | Bool | Checkbox | — |
| `int` | Int | Slider + Input | 受 min/max/step 约束 |
| `float` | Float | Slider + Input | 受 precision 约束 |
| `string` | String | InputText | multiline 时切 InputTextMultiline |
| `enum<Name>` | Enum | Combo | 值来自 `enum_values` |
| `vec2` / `vec3` / `vec4` | Vec2/3/4 | InputScalarN | — |
| `color` | Color | ColorEdit4 | — |
| `asset_ref<Tag>` | AssetRef | AssetField | 拖拽 + 预览 + 缺失提示 |
| `node_ref<Kind>` | NodeRef | NodePicker | 限定节点类型 |
| `localized_text` | LocalizedText | LocalizedTextField | 多语言表格编辑 |
| `array<T>` | Array | ArrayField | 元素类型递归 |
| `map<K,V>` | Map | MapField | 键值类型递归 |
| `struct<Name>` | StructRef | CollapsingHeader | 嵌套 Inspector |
| `curve` | Curve | CurveField | 自定义绘制 |
| `expression` | Expression | CodeField | 共享表达式解释器 |
| `resource_path` | ResourcePath | FileField | 受 file_filter 约束 |

#### 属性集

| 属性 | 值类型 | 适用类型 | 默认 | 说明 |
| --- | --- | --- | --- | --- |
| `label` | string | 全部 | 必填 | `@key` 前缀表示 i18n key |
| `tooltip` | string | 全部 | 空 | 同上 |
| `group` | string | 全部 | `常规` | 支持 `/` 分层 |
| `order` | int | 全部 | 0 | 组内排序 |
| `readonly` | bool | 全部 | false | 显示但不可编辑 |
| `deprecated` | bool / string | 全部 | false | 字符串为弃用原因 |
| `default` | 与类型一致 | 全部 | 无 | 类型兼容校验 |
| `min` / `max` / `step` | number | 数值类型 | 无 | 范围与步长 |
| `precision` | int | Float | 2 | 小数位 |
| `multiline` | bool | String | false | 多行输入 |
| `file_filter` | string | resource_path | `*` | 如 `*.png,*.psd` |
| `asset_type_filter` | string / list | asset_ref | 必填 | 已注册资源类型 |
| `enum_values` | list | enum | 必填 | 枚举取值 |
| `custom_editor` | string | 全部 | 空 | `PropertyDrawerRegistry` 的 key |
| `visible_if` | expression | 全部 | `true` | 条件显隐 |
| `enable_if` | expression | 全部 | `true` | 条件启用 |

#### C++ 元数据接口（A3/B4 消费）

```cpp
enum class FieldType { Bool, Int, Float, String, Enum, Vec2, Vec3, Vec4, Color,
                       AssetRef, NodeRef, LocalizedText, Array, Map, StructRef,
                       Curve, Expression, ResourcePath };

struct TypeRef {
    FieldType kind;
    std::string name;                       // enum / struct 类型名
    std::shared_ptr<TypeRef> element;       // array / map 的值类型
    std::shared_ptr<TypeRef> key;           // map 的键类型
};

struct FieldMeta {
    std::string name;                       // C++ 成员名 / IR key
    std::string label;                      // "@key" = i18n，否则字面量
    std::string tooltip;
    std::string group = "常规";
    int order = 0;
    TypeRef type;
    bool readonly = false;
    bool deprecated = false;
    std::optional<Variant> default_value;   // 共享 IR 的 Variant 类型
    std::optional<double> min, max, step;
    int precision = 2;
    bool multiline = false;
    std::string file_filter = "*";
    std::string asset_type_filter;
    std::vector<std::string> enum_values;
    std::string custom_editor;
    std::string visible_if = "true";
    std::string enable_if = "true";
};
```

#### `.irdef` 示例

```
component DialogueLine {
  text       localized_text        label="@dlg.text"    group="内容" order=10 multiline=true custom_editor="localized_text"
  speaker    asset_ref<character>  label="@dlg.speaker" group="内容" order=20 asset_type_filter="character"
  voice      asset_ref<audio>      label="@dlg.voice"   group="内容" order=30 asset_type_filter="audio" visible_if="speaker != null"
  ruby_list  array<RubyEntry>      label="@dlg.ruby"    group="内容" order=40
  font_size  float                 label="@dlg.font"    group="排版" order=10 min=12 max=72 step=1 default=24
  vertical   bool                  label="@dlg.vertical" group="排版" order=20 default=true
  delay_ms   float                 label="@dlg.delay"   group="排版" order=30 min=0 max=5000 step=10 enable_if="vertical == false"
  fade       enum<FadeMode>        label="@dlg.fade"    group="演出" order=10 enum_values=[none,fade_in,fade_out] default="none"
  voice_rate float                 label="@dlg.rate"    group="演出" order=20 min=0.5 max=2.0 step=0.1 precision=2
}
```

`visible_if` / `enable_if` 中的标识符指同一组件的成员名，构建期由共享表达式解释器做语法与类型检查。

#### 校验规则与生成物

- `label` 缺失 → codegen 报错；`min > max` 或 `step <= 0` → 报错。
- `default` 必须与类型兼容，枚举默认值必须属于 `enum_values`。
- `asset_ref` 必须声明 `asset_type_filter`，且值为已注册资源类型。
- `visible_if` / `enable_if` 引用不存在的成员 → codegen 报错。
- `custom_editor` 未注册 → warning；运行时启动检查并降级到基础 drawer。
- `deprecated` 字段仍参与序列化，Inspector 中默认折叠到"已弃用"分组。
- 同一 group 内 `order` 重复只 warning，按声明顺序排列。
- 生成物按 group/order 稳定排序，保证 git diff 可读。
- 产物：`ir_meta.generated.h`（FieldMeta 表 + 类型描述符）、`ir.schema.json`（供校验器与外部工具）、`ir_fields.md`（字段文档）；CI 校验三者与 `.irdef` 一致。

### 5.4 第一版框架代码已落地（engine/）

§5.1–§5.3 的规范已开始实现，代码在 `engine/`，分四层且依赖单向向下：

| 层 | 内容 | 第三方依赖 |
| --- | --- | --- |
| 共享层 | `ir::Value`、`ir::FieldMeta`、`ir::MetaRegistry`、`ui::Theme` | 无 |
| core 层 | `CommandBus`、`SetFieldCommand`、`SelectionModel`、`AppContext` | 无 |
| panel 层 | `Panel`、`PanelRegistry`、`DockArea` | 无 |
| ui_imgui 层 | `ThemeManager`、`Ui`、`DockHost`、`InspectorPanel`、`CanvasPanel` | 仅 ImGui |

**已跑通**：核心层 165 条断言全部通过；编辑器外壳（SDL3 + Dear ImGui + OpenGL3 后端）可编译、链接、启动进入主循环。

**实现过程中被实测推翻的三处**（都属于"文档写得对、代码跑不对"）：

1. 颜色解析移位错误：每轮消耗两个十六进制位却只左移 4 位，导致主题 JSON 往返静默损坏颜色——单元测试抓到。
2. 初稿调色板有 6 处未达 WCAG 4.5:1（白字配 `#3B82F6` 仅 3.68:1 等），现已逐组核算修正，并把对比度自检写进测试，后续改色会被回归挡住。
3. ImGui 的 docking 只存在于 `docking` 分支，release tag 不含 DockBuilder；1.93 起 `imgui_internal.cpp` 又并入 `imgui.cpp`。

**尚未实现**：`.irdef` codegen、真实文档层、字体与 DPI（A4/A5）、领域类型 drawer、Skia `RenderCore` 接入。

> 本节为当时的快照（真实文档层、Inspector、节点图、剧情编辑后来都已落地）。最新进度与待办见 §5.5。

详见 `engine/docs/UI框架架构.md`。

### 5.5 当前进度对照与待办索引（2026-11-25）

技术栈从原定的 TypeScript/Electron 改为 **C++17 + SDL3 + Dear ImGui**，因此原计划的 M1.5「Web 导出」与 M2.6「Electron 打包」需要重写：改为**导出 Windows 玩家版可执行包**（`engine/docs/待办清单与后续计划.md` 的 D-01）。

**已达成（超出阶段 0 PoC 范围）**：编辑/运行双模式；IR 文档层 + JSON 往返 + 迁移器；节点图增删拖动（可撤销）；剧情编辑器覆盖 10 种 ActionType；多场景编辑；工程校验器与校验面板；资源浏览器；舞台预览（复用同一 `RuntimeStage`）；真实素材接入（35 文件 / 19 背景 / 12 立绘 / 4 BGM）；立绘 crossfade；**批次 1 全部落地**：导出 Windows 玩家版（`gal_player` + 一键打包脚本）、Action 级撤销、回看/跳过已读/自动播放、设置界面、16 槽存档；核心 299 断言 + 引擎 85 断言。

**与阶段 1 验收的差距**：验收要求「1 名非程序员 2 小时内独立做出可玩 Demo」。批次 1 补上了原先最大的两个缺口——**作品无法导出给别人玩**（D-01，已完成）、**编辑操作不能全量撤销**（B-01，已完成，Choice 子结构与数值字段除外）。剩下的差距是**没有第二个人真的用它做过 Demo**，这属于验证问题而非功能问题。

**后续批次**（详细表见待办清单）：

| 批次 | 主题 | 包含 | 对应阶段 |
| --- | --- | --- | --- |
| 1 | 能把作品发出去 | **已完成**：D-01 导出包、B-01 Action 级撤销、C-02/C-03/C-05 | 阶段 1 收尾 |
| 2 | 架构分水岭 | C-01 Skia RenderCore、B-02 画布接入、A-01 组件化、A-02 codegen | 阶段 2 前置 |
| 3 | 制作体验 | A-03/A-04/A-05、B-04/B-05、C-04/C-06、D-02/D-03/D-05、A-06 | 阶段 2 |
| 4 | 1.0 与生态 | E-01 调试器、E-02 脚本层、C-07/C-08/C-09、B-06/B-07 | 阶段 3 |
| 5 | 平台期 | E-03 插件 SDK、E-04 云服务、E-05 多端、E-06 协作 | 阶段 4 |

两个真正的瓶颈是 **C-01**（技术风险，可能推翻现有渲染层）与 **A-01**（成本风险，组件化越晚迁移越贵），其余都可在它们之上增量推进。


### 阶段 1：MVP / 内部 Alpha — 优先级 P0

- **目标**：能完整"从零做一款 10 分钟小游戏并导出 Windows 可执行包"（Web 发行作为后续可选分支，见 TL;DR）。
- **里程碑**：M1.1 编辑器 Shell + 工程树 + Inspector；M1.2 节点编辑器可用；M1.3 运行时内核（文本/立绘/选项/存档）；M1.4 资源管线基础；M1.5 Web 导出。
- **交付物**：Alpha 版编辑器、示例工程 2 个、IR v1 规范、基础文档。
- **验收**：1 名非程序员在 2 小时内独立做出可玩 Demo。
- **风险**：范围蔓延 → 冻结功能清单，只做主线闭环。

### 阶段 2：Beta / 核心能力完整 — 优先级 P0–P1

- **目标**：达到"可商用制作中小体量 GAL"的功能完整度。
- **里程碑**：M2.1 组件系统 + Schema 自动 Inspector；M2.2 完整剧情分支（变量/条件/子图/表达式）；M2.3 UI 系统 + 换肤；M2.4 音频总线 + VO；M2.5 存档版本迁移 + 画廊/回看；M2.6 桌面打包（Electron）；M2.7 调试器 + 静态分析器。
- **交付物**：Beta 版、完整模板工程（含 OP/多结局/画廊）、API 文档、迁移指南。
- **验收**：用引擎完整复刻一款已发行的 30 分钟 GAL。
- **风险**：组件系统与节点图耦合过深 → 严格保持 IR 解耦；存档兼容 → 从 v1 就写迁移器。

### 阶段 3：RC / 1.0 商业化 — 优先级 P1

- **目标**： Ecosystem 与商业化能力就绪。
- **里程碑**：M3.1 插件 SDK + 扩展点 + 沙箱；M3.2 本地化工作流 + AI 翻译接口；M3.3 增量构建 + 热更新 + 云存档接口；M3.4 授权/许可/更新服务；M3.5 官网/文档站/示例市场；M3.6 移动宿主 + 小游戏导出。
- **交付物**：1.0 正式版、SDK、插件市场 MVP、商业授权方案、营销素材。
- **验收**：3 个外部团队用 Beta 完成作品并上线；至少 10 个第三方插件。
- **风险**：授权服务影响开发体验 → 社区版永久免费且功能完整；插件质量 → 审核 + 签名。

### 阶段 4：平台化 / 1.x — 优先级 P2

- **目标**：从工具走向平台，构建壁垒。
- **工作**：剧情图可视化分析/覆盖率报告、协作（Git LFS / 云端）、AI 创作助手、素材市场、数据看板、原生运行时（可选，面向高端客户 IP 保护需求）、主机/平台适配合作。
- **交付物**：季度版本、平台服务、企业版。

### 5.1 阶段总览

| 阶段 | 周期（参考） | 团队规模 | 核心交付 | 退出标准 |
| --- | --- | --- | --- | --- |
| 0 PoC | 4–6 周 | 2–3 人 | 垂直切片 Demo | 闭环跑通、性能达标 |
| 1 Alpha | 3–4 个月 | 4–6 人 | 可导出可执行包的 MVP | 非程序员可独立完成 Demo |
| 2 Beta | 5–7 个月 | 6–9 人 | 功能完整 Beta | 复刻真实商业作品 |
| 3 RC/1.0 | 3–4 个月 | 8–12 人 | 1.0 + 生态 | 外部团队作品上线 |
| 4 1.x | 持续 | 平台团队 | 云服务/插件市场 | 订阅与分成收入成立 |

> 周期为参考值，取决于团队规模与全职程度；建议以里程碑验收而非日期驱动。

---

## 六、主要风险与缓解

| 风险 | 等级 | 缓解措施 |
| --- | --- | --- |
| 编辑器工程量被低估（最大风险） | 高 | 阶段 1 严格冻结范围；复用 React Flow/Radix/Monaco；先做"能用的窄"而非"全面的浅" |
| 节点语义与组件模型设计反复 | 高 | 阶段 0 用真实剧本验证；IR 版本号 + 迁移器从第一天建立 |
| 与 Ren'Py/WebGAL 的差异化不足 | 高 | 死守"节点编排 + 组件化 + Schema 自动 Inspector"三点，不做通用引擎 |
| 运行时性能（大量立绘/特效/视频） | 中 | Pixi 批处理 + 图集 + 对象池；设定性能预算并纳入 CI 压测 |
| 存档兼容性与版本升级 | 中 | Schema 版本化 + 迁移器链；每次 IR 变更必须附带测试用例 |
| IP 保护与盗版（TS 弱项） | 中 | 发布产物 WASM 化 + 混淆 + 许可服务；高端客户提供原生运行时 |
| 冷启动生态不足 | 高 | 社区版永久免费、文档先行、模板/示例工程、创作者扶持计划 |
| 授权与合规（字体/素材/成人内容/版号） | 中 | 内置素材授权标注；发布合规清单；不承诺版号代办 |
| AI 能力引发的内容风险 | 中 | AI 作为可选服务端能力，输出人工确认；明确内容责任边界 |

---

## 七、商业化落地建议

### 7.1 产品分层与定价（建议）

| 版本 | 定位 | 建议模式 |
| --- | --- | --- |
| Community | 个人/非商业/学习 | 永久免费，功能完整（不阉割核心），用于建立生态 |
| Pro（个人） | 独立开发者/小团队商用 | 买断或年订阅（如 ¥399–799/年区间需实测市场接受度） |
| Studio | 3 人以上团队 | 按席位的年订阅 + 协作/云同步 |
| Enterprise / OEM | 平台方、发行商 | 定制授权、原生运行时、私有化部署、技术支持 |
| 运行时分成 | 上线作品 | 低比例分成或免费额度（降低采用门槛，先做大基数） |

### 7.2 Go-to-Market 路径

1. **先开源核心运行时/IR 规范**（如 MPL-2.0 / Apache-2.0），编辑器 Pro 功能闭源 —— 用开放标准吸引生态，用工具体验收费。参考 WebGAL/Ren'Py 的社区策略。
2. **文档与模板先行**：发布 3–5 个可直接改的商业级模板（多结局、画廊、战斗融合），降低首次成功成本。
3. **种子团队计划**：邀请 10 个小团队内测并上线作品，换取案例与反馈。
4. **内容共创**：与美术/剧本素材站合作，提供"引擎专用素材包"分成。
5. **渠道**：Steam 开发者工具区、itch.io、B站/小红书教程、GDC/indiePlay 分享、中文 GAL 社区。
6. **AI 差异化**：内置可选的 AI 翻译/对白润色/立绘处理管线接口，作为 Pro 卖点（不做模型本身）。
7. **数据飞轮**：匿名化的"哪些节点最常导致弃玩/分支覆盖率"统计，反哺模板与产品。

### 7.3 商业化底线

- **不锁定用户**：IR 规范公开，用户可导出全部源码级工程；信任是工具生意的护城河。
- **不牺牲创作体验换授权**：社区版功能完整、无水印、无强制联网。
- **合规前置**：素材授权标注、隐私政策、内容分级说明、多地区发行合规清单内置到发布流程。

---

## 八、附录：即刻可启动的下一步

1. 组建 2–3 人 PoC 小组，按阶段 0 的 M0.1–M0.3 执行，4–6 周内交付垂直切片。
2. 用一份真实 GAL 剧本（含 3+ 结局）作为贯穿全程的验收样例。
3. 先写 IR v0.1 规范文档与 JSON Schema，再写第一行编辑器代码。
4. 建立性能预算基线（目标：1080p 下 60fps，<100 立绘纹理常驻，冷启动 <3s）。
5. 同时启动官网/文档站骨架与种子用户招募，不要等 1.0 才做社区。

---

*本计划基于 2026-11 公开信息与工程判断制定，技术选型应随 PoC 结果与市场反馈滚动修订。*
